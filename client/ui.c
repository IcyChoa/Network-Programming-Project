/*
 * Full-framed Unicode & ANSI Terminal UI
 * - Renders the active input prompt (> <input_buf>) INSIDE the double-line outer frame on every screen.
 * - Handles East-Asian ambiguous box-drawing widths so every LOGO line aligns vertically on the right border.
 * - Updates game clocks safely via top-left home anchoring (\033[H) and restores cursor to the exact end
 *   of g->input_buf so live typing is never interrupted.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "common/timeutil.h"
#include "client/ui.h"

#define CLEAR_SCREEN "\033[2J\033[3J\033[H"

#define C_RESET      "\033[0m"
#define C_BOLD       "\033[1m"
#define C_DIM        "\033[90m"
#define C_RED        "\033[91m"
#define C_GREEN      "\033[92m"
#define C_YELLOW     "\033[93m"
#define C_BLUE       "\033[94m"
#define C_MAGENTA    "\033[95m"
#define C_CYAN       "\033[96m"
#define C_WHITE      "\033[97m"

#define LEFT_W       50
#define RIGHT_W      30
#define CHAT_ROWS    12

/* ------------------------------------------------------------------ */
/* status helpers                                                      */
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
/* UTF-8 display width & padding helpers                               */
/* ------------------------------------------------------------------ */

static int utf8_char_width(const unsigned char *s, int *bytes)
{
    if (s[0] < 0x80) {
        *bytes = 1;
        return 1;
    }
    if ((s[0] & 0xE0) == 0xC0 && s[1]) {
        *bytes = 2;
        return 1;
    }
    if ((s[0] & 0xF0) == 0xE0 && s[1] && s[2]) {
        *bytes = 3;
        return 2;
    }
    if ((s[0] & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        *bytes = 4;
        return 2;
    }
    *bytes = 1;
    return 1;
}

static int str_disp_width(const char *s)
{
    int w = 0, b = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        w += utf8_char_width(p, &b);
        p += b;
    }
    return w;
}

static void print_clipped_padded(const char *s, int max_cols, int pad_to_cols)
{
    const unsigned char *p = (const unsigned char *)s;
    int used = 0, b = 0;

    while (*p) {
        int cw = utf8_char_width(p, &b);
        if (used + cw > max_cols)
            break;
        fwrite(p, 1, (size_t)b, stdout);
        used += cw;
        p += b;
    }
    while (used < pad_to_cols) {
        putchar(' ');
        used++;
    }
}

/* Helper to print the active input line inside the frame */
static void print_framed_input_line(const game_t *g, int inner_w, int indent)
{
    int max_show = inner_w - indent - 3;
    const char *shown = g->input_buf;
    int slen = g->input_len;

    if (slen > max_show && max_show > 0)
        shown += (slen - max_show);

    printf("║" C_RESET "%*s" C_GREEN C_BOLD "> " C_RESET C_WHITE, indent, "");
    print_clipped_padded(shown, max_show, inner_w - indent - 2);
    printf(C_CYAN "║\n");
}

/* ------------------------------------------------------------------ */
/* clocks                                                              */
/* ------------------------------------------------------------------ */

static long shown_ms(const game_t *g, int color)
{
    long ms = g->clock_ms[color];

    if (ms < 0)
        return -1;
    if (g->state == ST_PLAYING && color == g->turn) {
        ms -= (long)(now_ms() - g->clock_sync_ms);
        if (ms < 0)
            ms = 0;
    }
    return ms;
}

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

