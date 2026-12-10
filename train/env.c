/*
 * Batched helpers for training (train/*.py loads this as a shared library).
 *
 * They let Python step many games with one call while using exactly the same
 * rules as the server (common/othello.c).
 *
 * `all` is an array of board_t (64 signed chars each); on the Python side it is
 * an int8 numpy array of shape (n_games, 64), square index = row * 8 + col.
 * `idx` selects which games a call works on.
 */

#include "common/othello.h"

#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#define EXPORT
#endif

EXPORT int env_board_size(void)
{
    return (int)sizeof(board_t);
}

EXPORT void env_init(board_t *all, int n)
{
    for (int i = 0; i < n; i++)
        board_init(&all[i]);
}

/* out[j * 64 + k]: discs flipped if color[j] plays square k on game idx[j]; 0 = illegal */
EXPORT void env_flips(const board_t *all, const int *idx, const int *color, int n,
                      signed char *out)
{
    for (int j = 0; j < n; j++) {
        const board_t *b = &all[idx[j]];
        for (int k = 0; k < BOARD_N * BOARD_N; k++)
            out[j * 64 + k] = (signed char)board_flips(b, color[j], k / BOARD_N, k % BOARD_N);
    }
}

/*
 * color[j] plays square act[j] on game idx[j]. next[j] gets the color to move
 * next (the same color again if the opponent must pass), or -1 if the game is over.
 * Returns the number of illegal moves; those games are left unchanged.
 */
EXPORT int env_apply(board_t *all, const int *idx, const int *color, const int *act, int n,
                     int *next)
{
    int bad = 0;

    for (int j = 0; j < n; j++) {
        board_t *b = &all[idx[j]];

        if (act[j] < 0 || act[j] >= BOARD_N * BOARD_N ||
            board_apply(b, color[j], act[j] / BOARD_N, act[j] % BOARD_N) == 0) {
            next[j] = color[j];
            bad++;
            continue;
        }
        board_next(b, color[j], &next[j]);
    }
    return bad;
}
