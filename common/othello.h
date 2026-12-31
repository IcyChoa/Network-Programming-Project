#ifndef OTHELLO_H
#define OTHELLO_H

/*
 * Othello rules shared by the server, client, and AI.
 * Rows and columns run from 0 to 7. For example, d3 is (2, 3).
 */

#define BOARD_N 8

enum { BLACK = 0, WHITE = 1, EMPTY = 2 };   /* BLACK and WHITE double as array indices */

typedef struct {
    signed char cell[BOARD_N][BOARD_N];
} board_t;

typedef struct {
    int row, col;
} move_t;

typedef enum {
    NEXT_OPPONENT,      /* opponent moves next */
    NEXT_PASS,          /* opponent passes, same player moves again */
    NEXT_GAMEOVER       /* neither player can move */
} next_t;

/* Set up the opening position: white on d4/e5, black on e4/d5. Black moves first. */
void   board_init(board_t *b);

/* Count discs flipped at (row, col). Return 0 for an illegal move. */
int    board_flips(const board_t *b, int color, int row, int col);

/* Apply the move and return the flip count. Illegal moves return 0 and leave the board unchanged. */
int    board_apply(board_t *b, int color, int row, int col);

/* List legal moves for color and return their count. */
int    board_legal_moves(const board_t *b, int color, move_t out[BOARD_N * BOARD_N]);

int    board_has_move(const board_t *b, int color);
void   board_count(const board_t *b, int *black, int *white);

/* If next_color is non-NULL, store the next color or -1 at game over. */
next_t board_next(const board_t *b, int just_moved, int *next_color);

int    color_opponent(int color);
char   color_to_char(int color);            /* BLACK -> 'B', WHITE -> 'W' */
int    color_from_char(char c);             /* 'B' -> BLACK, 'W' -> WHITE, otherwise -1 */

/* Parse a case-insensitive coordinate like "d3". Return 0 on success or -1 on error. */
int    coord_parse(const char *s, int *row, int *col);

/* Format (2, 3) as "d3". */
void   coord_format(int row, int col, char out[3]);

#endif
