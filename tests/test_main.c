/*
 * common/ 模組與 server/nn.c 的單元測試：make test
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common/net.h"
#include "common/othello.h"
#include "common/protocol.h"
#include "common/timeutil.h"
#include "server/mcts.h"
#include "server/nn.h"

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

/* ---------------- nn：C 的 forward pass 要跟 PyTorch 一致 ---------------- */

#define NN_WEIGHTS "models/othello_net.bin"
#define NN_SAMPLES "models/othello_net_samples.bin"

static int read_file(const char *path, unsigned char **data, long *len)
{
    FILE *f = fopen(path, "rb");

    if (f == NULL)
        return -1;
    fseek(f, 0, SEEK_END);
    *len = ftell(f);
    rewind(f);
    *data = malloc(*len > 0 ? *len : 1);
    if (*data == NULL || fread(*data, 1, *len, f) != (size_t)*len) {
        free(*data);
        fclose(f);
        return -1;
    }
    fclose(f);
    return 0;
}

/* 把 data 的前 len bytes 寫進暫存檔，回傳 nn_load 的結果是否為 NULL */
static int nn_rejects(const void *data, long len)
{
    char path[] = "/tmp/nn_test_XXXXXX", err[256];
    int  fd = mkstemp(path), rejected;
    nn_t *net;

    if (fd < 0 || write(fd, data, len) != len) {
        perror("nn_rejects");
        return 0;
    }
    close(fd);
    net = nn_load(path, err, sizeof err);
    rejected = net == NULL;
    nn_free(net);
    unlink(path);
    return rejected;
}

static void test_nn(void)
{
    char           err[256];
    unsigned char *w = NULL, *s = NULL;
    long           wlen, slen;
    nn_t          *net;

    CHECK(nn_load("/nonexistent/othello_net.bin", err, sizeof err) == NULL && err[0] != '\0');
    CHECK(nn_rejects("NOPE, not a weights file", 24));

    net = nn_load(NN_WEIGHTS, err, sizeof err);
    if (net == NULL || read_file(NN_WEIGHTS, &w, &wlen) != 0 || read_file(NN_SAMPLES, &s, &slen) != 0) {
        printf("nn: skipped (%s; run train/export.py first)\n", net ? "no samples file" : err);
        nn_free(net);
        free(w);
        return;
    }

    /* 截斷、或多出 bytes 的權重檔都要拒絕 */
    CHECK(nn_rejects(w, wlen / 2));
    CHECK(nn_rejects(w, wlen - 1));

    /* samples: "OTHS", version, n, boards[n][64], colors[n], logits[n][64], values[n] */
    int32_t hdr[2];
    int     n = 0, header_ok = slen >= 12 && memcmp(s, "OTHS", 4) == 0;

    if (header_ok) {
        memcpy(hdr, s + 4, sizeof hdr);
        n = hdr[1];
        header_ok = hdr[0] == 1 && n > 0 && slen == 12 + (long)n * (64 + 4 + 64 * 4 + 4);
    }
    CHECK(header_ok);
    if (header_ok) {
        const unsigned char *boards = s + 12, *colors = boards + n * 64;
        const unsigned char *logits = colors + n * 4, *values = logits + n * 64 * 4;
        float max_diff = 0.0f;
        board_t b;
        int color = BLACK;

        for (int i = 0; i < n; i++) {
            float got[64], want[64], v, want_v;
            int   ok = 1;

            memcpy(b.cell, boards + i * 64, 64);
            memcpy(&color, colors + i * 4, 4);
            memcpy(want, logits + i * 64 * 4, sizeof want);
            memcpy(&want_v, values + i * 4, 4);
            nn_eval(net, &b, color, got, &v);
            for (int k = 0; k <= 64; k++) {
                float g = k < 64 ? got[k] : v, e = k < 64 ? want[k] : want_v;
                float d = fabsf(g - e);

                if (d > max_diff)
                    max_diff = d;
                if (d > 1e-4f + 1e-4f * fabsf(e))
                    ok = 0;
            }
            CHECK(ok);
        }
        printf("nn: %d positions match PyTorch, max difference %.2g\n", n, max_diff);

        /* 速度：MCTS 每一步大約要 nn_eval 幾百次 */
        float lg[64], v;
        long long t0 = now_ms();
        for (int i = 0; i < 200; i++)
            nn_eval(net, &b, color, lg, &v);
        printf("nn: %.2f ms per evaluation\n", (now_ms() - t0) / 200.0);
    }
    nn_free(net);
    free(w);
    free(s);
}