static void print_player_clock_cell(const game_t *g, int color, int cell_w)
{
    if (g->state == ST_FINISHED && color == WHITE) {
        long long left = g->decide_deadline_ms - now_ms();
        char cd[8], line[64];
        format_clock(left < 0 ? 0 : (long)left, cd);
        snprintf(line, sizeof line, "  Decide rematch/leave within %s", cd);
        printf(C_YELLOW);
        print_clipped_padded(line, cell_w, cell_w);
        printf(C_RESET);
        return;
    }

    int active = (g->state == ST_PLAYING && g->turn == color);
    int is_me  = (g->my_color == color);
    char label[40], clk[8];

    snprintf(label, sizeof label, "%s%s", name_of(g, color), is_me ? " (you)" : "");
    format_clock(shown_ms(g, color), clk);

    if (active)
        printf("    " C_GREEN C_BOLD ">" C_RESET " ");
    else
        printf("      ");

    if (color == BLACK)
        printf(C_WHITE C_BOLD "[X]" C_RESET " ");
    else
        printf(C_CYAN C_BOLD "[O]" C_RESET " ");

    int name_w = cell_w - 20;
    if (is_me)
        printf(C_YELLOW);
    else
        printf(C_BLUE);
    print_clipped_padded(label, name_w - 1, name_w);
    printf(C_RESET);

    if (active)
        printf(C_GREEN C_BOLD "%s" C_RESET "     ", clk);
    else
        printf(C_DIM "%s" C_RESET "     ", clk);
}

/* ------------------------------------------------------------------ */
/* Screen 1: Naming (Login)                                            */
/* ------------------------------------------------------------------ */

static void render_naming(const game_t *g)
{
    const int W = 76;
    static const char *const LOGO[] = {
        "██████╗ ████████╗██╗  ██╗███████╗██╗     ██╗      ██████╗ ",
        "██╔═══██╗╚══██╔══╝██║  ██║██╔════╝██║     ██║     ██╔═══██╗",
        "██║   ██║   ██║   ███████║█████╗  ██║     ██║     ██║   ██║",
        "██║   ██║   ██║   ██╔══██║██╔══╝  ██║     ██║     ██║   ██║",
        "╚██████╔╝   ██║   ██║  ██║███████╗███████╗███████╗╚██████╔╝",
        " ╚═════╝    ╚═╝   ╚═╝  ╚═╝╚══════╝╚══════╝╚══════╝ ╚═════╝ "
    };

    /* Row 1 */
    printf(C_CYAN "╔");
    for (int i = 0; i < W; i++) printf("═");
    printf("╗\n");

    /* Row 2 */
    printf("║%*s║\n", W, "");

    /* Rows 3..8: Anchor right border at exact column (W + 2) so it never drifts */
    for (int i = 0; i < 6; i++) {
        int row = 3 + i;
        printf(C_CYAN "║" C_RESET "%*s" C_YELLOW C_BOLD "%s" C_RESET,
               W, "", "");
        printf("\033[%d;11H" C_YELLOW C_BOLD "%s" C_RESET, row, LOGO[i]);
        printf("\033[%d;%dH" C_CYAN "║\n", row, W + 2);
    }

    /* Row 9 */
    printf("║%*s║\n", W, "");

    /* Row 10 */
    printf("╠");
    for (int i = 0; i < W; i++) printf("─");
    printf("╣\n");

    /* Row 11 */
    printf("║%*s║\n", W, "");

    /* Row 12 */
    printf("║" C_RESET "   " C_WHITE C_BOLD);
    print_clipped_padded("Welcome to Othello Online!", W - 3, W - 3);
    printf(C_CYAN "║\n");

    /* Row 13 */
    printf("║" C_RESET "   " C_DIM);
    print_clipped_padded("Press Ctrl+D at any time to quit.", W - 3, W - 3);
    printf(C_CYAN "║\n");

    /* Row 14 */
    printf("║%*s║\n", W, "");

    /* Row 15: Prompt + live input inside frame */
    const char *prompt = "   Enter a nickname to join the lobby: ";
    int pw = (int)strlen(prompt);
    printf("║" C_RESET C_WHITE "%s" C_GREEN C_BOLD "> " C_RESET C_WHITE, prompt);
    print_clipped_padded(g->input_buf, W - pw - 3, W - pw - 2);
    printf(C_CYAN "║\n");

    /* Row 16: Rule hint directly below prompt */
    printf("║" C_RESET "   " C_DIM);
    print_clipped_padded("(1-16 chars: letters, digits, or '_')", W - 3, W - 3);
    printf(C_CYAN "║\n");

    /* Row 17 */
    printf("║%*s║\n", W, "");

    /* Row 18: Status / error line inside frame */
    printf("║" C_RESET "   ");
    if (g->status[0] != '\0') {
        int is_err = (strncmp(g->status, "Invalid", 7) == 0 ||
                      strncmp(g->status, "That", 4) == 0 ||
                      strncmp(g->status, "Server", 6) == 0);
        printf("%s", is_err ? C_RED : C_YELLOW);
        print_clipped_padded(g->status, W - 3, W - 3);
    } else {
        print_clipped_padded("", W - 3, W - 3);
    }
    printf(C_CYAN "║\n");

    /* Row 19: Bottom border */
    printf("╚");
    for (int i = 0; i < W; i++) printf("═");
    printf("╝" C_RESET "\n");

    /* Exact cursor position on Row 15 right after "> <input_buf>" */
    int cur_col = 1 + pw + 2 + g->input_len + 1;
    printf("\033[15;%dH", cur_col);
    fflush(stdout);
}

