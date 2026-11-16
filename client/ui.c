/*
 * UI using ANSI escape codes (docs/architecture.md §8.3). A GUI can replace this file later.
 *
 * Pieces are X (black) / O (white): ● ○ are double-width in some fonts and break alignment.
 *
 * Game screen layout (row numbers are fixed so ui_tick can rewrite row 2 alone):
 *   1  Othello  room #3
 *   2  > X alice (you)  04:52     O bob  05:00          ← clock line, updated every second
 *   3
 *   4       a b c d e f g h
 *   5     1 . . . . . . . .
 *   ...
 *  12     8 . . . . . . . .
 *  13
 *  14    X 2 : O 2
 *  15
 *  16    status
 *  17  > _
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "common/timeutil.h"
#include "client/ui.h"

#define CLOCK_ROW 2

#define CLEAR_SCREEN "\033[2J\033[H"   /* clear, cursor to top-left */
#define SAVE_CURSOR  "\0337"
#define RESTORE_CUR  "\0338"
#define CLEAR_LINE   "\033[2K"

/* ------------------------------------------------------------------ */
/* status line                                                         */
/* ------------------------------------------------------------------ */

void set_status(game_t *g, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g->status, sizeof g->status, fmt, ap);
    va_end(ap);
}

void append_status(game_t *g, const char *fmt, ...)
{
    size_t len = strlen(g->status);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g->status + len, sizeof g->status - len, fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------------ */
/* clocks                                                              */
/* ------------------------------------------------------------------ */

/* Remaining time to display for one side; -1 means untimed (AI). */
static long shown_ms(const game_t *g, int color)
{
    long ms = g->clock_ms[color];

    if (ms < 0)
        return -1;
    if (g->state == ST_PLAYING && color == g->turn) {
        ms -= (long)(now_ms() - g->clock_sync_ms);
        if (ms < 0)
            ms = 0;                     /* the server decides the timeout; we just stop at 0 */
    }
    return ms;
}

/* ms → "mm:ss", rounded up so 00:00 only appears when time has really run out */
static void format_clock(long ms, char out[8])
{
    long s;

    if (ms < 0) {
        snprintf(out, 8, "--:--");
        return;
    }
    s = (ms + 999) / 1000;
    snprintf(out, 8, "%02ld:%02ld", s / 60 % 100, s % 60);
}

static const char *name_of(const game_t *g, int color)
{
    return color == g->my_color ? g->name : g->opp_name;
}

/* Row 2 of the game screen: both clocks while playing, the decision countdown after game over. */
static void print_clock_line(const game_t *g)
{
    if (g->state == ST_PLAYING) {
        char cb[8], cw[8];

        format_clock(shown_ms(g, BLACK), cb);
        format_clock(shown_ms(g, WHITE), cw);
        printf("  %c X %s%s  %s     %c O %s%s  %s",
               g->turn == BLACK ? '>' : ' ', name_of(g, BLACK),
               g->my_color == BLACK ? " (you)" : "", cb,
               g->turn == WHITE ? '>' : ' ', name_of(g, WHITE),
               g->my_color == WHITE ? " (you)" : "", cw);
    } else if (g->state == ST_FINISHED) {
        long long left = g->decide_deadline_ms - now_ms();
        char cd[8];

        format_clock(left < 0 ? 0 : (long)left, cd);
        printf("  Game over. rematch or leave within %s", cd);
    }
}

/* ------------------------------------------------------------------ */
/* screens                                                             */
/* ------------------------------------------------------------------ */

static void render_naming(void)
{
    printf("  ==== Othello ====\n\n");
    printf("  Enter a nickname (1-16 letters, digits or _).\n");
    printf("  Ctrl+D to quit.\n");
}

static void render_lobby(const game_t *g)
{
    printf("  ==== Othello ====    logged in as %s\n\n", g->name);
    printf("  Lobby\n");
    printf("    list          show rooms waiting for an opponent\n");
    printf("    create        open a room and wait\n");
    printf("    join <id>     join someone's room\n");
    printf("    ai            play against the computer\n");
    printf("    help          show commands\n");
}

static void render_waiting(const game_t *g)
{
    printf("  ==== Othello ====    logged in as %s\n\n", g->name);
    printf("  Room #%d: waiting for an opponent...\n", g->room_id);
    printf("  Type 'leave' to cancel.\n");
}

static void render_game(const game_t *g)
{
    int legal[BOARD_N][BOARD_N] = { { 0 } };
    int black, white;

    if (g->state == ST_PLAYING && g->turn == g->my_color) {
        move_t moves[BOARD_N * BOARD_N];
        int n = board_legal_moves(&g->board, g->my_color, moves);
        for (int i = 0; i < n; i++)
            legal[moves[i].row][moves[i].col] = 1;
    }
    board_count(&g->board, &black, &white);

    printf("  Othello  room #%d\n", g->room_id);             /* row 1 */
    print_clock_line(g);                                      /* row 2 */
    printf("\n\n");                                           /* row 3 blank */

    printf("     a b c d e f g h\n");
    for (int r = 0; r < BOARD_N; r++) {
        printf("   %d", r + 1);
        for (int c = 0; c < BOARD_N; c++) {
            char ch = '.';
            if (g->board.cell[r][c] == BLACK)
                ch = 'X';
            else if (g->board.cell[r][c] == WHITE)
                ch = 'O';
            else if (legal[r][c])
                ch = '*';
            printf(" %c", ch);
        }
        printf("\n");
    }
    printf("\n   X %d : O %d", black, white);
    if (g->state == ST_PLAYING)
        printf("    %s", g->turn == g->my_color ? "your turn (* = legal moves)" : "opponent's turn");
    printf("\n");
}

void ui_render(const game_t *g)
{
    printf(CLEAR_SCREEN);
    switch (g->state) {
    case ST_NAMING:   render_naming();   break;
    case ST_LOBBY:    render_lobby(g);   break;
    case ST_WAITING:  render_waiting(g); break;
    case ST_PLAYING:
    case ST_FINISHED: render_game(g);    break;
    }
    printf("\n  %s\n> ", g->status);
    fflush(stdout);
}

/*
 * Only the clock line changes every second. Redrawing the whole screen would wipe what the
 * user is halfway through typing, so: save cursor → jump to row 2 → rewrite it → restore cursor.
 */
void ui_tick(const game_t *g)
{
    if (g->state != ST_PLAYING && g->state != ST_FINISHED)
        return;
    printf(SAVE_CURSOR "\033[%d;1H" CLEAR_LINE, CLOCK_ROW);
    print_clock_line(g);
    printf(RESTORE_CUR);
    fflush(stdout);
}
