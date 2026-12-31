/*
 * Run common and AI tests with make test.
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
#include "server/ai.h"
#include "server/endgame.h"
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
    CHECK(board_flips(&b, BLACK, 0, 0) == 0);   /* no adjacent discs */
    CHECK(board_flips(&b, BLACK, 3, 3) == 0);   /* occupied square */
    CHECK(board_flips(&b, BLACK, -1, 0) == 0);  /* off the board */
    CHECK(board_flips(&b, EMPTY, 2, 3) == 0);   /* invalid color */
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

    /* An illegal move leaves the board unchanged. */
    CHECK(board_apply(&b, BLACK, 0, 0) == 0);
    CHECK(b.cell[0][0] == EMPTY);
}

static void test_multi_direction_flip(void)
{
    board_t b;

    /* Black at (2, 2) flips one white disc to the right and one below. */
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

    /* Black can play (0, 2), but White must pass. */
    for (int r = 0; r < BOARD_N; r++)
        for (int c = 0; c < BOARD_N; c++)
            b.cell[r][c] = EMPTY;
    b.cell[0][0] = BLACK;
    b.cell[0][1] = WHITE;
    CHECK(board_has_move(&b, BLACK));
    CHECK(!board_has_move(&b, WHITE));
    CHECK(board_next(&b, BLACK, &next) == NEXT_PASS && next == BLACK);
    CHECK(board_next(&b, WHITE, &next) == NEXT_OPPONENT && next == BLACK);

    /* Only black discs remain. Neither player can move. */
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

            if (n == 0) { ok = 0; break; }          /* board_next guarantees a legal move */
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
    CHECK(msg_parse("move 2 3", &m) == 0 && m.type == MSG_UNKNOWN);   /* case-sensitive keywords */
    CHECK(msg_parse("LIST 1 2 3 4 5 6 7 8 9 10", &m) == 0 && m.argc == 10);
    CHECK(strcmp(msg_name(MSG_REMATCH_REQ), "REMATCH_REQ") == 0);

    CHECK(name_is_valid("alice_01"));
    CHECK(!name_is_valid(""));
    CHECK(!name_is_valid("@AI"));
    CHECK(!name_is_valid("a b"));
    CHECK(!name_is_valid("abcdefghijklmnopq"));   /* 17 characters */
    CHECK(name_is_valid("abcdefghijklmnop"));     /* 16 characters */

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

    /* Read a CRLF line and part of the next line together. */
    write_str(p[1], "HELLO a\r\nLIS");
    CHECK(lb_fill(&lb, p[0]) > 0);
    CHECK(lb_next_line(&lb, line) == LB_LINE && strcmp(line, "HELLO a") == 0);
    CHECK(lb_next_line(&lb, line) == LB_NONE);
    write_str(p[1], "T\n");
    CHECK(lb_fill(&lb, p[0]) > 0);
    CHECK(lb_next_line(&lb, line) == LB_LINE && strcmp(line, "LIST") == 0);

    /* Report an overlong line once and preserve the next line in the same read. */
    memset(big, 'x', 600);
    big[600] = '\0';
    write_str(p[1], big);
    write_str(p[1], "\nOK\n");
    CHECK(lb_fill(&lb, p[0]) > 0);
    CHECK(lb_next_line(&lb, line) == LB_TOO_LONG);
    CHECK(lb_next_line(&lb, line) == LB_LINE && strcmp(line, "OK") == 0);
    CHECK(lb_next_line(&lb, line) == LB_NONE);

    /* Across two reads, report the overlong line once and discard its tail. */
    memset(big, 'y', 699);
    big[699] = '\0';
    write_str(p[1], big);
    CHECK(lb_fill(&lb, p[0]) > 0);
    CHECK(lb_next_line(&lb, line) == LB_TOO_LONG);
    CHECK(lb_next_line(&lb, line) == LB_NONE);
    write_str(p[1], "yyyy\nNEXT\n");
    CHECK(lb_fill(&lb, p[0]) > 0);
    CHECK(lb_next_line(&lb, line) == LB_LINE && strcmp(line, "NEXT") == 0);

    /* send_line appends '\n'. */
    CHECK(send_line(p[1], "MOVED %c %d %d", 'B', 2, 3) == 0);
    CHECK(lb_fill(&lb, p[0]) > 0);
    CHECK(lb_next_line(&lb, line) == LB_LINE && strcmp(line, "MOVED B 2 3") == 0);

    /* lb_fill returns 0 when the peer closes the connection. */
    close(p[1]);
    CHECK(lb_fill(&lb, p[0]) == 0);
    close(p[0]);
}