/* ------------------------------------------------------------------ */
/* Screen 2: Lobby & Waiting                                           */
/* ------------------------------------------------------------------ */

static void render_lobby_or_waiting(const game_t *g)
{
    const int W = 68;
    char right_tag[40];
    snprintf(right_tag, sizeof right_tag, "Player: %s", g->name);
    int rw = (int)strlen(right_tag);
    const char *title = "  OTHELLO ONLINE LOBBY";
    int tw = (int)strlen(title);

    /* Row 1 */
    printf(C_CYAN "╔");
    for (int i = 0; i < W; i++) printf("═");
    printf("╗\n");

    /* Row 2 */
    printf("║" C_WHITE C_BOLD "%s" C_RESET "%*s" C_YELLOW C_BOLD "%s  " C_CYAN "║\n",
           title, W - tw - rw - 2, "", right_tag);

    /* Row 3 */
    printf("╠");
    for (int i = 0; i < W; i++) printf("─");
    printf("╣\n");

    /* Row 4 */
    printf("║%*s║\n", W, "");

    int input_row;
    if (g->state == ST_LOBBY) {
        char welcome[64];
        snprintf(welcome, sizeof welcome, "Welcome, %s!", g->name);

        /* Row 5 */
        printf("║" C_RESET "  " C_GREEN C_BOLD);
        print_clipped_padded(welcome, W - 2, W - 2);
        printf(C_CYAN "║\n");

        /* Row 6 */
        printf("║" C_RESET "  " C_WHITE);
        print_clipped_padded("Check the following commands to start playing!", W - 2, W - 2);
        printf(C_CYAN "║\n");

        /* Row 7 */
        printf("║%*s║\n", W, "");

        /* Rows 8..13 */
        const int IW = W - 6;
        printf("║" C_RESET "  " C_DIM "┌");
        for (int i = 0; i < IW; i++) printf("─");
        printf("┐" C_RESET "  " C_CYAN "║\n");

        static const struct { const char *cmd, *desc; } CMDS[] = {
            { "list",      "Show rooms waiting for an opponent" },
            { "create",    "Open a new room and wait" },
            { "join <id>", "Join an existing room by ID" },
            { "ai [1-3]",  "Play vs AI (1:Easy  2:Normal  3:Hard)" },
        };
        for (int i = 0; i < 4; i++) {
            printf("║" C_RESET "  " C_DIM "│" C_RESET "  " C_YELLOW C_BOLD);
            print_clipped_padded(CMDS[i].cmd, 12, 12);
            printf(C_RESET C_WHITE);
            print_clipped_padded(CMDS[i].desc, IW - 14, IW - 14);
            printf(C_DIM "│" C_RESET "  " C_CYAN "║\n");
        }

        printf("║" C_RESET "  " C_DIM "└");
        for (int i = 0; i < IW; i++) printf("─");
        printf("┘" C_RESET "  " C_CYAN "║\n");

        input_row = 16; /* 14:blank, 15:status, 16:input, 17:blank, 18:bottom */
    } else {
        char wait_msg[80];
        snprintf(wait_msg, sizeof wait_msg, "Room #%d created. Waiting for an opponent to join...", g->room_id);

        /* Row 5 */
        printf("║" C_RESET "  " C_YELLOW C_BOLD);
        print_clipped_padded(wait_msg, W - 2, W - 2);
        printf(C_CYAN "║\n");

        /* Row 6 */
        printf("║" C_RESET "  " C_DIM);
        print_clipped_padded("Type 'leave' to cancel and return to the lobby.", W - 2, W - 2);
        printf(C_CYAN "║\n");

        input_row = 9; /* 7:blank, 8:status, 9:input, 10:blank, 11:bottom */
    }

    printf("║%*s║\n", W, "");

    /* Status row inside frame */
    printf("║" C_RESET "  ");
    if (g->status[0] != '\0') {
        printf(C_MAGENTA);
        print_clipped_padded(g->status, W - 2, W - 2);
    } else {
        print_clipped_padded("", W - 2, W - 2);
    }
    printf(C_CYAN "║\n");

    /* Input row inside frame */
    print_framed_input_line(g, W, 2);

    printf("║%*s║\n", W, "");
    printf("╚");
    for (int i = 0; i < W; i++) printf("═");
    printf("╝" C_RESET "\n");

    int shown_len = g->input_len > (W - 5) ? (W - 5) : g->input_len;
    printf("\033[%d;%dH", input_row, 6 + shown_len);
    fflush(stdout);
}

