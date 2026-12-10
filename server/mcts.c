/*
 * PUCT search: each simulation walks down the tree choosing the edge with the
 * highest  Q + c * P * sqrt(N) / (1 + n),  evaluates the new leaf with the network
 * (or the exact result if the game is over) and backs the value up the path.
 *
 * Values and passes: a value always belongs to a color. Each edge stores values
 * from the view of the player who made its move. While backing up, a value is
 * negated only when it belongs to the other color. After a pass the same player
 * moves again, so the value must NOT be negated; tracking the color (instead of
 * negating at every level) gets this right without a special case.
 */

#include "server/mcts.h"

#include <math.h>
#include <stdlib.h>

#include "common/timeutil.h"

#define DEFAULT_C_PUCT  1.5f
#define DEFAULT_SIMS    400
#define MAX_NODES       100000      /* memory cap, ~30 MB worst case */
#define MAX_DEPTH       128         /* a game has at most 60 moves */

typedef struct {
    int   move;         /* square, row * 8 + col */
    float prior;        /* policy probability */
    int   n;            /* visits */
    float w;            /* sum of values, from the view of the player making this move */
    int   child;        /* node index, -1 until first visited */
} edge_t;

typedef struct {
    board_t board;
    int     color;      /* side to move; -1 if the game is over */
    int     expanded;
    int     edge0;      /* edges[edge0 .. edge0 + n_edges - 1] */
    int     n_edges;
    int     visits;
    float   value;      /* network value for `color`; first guess for unvisited edges */
} node_t;

typedef struct {
    const nn_t *net;
    float       c_puct;
    node_t     *nodes;
    int         n_nodes, cap_nodes;
    edge_t     *edges;
    int         n_edges, cap_edges;
} tree_t;

/* exact result for `color` of a finished game: +1, 0 or -1 */
static float final_result(const board_t *b, int color)
{
    int nb, nw, mine, theirs;

    board_count(b, &nb, &nw);
    mine = color == BLACK ? nb : nw;
    theirs = color == BLACK ? nw : nb;
    return mine > theirs ? 1.0f : mine < theirs ? -1.0f : 0.0f;
}

/* returns the new node's index, or -1 if out of memory / over MAX_NODES */
static int new_node(tree_t *t, const board_t *b, int color)
{
    node_t *nd;

    if (t->n_nodes == t->cap_nodes) {
        int     cap = t->cap_nodes * 2;
        node_t *p;

        if (t->cap_nodes >= MAX_NODES || (p = realloc(t->nodes, cap * sizeof *p)) == NULL)
            return -1;
        t->nodes = p;
        t->cap_nodes = cap;
    }
    nd = &t->nodes[t->n_nodes];
    nd->board = *b;
    nd->color = color;
    nd->expanded = 0;
    nd->edge0 = nd->n_edges = nd->visits = 0;
    nd->value = 0.0f;
    return t->n_nodes++;
}

/* evaluate node ni with the network and create its edges; *value is for the node's color */
static int expand(tree_t *t, int ni, float *value)
{
    node_t *nd = &t->nodes[ni];
    move_t  moves[64];
    float   logits[64], v, max_logit = -INFINITY, sum = 0.0f;
    int     n = board_legal_moves(&nd->board, nd->color, moves);

    if (t->n_edges + n > t->cap_edges) {
        int     cap = t->cap_edges * 2 + n;
        edge_t *p = realloc(t->edges, cap * sizeof *p);

        if (p == NULL)
            return -1;
        t->edges = p;
        t->cap_edges = cap;
    }
    if (t->net != NULL) {
        nn_eval(t->net, &nd->board, nd->color, logits, &v);
    } else {                                    /* no network: uniform priors, no opinion */
        for (int k = 0; k < 64; k++)
            logits[k] = 0.0f;
        v = 0.0f;
    }

    /* priors: softmax of the logits over the legal moves only */
    for (int i = 0; i < n; i++) {
        float l = logits[moves[i].row * 8 + moves[i].col];
        if (l > max_logit)
            max_logit = l;
    }
    nd->edge0 = t->n_edges;
    nd->n_edges = n;
    for (int i = 0; i < n; i++) {
        edge_t *e = &t->edges[t->n_edges++];

        e->move = moves[i].row * 8 + moves[i].col;
        e->prior = expf(logits[e->move] - max_logit);
        e->n = 0;
        e->w = 0.0f;
        e->child = -1;
        sum += e->prior;
    }
    for (int i = 0; i < n; i++)
        t->edges[nd->edge0 + i].prior /= sum;
    nd->expanded = 1;
    nd->value = v;
    *value = v;
    return 0;
}

