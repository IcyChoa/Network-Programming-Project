#ifndef OTHELLO_H
#define OTHELLO_H

/*
 * 黑白棋規則模組：server（裁判）、client（本地檢查）、AI 共用。
 * 座標一律 row、col 皆為 0–7；介面上的 "d3" 是 col 'd'(3)、row '3'(2)。
 */

#define BOARD_N 8

enum { BLACK = 0, WHITE = 1, EMPTY = 2 };   /* BLACK / WHITE 可直接當陣列索引 */

typedef struct {
    signed char cell[BOARD_N][BOARD_N];
} board_t;

typedef struct {
    int row, col;
} move_t;

typedef enum {
    NEXT_OPPONENT,      /* 換對手下 */
    NEXT_PASS,          /* 對手無步可走，同一人繼續下 */
    NEXT_GAMEOVER       /* 雙方都無步可走，終局 */
} next_t;

/* 初始盤面：d4、e5 白，e4、d5 黑。黑先。 */
void   board_init(board_t *b);

/* 在 (row, col) 下 color 會翻幾顆。0 表示不合法。 */
int    board_flips(const board_t *b, int color, int row, int col);

/* 落子並翻子，回傳翻了幾顆。不合法時回 0，棋盤不變。 */
int    board_apply(board_t *b, int color, int row, int col);

/* 列出 color 所有合法手，回傳個數。 */
int    board_legal_moves(const board_t *b, int color, move_t out[BOARD_N * BOARD_N]);

int    board_has_move(const board_t *b, int color);
void   board_count(const board_t *b, int *black, int *white);

/* just_moved 剛下完，接下來輪到誰。next_color 可為 NULL；終局時設為 -1。 */
next_t board_next(const board_t *b, int just_moved, int *next_color);

int    color_opponent(int color);
char   color_to_char(int color);            /* BLACK → 'B'，WHITE → 'W' */
int    color_from_char(char c);             /* 'B' → BLACK，'W' → WHITE，其他 → -1 */

/* "d3" → row 2、col 3（大小寫皆可）。成功回 0，失敗回 -1。 */
int    coord_parse(const char *s, int *row, int *col);

/* row 2、col 3 → "d3" */
void   coord_format(int row, int col, char out[3]);

#endif