/* ------------------------------------------------------------------ */
/* Screen 3: Game Arena (Single-pane for AI, Dual-pane with Chat for 2P)*/
/* ------------------------------------------------------------------ */

typedef struct {
    char text[RIGHT_W + 4];
    int  align_right;
    int  is_sender;
} chat_line_t;

static void build_chat_lines(const game_t *g, chat_line_t out[CHAT_ROWS])
{
    chat_line_t all[CHAT_HISTORY * 8];
    int total = 0;

    for (int i = 0; i < CHAT_ROWS; i++) {
        out[i].text[0] = '\0';
        out[i].align_right = 0;
        out[i].is_sender = 0;
    }

    for (int m = 0; m < g->chat_count; m++) {
        const chat_entry_t *e = &g->chat_msgs[m];

        if (total > 0 && total < CHAT_HISTORY * 8) {
            all[total].text[0] = '\0';
            all[total].align_right = 0;
            all[total].is_sender = 0;
            total++;
        }

        if (!e->is_me) {
            if (total < CHAT_HISTORY * 8) {
                snprintf(all[total].text, sizeof all[total].text, "%s", e->sender);
                all[total].align_right = 0;
                all[total].is_sender = 1;
                total++;
            }
            const int max_w = RIGHT_W - 4;
            const unsigned char *p = (const unsigned char *)e->text;
            while (*p && total < CHAT_HISTORY * 8) {
                int used = 0, bytes = 0, b = 0;
                while (p[bytes]) {
                    int cw = utf8_char_width(p + bytes, &b);
                    if (used + cw > max_w)
                        break;
                    used += cw;
                    bytes += b;
                }
                if (bytes == 0)
                    utf8_char_width(p, &bytes);
                memcpy(all[total].text, p, (size_t)bytes);
                all[total].text[bytes] = '\0';
                all[total].align_right = 0;
                all[total].is_sender = 0;
                total++;
                p += bytes;
            }
        } else {
            const int max_w = RIGHT_W - 3;
            const unsigned char *p = (const unsigned char *)e->text;
            while (*p && total < CHAT_HISTORY * 8) {
                int used = 0, bytes = 0, b = 0;
                while (p[bytes]) {
                    int cw = utf8_char_width(p + bytes, &b);
                    if (used + cw > max_w)
                        break;
                    used += cw;
                    bytes += b;
                }
                if (bytes == 0)
                    utf8_char_width(p, &bytes);
                memcpy(all[total].text, p, (size_t)bytes);
                all[total].text[bytes] = '\0';
                all[total].align_right = 1;
                all[total].is_sender = 0;
                total++;
                p += bytes;
            }
        }
    }

    int start = total > CHAT_ROWS ? total - CHAT_ROWS : 0;
    for (int i = start; i < total; i++)
        out[i - start] = all[i];
}

