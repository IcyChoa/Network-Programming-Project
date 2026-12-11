/*
 * Play two AI agents against each other to measure strength:
 *
 *     bin/arena <agent A> <agent B> [games] [threads]
 *
 * agents:  random               uniform over legal moves
 *          easy, medium, hard   the server's AI levels 1-3 (server/ai.h);
 *                               positional and policy also name levels 1 and 2
 *          mcts:<n>             MCTS with n simulations per move, no endgame search
 *          mcts:<n>ms           MCTS with n milliseconds per move, no endgame search
 *
 * Every game starts with 4 random moves so the games differ. Games come in pairs
 * with the same opening, A playing black in one and white in the other.
 * Uses models/othello_net.bin. Games run on several threads at once, all sharing
 * one network, which also checks that the AI is thread-safe.
 */

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/othello.h"
#include "common/timeutil.h"
#include "server/ai.h"
#include "server/mcts.h"

#define OPENING_PLIES 4

typedef enum { AG_RANDOM, AG_LEVEL, AG_MCTS } kind_t;

typedef struct {
    kind_t      kind;
    int         level;
    mcts_opts_t opts;
    const char *name;
} agent_t;

static agent_t         g_agent[2];               /* [0] = A, [1] = B */
static int             g_games, g_next;
static int             g_result[3];              /* A wins, draws, A losses */
static long long       g_ms[2];
static long            g_moves[2];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static int parse_agent(const char *s, agent_t *a)
{
    memset(a, 0, sizeof *a);
    a->name = s;
    a->kind = AG_LEVEL;
    if (strcmp(s, "random") == 0)
        a->kind = AG_RANDOM;
    else if (strcmp(s, "easy") == 0 || strcmp(s, "positional") == 0)
        a->level = 1;
    else if (strcmp(s, "medium") == 0 || strcmp(s, "policy") == 0)
        a->level = 2;
    else if (strcmp(s, "hard") == 0)
        a->level = 3;
    else if (strncmp(s, "mcts:", 5) == 0) {
        char *end;
        long  n = strtol(s + 5, &end, 10);

        if (n <= 0)
            return -1;
        a->kind = AG_MCTS;
        if (strcmp(end, "ms") == 0)
            a->opts.max_ms = n;
        else if (*end == '\0')
            a->opts.max_sims = (int)n;
        else
            return -1;
    } else
        return -1;
    return 0;
}

static move_t pick(const agent_t *a, const board_t *b, int color, unsigned *seed)
{
    move_t moves[64];
    int    n = board_legal_moves(b, color, moves);

    switch (a->kind) {
    case AG_RANDOM:
        return moves[rand_r(seed) % n];
    case AG_LEVEL:
        return ai_choose_move(b, color, a->level, seed);
    case AG_MCTS:
        return mcts_search(ai_network(), b, color, &a->opts, NULL);
    }
    return moves[0];
}

/* returns 0 / 1 / 2 = A won / draw / A lost */
static int play_game(int game, long long ms[2], long moves[2])
{
    unsigned opening = 1000u + (unsigned)(game / 2);       /* same opening for both colors */
    unsigned seed = 7u * (unsigned)game + 1u;
    int      a_color = game % 2 == 0 ? BLACK : WHITE;
    int      turn = BLACK, ply = 0, nb, nw, mine, theirs;
    board_t  b;

    board_init(&b);
    while (turn >= 0) {
        move_t m;

        if (ply < OPENING_PLIES) {
            move_t legal[64];
            int    n = board_legal_moves(&b, turn, legal);
            m = legal[rand_r(&opening) % n];
        } else {
            int       who = turn == a_color ? 0 : 1;
            long long t0 = now_ms();

            m = pick(&g_agent[who], &b, turn, &seed);
            ms[who] += now_ms() - t0;
            moves[who]++;
        }
        board_apply(&b, turn, m.row, m.col);
        board_next(&b, turn, &turn);
        ply++;
    }
    board_count(&b, &nb, &nw);
    mine = a_color == BLACK ? nb : nw;
    theirs = a_color == BLACK ? nw : nb;
    return mine > theirs ? 0 : mine == theirs ? 1 : 2;
}

static void *worker(void *arg)
{
    (void)arg;
    for (;;) {
        long long ms[2] = { 0, 0 };
        long      moves[2] = { 0, 0 };
        int       game, r;

        pthread_mutex_lock(&g_lock);
        game = g_next < g_games ? g_next++ : -1;
        pthread_mutex_unlock(&g_lock);
        if (game < 0)
            return NULL;

        r = play_game(game, ms, moves);

        pthread_mutex_lock(&g_lock);
        g_result[r]++;
        for (int i = 0; i < 2; i++) {
            g_ms[i] += ms[i];
            g_moves[i] += moves[i];
        }
        pthread_mutex_unlock(&g_lock);
    }
}

int main(int argc, char **argv)
{
    char       err[256];
    int        threads = 8;
    pthread_t *tids;
    long long  t0;

    g_games = 100;
    if (argc < 3 || argc > 5 || parse_agent(argv[1], &g_agent[0]) != 0 ||
        parse_agent(argv[2], &g_agent[1]) != 0) {
        fprintf(stderr, "usage: %s <agent A> <agent B> [games] [threads]\n"
                        "agents: random, easy, medium, hard, mcts:<sims>, mcts:<ms>ms\n", argv[0]);
        return 2;
    }
    if (argc >= 4)
        g_games = atoi(argv[3]);
    if (argc >= 5)
        threads = atoi(argv[4]);
    if (g_games < 2 || threads < 1) {
        fprintf(stderr, "games must be >= 2 and threads >= 1\n");
        return 2;
    }
    g_games -= g_games % 2;                         /* whole pairs */

    if (ai_init("models/othello_net.bin", err, sizeof err) != 0) {
        fprintf(stderr, "%s\n", err);
        return 1;
    }
    tids = calloc(threads, sizeof *tids);
    t0 = now_ms();
    for (int i = 0; i < threads; i++)
        pthread_create(&tids[i], NULL, worker, NULL);
    for (int i = 0; i < threads; i++)
        pthread_join(tids[i], NULL);

    printf("%s vs %s: %d games (%.0f s)\n", g_agent[0].name, g_agent[1].name, g_games,
           (now_ms() - t0) / 1000.0);
    printf("  A wins %d, draws %d, losses %d  ->  A scores %.3f\n", g_result[0], g_result[1],
           g_result[2], (g_result[0] + 0.5 * g_result[1]) / g_games);
    for (int i = 0; i < 2; i++)
        printf("  %s: %.1f ms per move\n", g_agent[i].name,
               g_moves[i] ? (double)g_ms[i] / g_moves[i] : 0.0);
    free(tids);
    ai_shutdown();
    return 0;
}
