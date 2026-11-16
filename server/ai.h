#ifndef AI_H
#define AI_H

#include "common/othello.h"

move_t ai_choose_move(const board_t *b, int color, unsigned *seed);

#endif