static void print_right_chat_cell(int row_idx, const chat_line_t chat[CHAT_ROWS])
{
    const chat_line_t *cl = &chat[row_idx];
    if (cl->text[0] == '\0') {
        printf("%*s", RIGHT_W, "");
        return;
    }

    int dw = str_disp_width(cl->text);
    if (!cl->align_right) {
        printf("  %s", cl->is_sender ? (C_BLUE C_BOLD) : C_WHITE);
        print_clipped_padded(cl->text, RIGHT_W - 4, RIGHT_W - 2);
        printf(C_RESET);
    } else {
        int pad_l = RIGHT_W - 1 - dw;
        if (pad_l < 2)
            pad_l = 2;
        printf("%*s" C_YELLOW "%s" C_RESET " ", pad_l, "", cl->text);
    }
}

static void print_board_header_row(int pane_w)
{
    const char *hdr = "    a  b  c  d  e  f  g  h  "; /* exact 28 cols */
    const int BOARD_TOTAL_W = 30;
    int pad_l = (pane_w - BOARD_TOTAL_W) / 2;
    int pad_r = pane_w - (int)strlen(hdr) - pad_l;
    printf("%*s" C_DIM "%s" C_RESET "%*s", pad_l, "", hdr, pad_r, "");
}

static void print_board_border_row(int pane_w, int is_top)
{
    const int BOARD_TOTAL_W = 30;
    int pad_l = (pane_w - BOARD_TOTAL_W) / 2;
    int pad_r = pane_w - BOARD_TOTAL_W - pad_l;
    printf("%*s" C_DIM "   %s─────────────────────────%s" C_RESET "%*s",
           pad_l, "", is_top ? "┌" : "└", is_top ? "┐" : "┘", pad_r, "");
}

static void print_board_play_row(const game_t *g, int r, const int legal[BOARD_N][BOARD_N], int pane_w)
{
    const int BOARD_TOTAL_W = 30;
    int pad_l = (pane_w - BOARD_TOTAL_W) / 2;
    int pad_r = pane_w - BOARD_TOTAL_W - pad_l;

    printf("%*s" C_DIM " %d │" C_RESET, pad_l, "", r + 1);
    for (int c = 0; c < BOARD_N; c++) {
        int is_last = (r == g->last_row && c == g->last_col);
        if (g->board.cell[r][c] == BLACK) {
            printf(" %sX" C_RESET " ", is_last ? (C_CYAN C_BOLD) : (C_WHITE C_BOLD));
        } else if (g->board.cell[r][c] == WHITE) {
            printf(" %sO" C_RESET " ", is_last ? (C_CYAN C_BOLD) : (C_BLUE C_BOLD));
        } else if (legal[r][c]) {
            printf(" " C_GREEN C_BOLD "*" C_RESET " ");
        } else {
            printf(" " C_DIM "." C_RESET " ");
        }
    }
    printf(C_DIM " │" C_RESET "%*s", pad_r, "");
}

static int game_input_row(const game_t *g)
{
    return g->show_help ? 24 : 21;
}

