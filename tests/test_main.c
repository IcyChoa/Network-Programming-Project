/*
 * common/ 模組的單元測試：make test
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common/net.h"
#include "common/othello.h"
#include "common/protocol.h"

static int checks, failures;

#define CHECK(cond)                                                            \
    do {                                                                       \
        checks++;                                                              \
        if (!(cond)) {                                                         \
            failures++;                                                        \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                      \
    } while (0)

/* ---------------- othello ---------------- */

static void test_initial_board(void)
{
    board_t b;
    move_t moves[64];
    int black, white;

    board_init(&b);
    board_count(&b, &black, &white);
    CHECK(black == 2 && white == 2);

    CHECK(board_legal_moves(&b, BLACK, moves) == 4);
    CHECK(board_flips(&b, BLACK, 2, 3) == 1);   /* d3 */
    CHECK(board_flips(&b, BLACK, 3, 2) == 1);   /* c4 */
    CHECK(board_flips(&b, BLACK, 4, 5) == 1);   /* f5 */
    CHECK(board_flips(&b, BLACK, 5, 4) == 1);   /* e6 */
    CHECK(board_flips(&b, BLACK, 0, 0) == 0);   /* 不相鄰 */
    CHECK(board_flips(&b, BLACK, 3, 3) == 0);   /* 已有棋子 */
    CHECK(board_flips(&b, BLACK, -1, 0) == 0);  /* 超出棋盤 */
    CHECK(board_flips(&b, EMPTY, 2, 3) == 0);   /* 不是合法顏色 */
}

static void test_apply(void)
{
    board_t b;
    int black, white, next;

    board_init(&b);
    CHECK(board_apply(&b, BLACK, 2, 3) == 1);
    CHECK(b.cell[2][3] == BLACK && b.cell[3][3] == BLACK);
    board_count(&b, &black, &white);
    CHECK(black == 4 && white == 1);
    CHECK(board_next(&b, BLACK, &next) == NEXT_OPPONENT && next == WHITE);

    /* 不合法時棋盤不變 */
    CHECK(board_apply(&b, BLACK, 0, 0) == 0);
    CHECK(b.cell[0][0] == EMPTY);
}

static void test_multi_direction_flip(void)
{
    board_t b;

    /* 黑下在 (2,2)，同時往右與往下各夾住一顆白 */
    for (int r = 0; r < BOARD_N; r++)
        for (int c = 0; c < BOARD_N; c++)
            b.cell[r][c] = EMPTY;
    b.cell[2][3] = WHITE; b.cell[2][4] = BLACK;
    b.cell[3][2] = WHITE; b.cell[4][2] = BLACK;
    CHECK(board_apply(&b, BLACK, 2, 2) == 2);
    CHECK(b.cell[2][3] == BLACK && b.cell[3][2] == BLACK);
}

static void test_pass_and_gameover(void)
{
    board_t b;
    int next;

    /* 第一列：B W . ，其餘空白。黑可以下 (0,2)；白無步可走。 */
    for (int r = 0; r < BOARD_N; r++)
        for (int c = 0; c < BOARD_N; c++)
            b.cell[r][c] = EMPTY;
    b.cell[0][0] = BLACK;
    b.cell[0][1] = WHITE;
    CHECK(board_has_move(&b, BLACK));
    CHECK(!board_has_move(&b, WHITE));
    CHECK(board_next(&b, BLACK, &next) == NEXT_PASS && next == BLACK);
    CHECK(board_next(&b, WHITE, &next) == NEXT_OPPONENT && next == BLACK);

    /* 下完之後只剩黑子，雙方都無步可走 */
    CHECK(board_apply(&b, BLACK, 0, 2) == 1);
    CHECK(board_next(&b, BLACK, &next) == NEXT_GAMEOVER && next == -1);
}

static void test_random_games(void)
{
    unsigned seed = 12345;

    for (int game = 0; game < 300; game++) {
        board_t b;
        int turn = BLACK, moves_made = 0, ok = 1;

        board_init(&b);
        for (;;) {
            move_t moves[64];
            int n = board_legal_moves(&b, turn, moves), before, after, next, nb, nw;

            if (n == 0) { ok = 0; break; }          /* board_next 保證輪到的人一定有步 */
            board_count(&b, &nb, &nw);
            before = nb + nw;
            move_t mv = moves[rand_r(&seed) % n];
            if (board_apply(&b, turn, mv.row, mv.col) <= 0) { ok = 0; break; }
            board_count(&b, &nb, &nw);
            after = nb + nw;
            if (after != before + 1) { ok = 0; break; }
            moves_made++;
            if (board_next(&b, turn, &next) == NEXT_GAMEOVER)
                break;
            turn = next;
        }
        CHECK(ok);
        CHECK(moves_made <= 60);
    }
}

static void test_coord(void)
{
    int r, c;
    char buf[3];

    CHECK(coord_parse("d3", &r, &c) == 0 && r == 2 && c == 3);
    CHECK(coord_parse("A1", &r, &c) == 0 && r == 0 && c == 0);
    CHECK(coord_parse("h8", &r, &c) == 0 && r == 7 && c == 7);
    CHECK(coord_parse("i1", &r, &c) != 0);
    CHECK(coord_parse("a9", &r, &c) != 0);
    CHECK(coord_parse("a0", &r, &c) != 0);
    CHECK(coord_parse("a", &r, &c) != 0);
    CHECK(coord_parse("a12", &r, &c) != 0);
    coord_format(2, 3, buf);
    CHECK(strcmp(buf, "d3") == 0);
}