static int select_edge(const tree_t *t, const node_t *nd)
{
    float sqrt_n = sqrtf((float)nd->visits + 1.0f);
    float best_score = -INFINITY;
    int   best = nd->edge0;

    for (int i = nd->edge0; i < nd->edge0 + nd->n_edges; i++) {
        const edge_t *e = &t->edges[i];
        float q = e->n > 0 ? e->w / e->n : nd->value;
        float score = q + t->c_puct * e->prior * sqrt_n / (1.0f + e->n);

        if (score > best_score) {
            best_score = score;
            best = i;
        }
    }
    return best;
}

/* one simulation from the root (node 0); -1 if out of memory */
static int simulate(tree_t *t)
{
    int   path_node[MAX_DEPTH], path_edge[MAX_DEPTH], depth = 0;
    int   ni = 0, v_color = -1;
    float v = 0.0f;

    /* walk down until a node that has not been evaluated, or a finished game */
    for (;;) {
        if (t->nodes[ni].color < 0)
            break;
        if (!t->nodes[ni].expanded) {
            if (expand(t, ni, &v) != 0)
                return -1;
            v_color = t->nodes[ni].color;
            break;
        }
        int ei = select_edge(t, &t->nodes[ni]);

        if (t->edges[ei].child < 0) {
            board_t nb = t->nodes[ni].board;
            int     mover = t->nodes[ni].color, move = t->edges[ei].move, next, ci;

            board_apply(&nb, mover, move / 8, move % 8);
            board_next(&nb, mover, &next);
            if ((ci = new_node(t, &nb, next)) < 0)        /* may move t->nodes */
                return -1;
            t->edges[ei].child = ci;
        }
        path_node[depth] = ni;
        path_edge[depth] = ei;
        depth++;
        ni = t->edges[ei].child;
    }

    /* back up; see the comment at the top about colors and passes */
    for (int d = depth - 1; d >= 0; d--) {
        node_t *parent = &t->nodes[path_node[d]];
        edge_t *e = &t->edges[path_edge[d]];
        int     mover = parent->color;
        float   vm;

        if (v_color < 0)                                   /* leaf is a finished game */
            vm = final_result(&t->nodes[ni].board, mover);
        else
            vm = v_color == mover ? v : -v;
        e->n++;
        e->w += vm;
        parent->visits++;
        v = vm;
        v_color = mover;
    }
    return 0;
}

/* first legal move; only used if the search cannot even start */
static move_t first_legal(const board_t *b, int color)
{
    move_t moves[64], none = { -1, -1 };

    return board_legal_moves(b, color, moves) > 0 ? moves[0] : none;
}

move_t mcts_search(const nn_t *net, const board_t *b, int color,
                   const mcts_opts_t *opts, mcts_stats_t *stats)
{
    tree_t    t = { 0 };
    int       max_sims = opts->max_sims, sims = 0, best = -1;
    long long deadline = opts->max_ms > 0 ? now_ms() + opts->max_ms : 0;
    float     root_value;
    move_t    mv;

    if (max_sims <= 0 && opts->max_ms <= 0)
        max_sims = DEFAULT_SIMS;
    t.net = net;
    t.c_puct = opts->c_puct > 0.0f ? opts->c_puct : DEFAULT_C_PUCT;
    t.cap_nodes = 1024;
    t.cap_edges = 8192;
    t.nodes = malloc(t.cap_nodes * sizeof *t.nodes);
    t.edges = malloc(t.cap_edges * sizeof *t.edges);
    if (t.nodes == NULL || t.edges == NULL || new_node(&t, b, color) != 0 ||
        expand(&t, 0, &root_value) != 0) {
        free(t.nodes);
        free(t.edges);
        return first_legal(b, color);
    }

    /* with a single legal move there is nothing to search */
    if (t.nodes[0].n_edges > 1) {
        while ((max_sims <= 0 || sims < max_sims) && (deadline == 0 || now_ms() < deadline)) {
            if (simulate(&t) != 0)
                break;                              /* out of memory: use what we have */
            sims++;
        }
    }

    /* most visits; ties (e.g. no search at all) go to the higher prior */
    const edge_t *root = &t.edges[t.nodes[0].edge0];
    int           n_root = t.nodes[0].n_edges;

    for (int i = 0; i < n_root; i++) {
        if (best < 0 || root[i].n > root[best].n ||
            (root[i].n == root[best].n && root[i].prior > root[best].prior))
            best = i;
    }
    mv.row = root[best].move / 8;
    mv.col = root[best].move % 8;

    if (stats != NULL) {
        float w = 0.0f;
        int   n = 0;

        stats->sims = sims;
        for (int k = 0; k < 64; k++)
            stats->visits[k] = 0;
        for (int i = 0; i < n_root; i++) {
            stats->visits[root[i].move] = root[i].n;
            w += root[i].w;
            n += root[i].n;
        }
        stats->value = n > 0 ? w / n : root_value;
    }
    free(t.nodes);
    free(t.edges);
    return mv;
}