static void render_game(const game_t *g)
{
    int legal[BOARD_N][BOARD_N] = { { 0 } };
    int black, white;
    chat_line_t chat[CHAT_ROWS];
    int is_ai = (strcmp(g->opp_name, AI_NAME) == 0);
    int pane_w = is_ai ? 68 : LEFT_W;
    int full_w = is_ai ? 68 : (LEFT_W + 1 + RIGHT_W);

    if (g->state == ST_PLAYING && g->turn == g->my_color) {
        move_t moves[BOARD_N * BOARD_N];
        int n = board_legal_moves(&g->board, g->my_color, moves);
        for (int i = 0; i < n; i++)
            legal[moves[i].row][moves[i].col] = 1;
    }
    board_count(&g->board, &black, &white);
    if (!is_ai)
        build_chat_lines(g, chat);

    /* Row 1: Top border */
    printf(C_CYAN "╔");
    for (int i = 0; i < pane_w; i++) printf("═");
    if (!is_ai) {
        printf("╦");
        for (int i = 0; i < RIGHT_W; i++) printf("═");
    }
    printf("╗\n");

    /* Row 2: Header */
    char room_tag[16];
    snprintf(room_tag, sizeof room_tag, "ROOM #%d", g->room_id);
    const char *arena_title = "  * OTHELLO ARENA";
    int atw = (int)strlen(arena_title);
    int rtw = (int)strlen(room_tag);

    printf("║" C_WHITE C_BOLD "%s" C_RESET "%*s" C_CYAN C_BOLD "%s  " C_CYAN "║",
           arena_title, pane_w - atw - rtw - 2, "", room_tag);
    if (!is_ai) {
        printf(C_YELLOW C_BOLD);
        print_clipped_padded("  LIVE CHAT", RIGHT_W, RIGHT_W);
        printf(C_CYAN "║");
    }
    printf("\n");

    /* Row 3: Header divider */
    printf("╠");
    for (int i = 0; i < pane_w; i++) printf("═");
    if (!is_ai) {
        printf("╬");
        for (int i = 0; i < RIGHT_W; i++) printf("═");
    }
    printf("╣\n");

    /* Row 4: Clock Row BLACK */
    printf(C_CYAN "║" C_RESET);
    print_player_clock_cell(g, BLACK, pane_w);
    printf(C_CYAN "║" C_RESET);
    if (!is_ai) {
        print_right_chat_cell(0, chat);
        printf(C_CYAN "║" C_RESET);
    }
    printf("\n");

    /* Row 5: Clock Row WHITE */
    printf(C_CYAN "║" C_RESET);
    print_player_clock_cell(g, WHITE, pane_w);
    printf(C_CYAN "║" C_RESET);
    if (!is_ai) {
        print_right_chat_cell(1, chat);
        printf(C_CYAN "║" C_RESET);
    }
    printf("\n");

    /* Row 6: Thin divider under clocks */
    printf(C_CYAN "║" C_DIM "  ");
    for (int i = 0; i < pane_w - 4; i++) printf("─");
    printf("  " C_CYAN "║" C_RESET);
    if (!is_ai) {
        print_right_chat_cell(2, chat);
        printf(C_CYAN "║" C_RESET);
    }
    printf("\n");

    /* Row 7: Column letters a..h */
    printf(C_CYAN "║" C_RESET);
    print_board_header_row(pane_w);
    printf(C_CYAN "║" C_RESET);
    if (!is_ai) {
        print_right_chat_cell(3, chat);
        printf(C_CYAN "║" C_RESET);
    }
    printf("\n");

    /* Row 8: Board top border */
    printf(C_CYAN "║" C_RESET);
    print_board_border_row(pane_w, 1);
    printf(C_CYAN "║" C_RESET);
    if (!is_ai) {
        print_right_chat_cell(4, chat);
        printf(C_CYAN "║" C_RESET);
    }
    printf("\n");

    /* Rows 9..16: 8 Board rows */
    for (int r = 0; r < BOARD_N; r++) {
        printf(C_CYAN "║" C_RESET);
        print_board_play_row(g, r, legal, pane_w);
        printf(C_CYAN "║" C_RESET);
        if (!is_ai) {
            if (r < 7) {
                print_right_chat_cell(5 + r, chat);
            } else {
                printf(C_DIM);
                for (int i = 0; i < RIGHT_W; i++) printf("─");
                printf(C_RESET);
            }
            printf(C_CYAN "║" C_RESET);
        }
        printf("\n");
    }

    /* Row 17: Board bottom border + right chat hint */
    printf(C_CYAN "║" C_RESET);
    print_board_border_row(pane_w, 0);
    printf(C_CYAN "║" C_RESET);
    if (!is_ai) {
        printf(C_DIM);
        print_clipped_padded("  Type: chat <message>", RIGHT_W, RIGHT_W);
        printf(C_CYAN "║" C_RESET);
    }
    printf("\n");

    /* Row 18: Score & Turn */
    char info_line[64];
    const char *turn_badge = (g->state == ST_FINISHED)
        ? "GAME OVER"
        : (g->turn == g->my_color ? "YOUR TURN (* = legal)" : "OPPONENT'S TURN");
    snprintf(info_line, sizeof info_line, "  Score: X %d : O %d   |   %s", black, white, turn_badge);
    printf(C_CYAN "║" C_RESET "%s", (g->state == ST_PLAYING && g->turn == g->my_color) ? (C_GREEN C_BOLD) : C_WHITE);
    print_clipped_padded(info_line, pane_w, pane_w);
    printf(C_CYAN "║" C_RESET);
    if (!is_ai) {
        printf("%*s" C_CYAN "║" C_RESET, RIGHT_W, "");
    }
    printf("\n");

    /* Row 19: Split-to-full-width divider */
    printf(C_CYAN "╠");
    for (int i = 0; i < pane_w; i++) printf("═");
    if (!is_ai) {
        printf("╨");
        for (int i = 0; i < RIGHT_W; i++) printf("═");
    }
    printf("╣\n");

    /* Row 20: Status message line */
    printf("║" C_RESET "  " C_YELLOW);
    print_clipped_padded(g->status, full_w - 2, full_w - 2);
    printf(C_CYAN "║\n");

    /* Optional expanded help guide (extends outer double-line frame by 3 compact rows) */
    if (g->show_help) {
        printf("║" C_RESET "  " C_DIM);
        print_clipped_padded("Commands:", full_w - 2, full_w - 2);
        printf(C_CYAN "║\n");

        printf("║" C_RESET "    " C_DIM);
        print_clipped_padded("<coord> (e.g. d3): place disc   |   chat <msg> (or c): send chat",
                             full_w - 4, full_w - 4);
        printf(C_CYAN "║\n");

        printf("║" C_RESET "    " C_DIM);
        print_clipped_padded("resign: forfeit   |   rematch: play again   |   leave: exit room",
                             full_w - 4, full_w - 4);
        printf(C_CYAN "║\n");
    }

    /* Row 21 (or 27): Active input row inside double-line frame */
    print_framed_input_line(g, full_w, 2);

    /* Row 22 (or 28): Bottom outer border */
    printf("╚");
    for (int i = 0; i < full_w; i++) printf("═");
    printf("╝" C_RESET "\n");

    int shown_len = g->input_len > (full_w - 5) ? (full_w - 5) : g->input_len;
    printf("\033[%d;%dH", game_input_row(g), 6 + shown_len);
    fflush(stdout);
}