/* ---------------- protocol ---------------- */

static void test_protocol(void)
{
    msg_t m;
    long v;

    CHECK(msg_parse("MOVE 2 3", &m) == 0);
    CHECK(m.type == MSG_MOVE && m.argc == 2);
    CHECK(strcmp(m.argv[0], "2") == 0 && strcmp(m.argv[1], "3") == 0);

    CHECK(msg_parse("  HELLO   bob  ", &m) == 0);
    CHECK(m.type == MSG_HELLO && m.argc == 1 && strcmp(m.argv[0], "bob") == 0);

    CHECK(msg_parse("", &m) == -1);
    CHECK(msg_parse("   ", &m) == -1);
    CHECK(msg_parse("FOO 1", &m) == 0 && m.type == MSG_UNKNOWN);
    CHECK(msg_parse("move 2 3", &m) == 0 && m.type == MSG_UNKNOWN);   /* 關鍵字區分大小寫 */
    CHECK(msg_parse("LIST 1 2 3 4 5 6 7 8 9 10", &m) == 0 && m.argc == 10);
    CHECK(strcmp(msg_name(MSG_REMATCH_REQ), "REMATCH_REQ") == 0);

    CHECK(name_is_valid("alice_01"));
    CHECK(!name_is_valid(""));
    CHECK(!name_is_valid("@AI"));
    CHECK(!name_is_valid("a b"));
    CHECK(!name_is_valid("abcdefghijklmnopq"));   /* 17 字元 */
    CHECK(name_is_valid("abcdefghijklmnop"));     /* 16 字元 */

    CHECK(parse_long("7", 0, 7, &v) == 0 && v == 7);
    CHECK(parse_long("8", 0, 7, &v) != 0);
    CHECK(parse_long("-1", 0, 7, &v) != 0);
    CHECK(parse_long("3x", 0, 7, &v) != 0);
    CHECK(parse_long("", 0, 7, &v) != 0);
}

/* ---------------- linebuf ---------------- */

static void write_str(int fd, const char *s)
{
    if (write(fd, s, strlen(s)) != (ssize_t)strlen(s))
        perror("write");
}

static void test_linebuf(void)
{
    int p[2];
    linebuf_t lb;
    char line[MAX_LINE + 1];
    char big[700];

    if (pipe(p) != 0) {
        perror("pipe");
        failures++;
        return;
    }
    lb_init(&lb);

    /* 一次讀到一行半；\r\n 也能處理 */
    write_str(p[1], "HELLO a\r\nLIS");
    CHECK(lb_fill(&lb, p[0]) > 0);
    CHECK(lb_next_line(&lb, line) == LB_LINE && strcmp(line, "HELLO a") == 0);
    CHECK(lb_next_line(&lb, line) == LB_NONE);
    write_str(p[1], "T\n");
    CHECK(lb_fill(&lb, p[0]) > 0);
    CHECK(lb_next_line(&lb, line) == LB_LINE && strcmp(line, "LIST") == 0);

    /* 過長的行（同一次讀到換行）：回報一次，下一行正常 */
    memset(big, 'x', 600);
    big[600] = '\0';
    write_str(p[1], big);
    write_str(p[1], "\nOK\n");
    CHECK(lb_fill(&lb, p[0]) > 0);
    CHECK(lb_next_line(&lb, line) == LB_TOO_LONG);
    CHECK(lb_next_line(&lb, line) == LB_LINE && strcmp(line, "OK") == 0);
    CHECK(lb_next_line(&lb, line) == LB_NONE);

    /* 過長的行跨兩次讀取：只回報一次，尾巴被丟掉 */
    memset(big, 'y', 699);
    big[699] = '\0';
    write_str(p[1], big);
    CHECK(lb_fill(&lb, p[0]) > 0);
    CHECK(lb_next_line(&lb, line) == LB_TOO_LONG);
    CHECK(lb_next_line(&lb, line) == LB_NONE);
    write_str(p[1], "yyyy\nNEXT\n");
    CHECK(lb_fill(&lb, p[0]) > 0);
    CHECK(lb_next_line(&lb, line) == LB_LINE && strcmp(line, "NEXT") == 0);

    /* send_line 會補上 '\n' */
    CHECK(send_line(p[1], "MOVED %c %d %d", 'B', 2, 3) == 0);
    CHECK(lb_fill(&lb, p[0]) > 0);
    CHECK(lb_next_line(&lb, line) == LB_LINE && strcmp(line, "MOVED B 2 3") == 0);

    /* 對方關閉 → lb_fill 回 0 */
    close(p[1]);
    CHECK(lb_fill(&lb, p[0]) == 0);
    close(p[0]);
}

int main(void)
{
    test_initial_board();
    test_apply();
    test_multi_direction_flip();
    test_pass_and_gameover();
    test_random_games();
    test_coord();
    test_protocol();
    test_linebuf();

    printf("%d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
