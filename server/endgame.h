#ifndef ENDGAME_H
#define ENDGAME_H

/*
 * Exact endgame search: with few empty squares left, search every line to the
 * end of the game and play the move with the best final disc difference.
 * Stateless and thread-safe.
 */

#include "common/othello.h"

#define ENDGAME_EMPTIES 7       /* the Hard AI switches to exact search at this many empties */

int endgame_empties(const board_t *b);

/*
 * Best move for `color`, who must have a legal move. Returns the final disc
 * difference (color's discs minus the opponent's) when both sides play perfectly,
 * and puts the move that reaches it in *best. Cost grows about 5x per extra empty
 * square, so only call it near the end of the game.
 */
int endgame_solve(const board_t *b, int color, move_t *best);

#endif
