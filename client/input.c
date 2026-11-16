/*
 * User commands → protocol messages (docs/architecture.md §8.1)
 *
 * Commands are case-insensitive and may start with '/'. Local checks only improve UX;
 * the server still validates everything. input.c never changes g->state (handler.c does).
 *
 *   ST_NAMING   任何輸入 → name_is_valid() → HELLO name
 *   ST_LOBBY    list → LIST；create → CREATE；ai → CREATE AI；join <id> → JOIN id
 *   ST_WAITING  leave → LEAVE
 *   ST_PLAYING  d3 → coord_parse() + board_flips() 檢查，且 turn == my_color 才送 MOVE row col
 *               resign → RESIGN；leave → LEAVE
 *   ST_FINISHED rematch → REMATCH；leave → LEAVE
 *   不允許的指令只在本地顯示錯誤，不送出。
 */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>

#include "client/input.h"
#include "client/ui.h"
#include "common/protocol.h"

#define MAX_WORDS 4

/* Split buf in place on spaces/tabs, output to w. Returns word count, or MAX_WORDS+1 if too many. */
static int split_words(char *buf, char *w[MAX_WORDS])
{
    char *save = NULL, *tok;
    int n = 0;

    for (tok = strtok_r(buf, " \t", &save); tok; tok = strtok_r(NULL, " \t", &save)) {
        if (n == MAX_WORDS)
            return MAX_WORDS + 1;
        w[n++] = tok;
    }
    return n;
}

/* Does the word match the command? Case-insensitive, optional leading '/'. */
static int is_command(const char *word, const char *cmd)
{
    if (word[0] == '/')
        word++;
    return strcasecmp(word, cmd) == 0;
}

/* send_line, but a failure goes to the status line instead of perror */
static void send_cmd(game_t *g, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void send_cmd(game_t *g, const char *fmt, ...)
{
    char buf[LINE_BUF];
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = vformat_line(buf, fmt, ap);
    va_end(ap);
    if (n < 0 || send_all(g->sock, buf, (size_t)n) < 0)
        set_status(g, "Failed to send to server.");
}

static const char *help_text(cstate_t s)
{
    switch (s) {
    case ST_NAMING:   return "Type a nickname (1-16 letters, digits or _).";
    case ST_LOBBY:    return "Commands: list, create, ai, join <id>, help";
    case ST_WAITING:  return "Commands: leave, help";
    case ST_PLAYING:  return "Commands: <move> e.g. d3, resign, leave, help";
    case ST_FINISHED: return "Commands: rematch, leave, help";
    }
    return "";
}

static void on_naming(game_t* g, char** w, int n){
    if(n != 1 || !name_is_valid(w[0])){
        set_status(g, "Invalid name. Names are 1-16 letters, digits or _ ");
        return;
    }
    send_cmd(g, "%s %s", msg_name(MSG_HELLO) ,w[0]);
    set_status(g, "Logging in as %s", w[0]);
}


static void on_lobby(game_t *g, char **w, int n)
{
    long id;

    if (n == 1 && is_command(w[0], "list"))
        send_cmd(g, "%s", msg_name(MSG_LIST));
    else if (n == 1 && is_command(w[0], "create"))
        send_cmd(g, "%s", msg_name(MSG_CREATE));
    else if (n == 1 && is_command(w[0], "ai"))
        send_cmd(g, "CREATE AI");
    else if (is_command(w[0], "join")) {
        if (n != 2 || parse_long(w[1], 1, 1000000000L, &id) != 0)
            set_status(g, "Usage: join <room id>   (type 'list' to see rooms)");
        else
            send_cmd(g, "JOIN %ld", id);
    } else
        set_status(g, "Unknown command. %s", help_text(g->state));
}

static void on_waiting(game_t *g, char **w, int n)
{
    if (n == 1 && is_command(w[0], "leave"))
        send_cmd(g, "LEAVE");
    else
        set_status(g, "Waiting for an opponent. %s", help_text(g->state));
}

static void on_playing(game_t *g, char **w, int n)
{
    int row, col;

    if (n == 1 && is_command(w[0], "resign"))
        send_cmd(g, "RESIGN");
    else if (n == 1 && is_command(w[0], "leave"))
        send_cmd(g, "LEAVE");
    else if (n == 1 && coord_parse(w[0], &row, &col) == 0) {
        if (g->turn != g->my_color)
            set_status(g, "It's not your turn.");
        else if (board_flips(&g->board, g->my_color, row, col) == 0)
            set_status(g, "Illegal move: %s. Legal moves are marked *.", w[0]);
        else
            send_cmd(g, "MOVE %d %d", row, col);
    } else
        set_status(g, "Unknown command. %s", help_text(g->state));
}

static void on_finished(game_t *g, char **w, int n)
{
    if (n == 1 && is_command(w[0], "rematch")) {
        if (g->rematch_sent) {
            set_status(g, "Rematch already requested, waiting for %s.", g->opp_name);
            return;
        }
        send_cmd(g, "REMATCH");
        g->rematch_sent = 1;
        set_status(g, "Rematch requested, waiting for %s...", g->opp_name);
    } else if (n == 1 && is_command(w[0], "leave"))
        send_cmd(g, "LEAVE");
    else
        set_status(g, "Game over. %s", help_text(g->state));
}

void input_on_line(game_t *g, const char *line)
{
    char buf[MAX_LINE + 1];
    char *w[MAX_WORDS];
    int n;

    snprintf(buf, sizeof buf, "%s", line);
    // split line into words, n is number of words.
    n = split_words(buf, w);
    if (n == 0)
        return;
    if (n > MAX_WORDS) {
        set_status(g, "Too many words. %s", help_text(g->state));
        ui_render(g);
        return;
    }

    if (is_command(w[0], "help"))
        set_status(g, "%s", help_text(g->state));
    else {
        switch (g->state) {
        case ST_NAMING:   on_naming(g, w, n);   break;
        case ST_LOBBY:    on_lobby(g, w, n);    break;
        case ST_WAITING:  on_waiting(g, w, n);  break;
        case ST_PLAYING:  on_playing(g, w, n);  break;
        case ST_FINISHED: on_finished(g, w, n); break;
        }
    }
    ui_render(g);
}