/*
 * ---------------- mcts：殘局的選擇要跟窮舉的精確解一樣好 ----------------
 * 用 net = NULL（平均的 prior、終局才有值）測搜尋本身：正負號、PASS、回傳。
 * 不用網路是因為隨機殘局跟 self-play 看過的局面差很多，prior 可能幾乎是 0，
 * 那時 MCTS 選錯是網路的問題，不是搜尋寫錯；網路的強度另外用 bin/arena 量。
 */

static int solve_passes;          /* solve() 遇到 PASS 的次數，確認測試有涵蓋 PASS */

static int final_sign(const board_t *b, int color)
{
    int nb, nw, d;

    board_count(b, &nb, &nw);
    d = color == BLACK ? nb - nw : nw - nb;
    return (d > 0) - (d < 0);
}

static int solve(const board_t *b, int color);

/* color 下 m 之後，雙方都下最好時的結果（對 color 而言 +1 / 0 / -1） */
static int result_after(const board_t *b, int color, move_t m)
{
    board_t nb = *b;
    int     next;

    board_apply(&nb, color, m.row, m.col);
    board_next(&nb, color, &next);
    if (next < 0)
        return final_sign(&nb, color);
    if (next == color) {                  /* 對手 PASS，同一人再下 */
        solve_passes++;
        return solve(&nb, color);
    }
    return -solve(&nb, next);
}

/* 輪到 color（一定有步）時的精確結果；只用在空格很少的殘局 */
static int solve(const board_t *b, int color)
{
    move_t moves[64];
    int    n = board_legal_moves(b, color, moves), best = -2;

    for (int i = 0; i < n; i++) {
        int r = result_after(b, color, moves[i]);
        if (r > best)
            best = r;
    }
    return best;
}

static void test_mcts(void)
{
    unsigned    seed = 2024;
    int         tested = 0, with_pass = 0;
    mcts_opts_t opts = { .max_sims = 3000 };
    long long   t0 = now_ms();

    while (tested < 100) {
        board_t b;
        move_t  moves[64];
        int     turn = BLACK, empties = 60, n, best, worse = 0, passes_before;

        /* 隨機下到剩 5 個空格 */
        board_init(&b);
        while (turn >= 0 && empties > 5) {
            n = board_legal_moves(&b, turn, moves);
            move_t m = moves[rand_r(&seed) % n];
            board_apply(&b, turn, m.row, m.col);
            empties--;
            board_next(&b, turn, &turn);
        }
        if (turn < 0)
            continue;

        /* 只留下「選錯會變差」的局面 */
        passes_before = solve_passes;
        best = solve(&b, turn);
        n = board_legal_moves(&b, turn, moves);
        for (int i = 0; i < n; i++)
            if (result_after(&b, turn, moves[i]) < best)
                worse++;
        if (worse == 0)
            continue;

        move_t m = mcts_search(NULL, &b, turn, &opts, NULL);
        CHECK(result_after(&b, turn, m) == best);
        tested++;
        if (solve_passes > passes_before)
            with_pass++;
    }
    printf("mcts: %d endgames checked against exact search (%d involve a pass), %.1f s\n",
           tested, with_pass, (now_ms() - t0) / 1000.0);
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
    test_nn();
    test_mcts();

    printf("%d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
