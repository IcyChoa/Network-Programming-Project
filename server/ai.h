#ifndef AI_H
#define AI_H

#include <stddef.h>

#include "common/othello.h"
#include "server/nn.h"

/*
 * AI levels:
 *   1 Easy    positional bot: takes the square with the best classic weight
 *             (corners good, squares next to corners bad), no look-ahead
 *   2 Medium  the trained network's top move, no search
 *   3 Hard    MCTS guided by the network, about AI_HARD_MS per move, and exact
 *             search once ENDGAME_EMPTIES squares or fewer are empty
 * Without the network, levels 2 and 3 play like level 1 (Hard still solves the
 * endgame exactly).
 */
#define AI_LEVEL_MIN     1
#define AI_LEVEL_MAX     3
#define AI_LEVEL_DEFAULT 2
#define AI_HARD_MS       1000

/*
 * Load the network once, before any room thread starts; it is read-only after
 * that and shared by all rooms. Returns 0, or -1 with a message in err (the AI
 * still works, see above).
 */
int    ai_init(const char *weights_path, char *err, size_t errlen);
void   ai_shutdown(void);

/* the loaded network, or NULL */
const nn_t *ai_network(void);

/* move for `color` at `level`; {-1, -1} if color has no legal move. Thread-safe. */
move_t ai_choose_move(const board_t *b, int color, int level, unsigned *seed);

#endif
