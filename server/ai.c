#include "server/ai.h"

#include <stdlib.h>

#include "server/endgame.h"
#include "server/mcts.h"

/* classic square weights, same table as train/othello_env.py */
static const int POS_W[BOARD_N * BOARD_N] = {
    100, -20, 10,  5,  5, 10, -20, 100,
    -20, -50, -2, -2, -2, -2, -50, -20,
     10,  -2, -1, -1, -1, -1,  -2,  10,
      5,  -2, -1, -1, -1, -1,  -2,   5,
      5,  -2, -1, -1, -1, -1,  -2,   5,
     10,  -2, -1, -1, -1, -1,  -2,  10,
    -20, -50, -2, -2, -2, -2, -50, -20,
    100, -20, 10,  5,  5, 10, -20, 100,
};

/* written once by ai_init before any room thread exists, read-only afterwards */
static nn_t *g_net;

int ai_init(const char *weights_path, char *err, size_t errlen)
{
    g_net = nn_load(weights_path, err, errlen);
    return g_net != NULL ? 0 : -1;
}

void ai_shutdown(void)
{
    nn_free(g_net);
    g_net = NULL;
}

const nn_t *ai_network(void)
{
    return g_net;
}

/* best square weight; equal weights broken at random so games vary */
static move_t positional_move(const move_t *moves, int n, unsigned *seed)
{
    int best = 0, ties = 1;

    for (int i = 1; i < n; i++) {
        int w = POS_W[moves[i].row * BOARD_N + moves[i].col];
        int bw = POS_W[moves[best].row * BOARD_N + moves[best].col];

        if (w > bw) {
            best = i;
            ties = 1;
        } else if (w == bw && rand_r(seed) % ++ties == 0) {
            best = i;
        }
    }
    return moves[best];
}

static move_t policy_move(const board_t *b, int color, const move_t *moves, int n)
{
    float logits[BOARD_N * BOARD_N], value;
    int   best = 0;

    nn_eval(g_net, b, color, logits, &value);
    for (int i = 1; i < n; i++)
        if (logits[moves[i].row * BOARD_N + moves[i].col] >
            logits[moves[best].row * BOARD_N + moves[best].col])
            best = i;
    return moves[best];
}

move_t ai_choose_move(const board_t *b, int color, int level, unsigned *seed)
{
    move_t moves[BOARD_N * BOARD_N], mv, none = { -1, -1 };
    int    n = board_legal_moves(b, color, moves);

    if (n == 0)
        return none;
    if (n == 1)
        return moves[0];

    /* without the network, levels 3 and 2 fall through to the next level down */
    switch (level) {
    case 3:
        if (endgame_empties(b) <= ENDGAME_EMPTIES) {
            endgame_solve(b, color, &mv);
            return mv;
        }
        if (g_net != NULL) {
            mcts_opts_t opts = { .max_ms = AI_HARD_MS };
            return mcts_search(g_net, b, color, &opts, NULL);
        }
        /* fall through */
    case 2:
        if (g_net != NULL)
            return policy_move(b, color, moves, n);
        /* fall through */
    default:
        return positional_move(moves, n, seed);
    }
}