/* ---------------- Compare C inference with PyTorch ---------------- */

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

/* Write the first len bytes to a temporary file and check whether nn_load rejects it. */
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

    /* Reject truncated weights and trailing bytes. */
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

        /* Time nn_eval, which MCTS calls hundreds of times per move. */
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
 * Compare MCTS outcomes with exhaustive search.
 * Use uniform priors and terminal scores to test signs, passes, and backpropagation.
 * The network may assign near-zero priors to strong moves in random endgames.
 * Measure playing strength separately with bin/arena.
 */

static int solve_passes;          /* count passes to verify coverage */

static int sgn(int x)
{
    return (x > 0) - (x < 0);
}

static int final_diff(const board_t *b, int color)
{
    int nb, nw;

    board_count(b, &nb, &nw);
    return color == BLACK ? nb - nw : nw - nb;
}

static int solve(const board_t *b, int color);

/* Final disc difference for color after move m under optimal play. Its sign gives the outcome. */
static int result_after(const board_t *b, int color, move_t m)
{
    board_t nb = *b;
    int     next;

    board_apply(&nb, color, m.row, m.col);
    board_next(&nb, color, &next);
    if (next < 0)
        return final_diff(&nb, color);
    if (next == color) {                  /* opponent passes, same player moves again */
        solve_passes++;
        return solve(&nb, color);
    }
    return -solve(&nb, next);
}

/* Solve small endgames without pruning. The current player must have a legal move. */
static int solve(const board_t *b, int color)
{
    move_t moves[64];
    int    n = board_legal_moves(b, color, moves), best = -65;

    for (int i = 0; i < n; i++) {
        int r = result_after(b, color, moves[i]);
        if (r > best)
            best = r;
    }
    return best;
}

/* Play randomly to the target empty count. Return the next color or -1 at game over. */
static int random_position(board_t *b, int empties, unsigned *seed)
{
    move_t moves[64];
    int    turn = BLACK, left = 60;

    board_init(b);
    while (turn >= 0 && left > empties) {
        int    n = board_legal_moves(b, turn, moves);
        move_t m = moves[rand_r(seed) % n];

        board_apply(b, turn, m.row, m.col);
        left--;
        board_next(b, turn, &turn);
    }
    return turn;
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
        int     turn = random_position(&b, 5, &seed), n, best, worse = 0, passes_before;

        if (turn < 0)
            continue;

        /* Keep positions where the move changes the outcome. MCTS ignores the winning margin. */
        passes_before = solve_passes;
        best = sgn(solve(&b, turn));
        n = board_legal_moves(&b, turn, moves);
        for (int i = 0; i < n; i++)
            if (sgn(result_after(&b, turn, moves[i])) < best)
                worse++;
        if (worse == 0)
            continue;

        move_t m = mcts_search(NULL, &b, turn, &opts, NULL);
        CHECK(sgn(result_after(&b, turn, m)) == best);
        tested++;
        if (solve_passes > passes_before)
            with_pass++;
    }
    printf("mcts: %d endgames checked against exact search (%d involve a pass), %.1f s\n",
           tested, with_pass, (now_ms() - t0) / 1000.0);
}

/* ---------------- Check alpha-beta scores and moves against exhaustive search ---------------- */

