#ifndef MCTS_H
#define MCTS_H

/*
 * Monte Carlo tree search guided by the policy-value network (AlphaZero-style PUCT).
 *
 * Each call builds its own tree and frees it before returning; the network is only
 * read. So several room threads can search at the same time.
 */

#include "common/othello.h"
#include "server/nn.h"

typedef struct {
    int   max_sims;     /* stop after this many simulations; 0 = no limit */
    long  max_ms;       /* stop after this many milliseconds; 0 = no limit */
    float c_puct;       /* exploration constant; 0 = default */
} mcts_opts_t;          /* with both limits 0, a default number of simulations is used */

typedef struct {
    int   sims;         /* simulations run */
    float value;        /* expected result for the side to move, from the search */
    int   visits[64];   /* root visits per square (row * 8 + col) */
} mcts_stats_t;

/*
 * Choose a move for `color`, which must have a legal move on b.
 * Returns the most visited move. stats may be NULL.
 * net may be NULL: then every move gets the same prior and positions are valued 0
 * until the search reaches the end of the game (plain UCT). Weak, but it works
 * without a weights file, and the tests use it to check the search itself.
 */
move_t mcts_search(const nn_t *net, const board_t *b, int color,
                   const mcts_opts_t *opts, mcts_stats_t *stats);

#endif