/* ------------------------------------------------------------------ */
/* Public UI Entry Points                                              */
/* ------------------------------------------------------------------ */

void ui_render(const game_t *g)
{
    printf(CLEAR_SCREEN);
    switch (g->state) {
    case ST_NAMING:   render_naming(g);           break;
    case ST_LOBBY:
    case ST_WAITING:  render_lobby_or_waiting(g); break;
    case ST_PLAYING:
    case ST_FINISHED: render_game(g);             break;
    }
}

void ui_tick(const game_t *g)
{
    if (g->state != ST_PLAYING && g->state != ST_FINISHED)
        return;

    int is_ai = (strcmp(g->opp_name, AI_NAME) == 0);
    int pane_w = is_ai ? 68 : LEFT_W;
    int full_w = is_ai ? 68 : (LEFT_W + 1 + RIGHT_W);
    int shown_len = g->input_len > (full_w - 5) ? (full_w - 5) : g->input_len;

    /* Update exact rows 4 & 5, then restore cursor to the end of input_buf */
    printf("\033[4;2H");
    print_player_clock_cell(g, BLACK, pane_w);
    printf("\033[5;2H");
    print_player_clock_cell(g, WHITE, pane_w);
    printf("\033[%d;%dH", game_input_row(g), 6 + shown_len);
    fflush(stdout);
}