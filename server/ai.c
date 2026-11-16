#include "server/ai.h"

#include <stdlib.h>

/* choose a move for the given color, currently random */
move_t ai_choose_move(const board_t *b, int color, unsigned *seed)
{
    move_t moves[BOARD_N * BOARD_N];
    move_t none = { -1, -1 };
    int n = board_legal_moves(b, color, moves);

    if (n == 0)
        return none;
    return moves[rand_r(seed) % n];
}