static void test_endgame(void)
{
    unsigned  seed = 31;
    int       tested = 0, with_pass = 0;
    long long solver_ms = 0, worst_ms = 0;

    while (tested < 210) {
        board_t   b;
        move_t    m;
        int       empties = ENDGAME_EMPTIES - tested % ENDGAME_EMPTIES;   /* cycle from 7 down to 1 */
        int       turn = random_position(&b, empties, &seed), best, value, passes_before;
        long long t0;

        if (turn < 0)
            continue;
        CHECK(endgame_empties(&b) == empties);

        passes_before = solve_passes;
        best = solve(&b, turn);
        t0 = now_ms();
        value = endgame_solve(&b, turn, &m);
        t0 = now_ms() - t0;
        solver_ms += t0;
        if (t0 > worst_ms)
            worst_ms = t0;

        CHECK(value == best);
        CHECK(board_flips(&b, turn, m.row, m.col) > 0);
        CHECK(result_after(&b, turn, m) == best);
        tested++;
        if (solve_passes > passes_before)
            with_pass++;
    }
    printf("endgame: %d positions with 1-%d empties match exhaustive search (%d involve a pass), "
           "solver %lld ms total, %lld ms worst\n",
           tested, ENDGAME_EMPTIES, with_pass, solver_ms, worst_ms);
}

/* ---------------- Check legal AI moves with and without the network ---------------- */

static int is_corner(move_t m)
{
    return (m.row == 0 || m.row == 7) && (m.col == 0 || m.col == 7);
}

/* Check all levels throughout the game. Easy should take any available corner. */
static void check_levels(unsigned *seed, const char *label)
{
    unsigned rseed = 99;
    int      positions = 0, corner_chances = 0, legal = 1, takes_corner = 1, exact = 1;

    for (int game = 0; game < 30; game++) {
        board_t b;
        int     turn = BLACK;

        board_init(&b);
        while (turn >= 0) {
            move_t moves[64], m;
            int    n = board_legal_moves(&b, turn, moves), corner = 0;
            int    empties = endgame_empties(&b);

            for (int i = 0; i < n; i++)
                corner |= is_corner(moves[i]);
            for (int level = 1; level <= 3; level++) {
                if (level == 3 && empties > ENDGAME_EMPTIES)
                    continue;                       /* Test the one-second Hard search separately. */
                m = ai_choose_move(&b, turn, level, seed);
                if (board_flips(&b, turn, m.row, m.col) == 0)
                    legal = 0;
                if (level == 1 && corner && !is_corner(m))
                    takes_corner = 0;
                if (level == 3 && result_after(&b, turn, m) != solve(&b, turn))
                    exact = 0;
            }
            positions++;
            corner_chances += corner;

            m = moves[rand_r(&rseed) % n];
            board_apply(&b, turn, m.row, m.col);
            board_next(&b, turn, &turn);
        }
    }
    CHECK(legal);
    CHECK(takes_corner && corner_chances > 0);
    CHECK(exact);
    printf("ai (%s): levels 1-3 legal in %d positions, easy took the corner in all %d chances\n",
           label, positions, corner_chances);
}

static void test_ai(void)
{
    unsigned  seed = 5;
    board_t   b;
    move_t    m;
    char      err[256];
    long long t0;
    int       turn;

    /* Return {-1, -1} when no moves are legal. */
    memset(&b, EMPTY, sizeof b);
    b.cell[0][0] = BLACK;
    for (int level = 1; level <= 3; level++) {
        m = ai_choose_move(&b, WHITE, level, &seed);
        CHECK(m.row == -1 && m.col == -1);
    }

    /* Without weights, use Easy except for exact endgame search on Hard. */
    check_levels(&seed, "no network");

    if (access(NN_WEIGHTS, R_OK) != 0) {
        printf("ai: %s not found, network levels skipped\n", NN_WEIGHTS);
        return;
    }
    CHECK(ai_init(NN_WEIGHTS, err, sizeof err) == 0);
    CHECK(ai_network() != NULL);
    check_levels(&seed, "network");

    /* Check the time budget for Hard in the midgame. */
    seed = 8;
    turn = random_position(&b, 40, &seed);
    t0 = now_ms();
    m = ai_choose_move(&b, turn, 3, &seed);
    t0 = now_ms() - t0;
    CHECK(turn >= 0 && board_flips(&b, turn, m.row, m.col) > 0);
    CHECK(t0 >= AI_HARD_MS - 50 && t0 <= AI_HARD_MS + 300);
    printf("ai: hard took %lld ms on a 40-empty position\n", t0);

    ai_shutdown();
    CHECK(ai_network() == NULL);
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
    test_endgame();
    test_ai();

    printf("%d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
