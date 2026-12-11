/*
 * Negamax with alpha-beta pruning on the final disc difference.
 *
 * A value is always from the view of the side to move. Normally the next
 * position belongs to the opponent, so its value is negated. If the side to move
 * has no legal move it passes: the opponent moves from the same position, and if
 * the opponent cannot move either the game is over.
 */

#include "server/endgame.h"

#include <stddef.h>

#define WORST (-65)             /* below any disc difference */

int endgame_empties(const board_t *b)
{
    int n = 0;

    for (int r = 0; r < BOARD_N; r++)
        for (int c = 0; c < BOARD_N; c++)
            n += b->cell[r][c] == EMPTY;
    return n;
}

static int disc_diff(const board_t *b, int color)
{
    int nb, nw;

    board_count(b, &nb, &nw);
    return color == BLACK ? nb - nw : nw - nb;
}

/* value for `color` within (alpha, beta); `passed` = the previous player had no move */
static int search(const board_t *b, int color, int alpha, int beta, int passed, move_t *best)
{
    move_t moves[BOARD_N * BOARD_N];
    int    n = board_legal_moves(b, color, moves), value = WORST;

    if (n == 0) {
        if (passed)                                     /* neither side can move */
            return disc_diff(b, color);
        return -search(b, color_opponent(color), -beta, -alpha, 1, NULL);
    }
    for (int i = 0; i < n; i++) {
        board_t nb = *b;
        int     v;

        board_apply(&nb, color, moves[i].row, moves[i].col);
        v = -search(&nb, color_opponent(color), -beta, -alpha, 0, NULL);
        if (v > value) {
            value = v;
            if (best != NULL)
                *best = moves[i];
            if (v > alpha)
                alpha = v;
            if (alpha >= beta)
                break;                                  /* the opponent will avoid this line */
        }
    }
    return value;
}

int endgame_solve(const board_t *b, int color, move_t *best)
{
    best->row = best->col = -1;
    return search(b, color, WORST, -WORST, 0, best);
}
