#ifndef NN_H
#define NN_H

/*
 * Policy-value network trained in train/ (file format: see train/model.py).
 *
 * Loaded once at startup and never written afterwards, so every room thread can
 * call nn_eval() on the same nn_t at the same time without locking. nn_eval()
 * keeps its scratch space on the caller's stack (about 150 KB at most; a
 * thread's default stack is 8 MB on Linux).
 */

#include <stddef.h>

#include "common/othello.h"

#define NN_MAX_CHANNELS 128
#define NN_MAX_BLOCKS   16

typedef struct nn nn_t;

/* load a weights file; NULL on failure, with the reason written to err */
nn_t *nn_load(const char *path, char *err, size_t errlen);
void  nn_free(nn_t *net);

/*
 * evaluate board b for `color`, the side to move.
 * logits[k]: raw score of square k = row * 8 + col; illegal squares are NOT masked.
 * *value:    expected result for `color`, in (-1, 1).
 */
void  nn_eval(const nn_t *net, const board_t *b, int color, float logits[64], float *value);

#endif
