#include "othello.h"

#include <ctype.h>
#include <stddef.h>

static const int DIRS[8][2] = {
    {-1, -1}, {-1, 0}, {-1, 1},
    { 0, -1},          { 0, 1},
    { 1, -1}, { 1, 0}, { 1, 1},
};

static int in_bounds(int r, int c)
{
    return r >= 0 && r < BOARD_N && c >= 0 && c < BOARD_N;
}

int color_opponent(int color)
{
    return color == BLACK ? WHITE : BLACK;
}

char color_to_char(int color)
{
    return color == BLACK ? 'B' : 'W';
}

int color_from_char(char c)
{
    if (c == 'B')
        return BLACK;
    if (c == 'W')
        return WHITE;
    return -1;
}

void board_init(board_t *b)
{
    for (int r = 0; r < BOARD_N; r++)
        for (int c = 0; c < BOARD_N; c++)
            b->cell[r][c] = EMPTY;
    b->cell[3][3] = WHITE;
    b->cell[3][4] = BLACK;
    b->cell[4][3] = BLACK;
    b->cell[4][4] = WHITE;
}

static int flips_in_dir(const board_t *b, int color, int row, int col, int dr, int dc)
{
    int opp = color_opponent(color);
    int r = row + dr, c = col + dc, n = 0;

    while (in_bounds(r, c) && b->cell[r][c] == opp) {
        n++;
        r += dr;
        c += dc;
    }
    if (n > 0 && in_bounds(r, c) && b->cell[r][c] == color)
        return n;
    return 0;
}

int board_flips(const board_t *b, int color, int row, int col)
{
    int total = 0;

    if (color != BLACK && color != WHITE)
        return 0;
    if (!in_bounds(row, col) || b->cell[row][col] != EMPTY)
        return 0;
    for (int d = 0; d < 8; d++)
        total += flips_in_dir(b, color, row, col, DIRS[d][0], DIRS[d][1]);
    return total;
}

int board_apply(board_t *b, int color, int row, int col)
{
    int total = 0;

    if (board_flips(b, color, row, col) == 0)
        return 0;
    for (int d = 0; d < 8; d++) {
        int dr = DIRS[d][0], dc = DIRS[d][1];
        int n = flips_in_dir(b, color, row, col, dr, dc);
        for (int k = 1; k <= n; k++)
            b->cell[row + k * dr][col + k * dc] = (signed char)color;
        total += n;
    }
    b->cell[row][col] = (signed char)color;
    return total;
}

int board_legal_moves(const board_t *b, int color, move_t out[BOARD_N * BOARD_N])
{
    int n = 0;

    for (int r = 0; r < BOARD_N; r++) {
        for (int c = 0; c < BOARD_N; c++) {
            if (board_flips(b, color, r, c) > 0) {
                out[n].row = r;
                out[n].col = c;
                n++;
            }
        }
    }
    return n;
}

int board_has_move(const board_t *b, int color)
{
    for (int r = 0; r < BOARD_N; r++)
        for (int c = 0; c < BOARD_N; c++)
            if (board_flips(b, color, r, c) > 0)
                return 1;
    return 0;
}

void board_count(const board_t *b, int *black, int *white)
{
    int nb = 0, nw = 0;

    for (int r = 0; r < BOARD_N; r++) {
        for (int c = 0; c < BOARD_N; c++) {
            if (b->cell[r][c] == BLACK)
                nb++;
            else if (b->cell[r][c] == WHITE)
                nw++;
        }
    }
    if (black)
        *black = nb;
    if (white)
        *white = nw;
}

next_t board_next(const board_t *b, int just_moved, int *next_color)
{
    int opp = color_opponent(just_moved);
    next_t result;
    int next;

    if (board_has_move(b, opp)) {
        result = NEXT_OPPONENT;
        next = opp;
    } else if (board_has_move(b, just_moved)) {
        result = NEXT_PASS;
        next = just_moved;
    } else {
        result = NEXT_GAMEOVER;
        next = -1;
    }
    if (next_color)
        *next_color = next;
    return result;
}

int coord_parse(const char *s, int *row, int *col)
{
    int c, r;

    if (s == NULL || s[0] == '\0' || s[1] == '\0' || s[2] != '\0')
        return -1;
    c = tolower((unsigned char)s[0]) - 'a';
    r = s[1] - '1';
    if (!in_bounds(r, c))
        return -1;
    *row = r;
    *col = c;
    return 0;
}

void coord_format(int row, int col, char out[3])
{
    out[0] = (char)('a' + col);
    out[1] = (char)('1' + row);
    out[2] = '\0';
}
