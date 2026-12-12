/*
 * User commands -> protocol messages
 */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "client/input.h"
#include "client/ui.h"
#include "common/protocol.h"

#define MAX_WORDS 4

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

static int is_command(const char *word, const char *cmd)
{
    if (word[0] == '/')
        word++;
    return strcasecmp(word, cmd) == 0;
}

static void str_to_lower(char *s)
{
    for (; *s != '\0'; s++)
        *s = (char)tolower((unsigned char)*s);
}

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
        set_status(g, "Failed to send message to server.");
}

static const char *help_text(cstate_t s)
{
    switch (s) {
    case ST_NAMING:   return "Enter a nickname (1-16 chars: letters, digits, or '_').";
    case ST_LOBBY:    return "Commands: list, create, ai [1-3], join <id>";
    case ST_WAITING:  return "Type 'leave' to cancel and return to lobby.";
    case ST_PLAYING:  return "Type 'help' to view available commands.";
    case ST_FINISHED: return "Type 'help' to view available commands.";
    }
    return "";
}

static void handle_chat_input(game_t *g, const char *raw_line)
{
    const char *text = msg_tail_text(raw_line, 1);

    if (strcmp(g->opp_name, AI_NAME) == 0) {
        set_status(g, "Chat is unavailable in AI mode. (Type 'help' to view available commands.)");
        return;
    }
    if (text == NULL) {
        set_status(g, "Usage: chat <message> (Type 'help' to view available commands.)");
        return;
    }
    if (strlen(text) > CHAT_MAX_LEN) {
        set_status(g, "Message is too long (max %d characters).", CHAT_MAX_LEN);
        return;
    }
    send_cmd(g, "CHAT %s", text);
}

static void on_naming(game_t *g, char **w, int n)
{
    if (n != 1 || !name_is_valid(w[0])) {
        set_status(g, "Invalid nickname. Use 1-16 chars (letters, digits, or '_').");
        return;
    }
    send_cmd(g, "%s %s", msg_name(MSG_HELLO), w[0]);
    set_status(g, "Logging in as %s...", w[0]);
}

static void on_lobby(game_t *g, char **w, int n)
{
    long id, level;

    if (n == 1 && is_command(w[0], "list"))
        send_cmd(g, "%s", msg_name(MSG_LIST));
    else if (n == 1 && is_command(w[0], "create"))
        send_cmd(g, "%s", msg_name(MSG_CREATE));
    else if (is_command(w[0], "ai")) {
        if (n == 1)
            send_cmd(g, "CREATE AI");
        else if (n == 2 && parse_long(w[1], 1, 3, &level) == 0)
            send_cmd(g, "CREATE AI %ld", level);
        else
            set_status(g, "Usage: ai [1-3]");
    } else if (is_command(w[0], "join")) {
        if (n != 2 || parse_long(w[1], 1, 1000000000L, &id) != 0)
            set_status(g, "Usage: join <id> (type 'list' to see open rooms)");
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
    char coord_buf[16];

    if (n == 1 && is_command(w[0], "resign")) {
        send_cmd(g, "RESIGN");
        return;
    }
    if (n == 1 && is_command(w[0], "leave")) {
        send_cmd(g, "LEAVE");
        return;
    }

    if (n == 1 && strlen(w[0]) < sizeof(coord_buf)) {
        snprintf(coord_buf, sizeof(coord_buf), "%s", w[0]);
        str_to_lower(coord_buf);
        if (coord_parse(coord_buf, &row, &col) == 0) {
            if (g->turn != g->my_color)
                set_status(g, "Not your turn. (Type 'help' to view available commands.)");
            else if (board_flips(&g->board, g->my_color, row, col) == 0)
                set_status(g, "Illegal move: %s. Legal moves are marked '*'.", coord_buf);
            else
                send_cmd(g, "MOVE %d %d", row, col);
            return;
        }
    }

    set_status(g, "Unknown command. (Type 'help' to view available commands.)");
}

static void on_finished(game_t *g, char **w, int n)
{
    if (n == 1 && is_command(w[0], "rematch")) {
        if (g->rematch_sent) {
            set_status(g, "Rematch already requested, waiting for %s...", g->opp_name);
            return;
        }
        send_cmd(g, "REMATCH");
        g->rematch_sent = 1;
        set_status(g, "Rematch requested, waiting for %s...", g->opp_name);
    } else if (n == 1 && is_command(w[0], "leave"))
        send_cmd(g, "LEAVE");
    else
        set_status(g, "Game over. (Type 'help' to view available commands.)");
}

void input_on_line(game_t *g, const char *line)
{
    char buf[MAX_LINE + 1];
    char first_word[MAX_LINE + 1];
    char *w[MAX_WORDS];
    int n;

    g->show_help = 0;

    if ((g->state == ST_PLAYING || g->state == ST_FINISHED) &&
        sscanf(line, " %512s", first_word) == 1 &&
        (is_command(first_word, "chat") || is_command(first_word, "c"))) {
        handle_chat_input(g, line);
        ui_render(g);
        return;
    }

    snprintf(buf, sizeof buf, "%s", line);
    n = split_words(buf, w);
    if (n == 0) {
        ui_render(g);
        return;
    }
    if (n > MAX_WORDS) {
        set_status(g, "Too many arguments. %s", help_text(g->state));
        ui_render(g);
        return;
    }

    if (n == 1 && is_command(w[0], "help")) {
        if (g->state == ST_PLAYING || g->state == ST_FINISHED)
            g->show_help = 1;
        else
            set_status(g, "%s", help_text(g->state));
    } else {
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