/*
 * handles server messages and updates game state
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "common/timeutil.h"
#include "client/handler.h"
#include "client/ui.h"

static int opp_left;            /* OPP_LEFT arrived and the LOBBY that follows has not */

static int parse_color(const char *s)
{
    return (s[0] != '\0' && s[1] == '\0') ? color_from_char(s[0]) : -1;
}

static const char *err_text(const char *code)
{
    static const struct { const char *code, *text; } T[] = {
        { E_NAME_TAKEN,    "That nickname is already taken, please try another." },
        { E_NAME_INVALID,  "Invalid nickname. Use 1-16 chars (letters, digits, or '_')." },
        { E_NO_SUCH_ROOM,  "Room not found (it may be full or closed)." },
        { E_NOT_YOUR_TURN, "It is not your turn." },
        { E_ILLEGAL_MOVE,  "Illegal move." },
        { E_SERVER_FULL,   "Server is full, please try again later." },
    };
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++)
        if (strcmp(code, T[i].code) == 0)
            return T[i].text;
    return NULL;
}

static const char *reason_text(const char *r)
{
    if (strcmp(r, R_NORMAL) == 0)     return "no more moves";
    if (strcmp(r, R_RESIGN) == 0)     return "resignation";
    if (strcmp(r, R_TIMEOUT) == 0)    return "time out";
    if (strcmp(r, R_DISCONNECT) == 0) return "opponent disconnected";
    return r;
}

static void push_chat(game_t *g, const char *sender, const char *text)
{
    chat_entry_t *slot;

    if (g->chat_count < CHAT_HISTORY) {
        slot = &g->chat_msgs[g->chat_count++];
    } else {
        for (int i = 1; i < CHAT_HISTORY; i++)
            g->chat_msgs[i - 1] = g->chat_msgs[i];
        slot = &g->chat_msgs[CHAT_HISTORY - 1];
    }
    snprintf(slot->sender, sizeof slot->sender, "%s", sender);
    snprintf(slot->text, sizeof slot->text, "%s", text);
    slot->is_me = (strcmp(sender, g->name) == 0);
}

void handler_on_line(game_t *g, const char *line)
{
    msg_t m;

    if (msg_parse(line, &m) != 0)
        return;

    long id;
    switch (m.type) {
    case MSG_WELCOME: {
        if (m.argc < 1)
            break;
        snprintf(g->name, sizeof(g->name), "%s", m.argv[0]);
        g->state = ST_LOBBY;
        g->last_row = -1;
        g->last_col = -1;
        set_status(g, "Welcome, %s!", g->name);
        break;
    }

    case MSG_ERR: {
        const char *text = m.argc >= 1 ? err_text(m.argv[0]) : NULL;
        if (text)
            set_status(g, "%s", text);
        else
            set_status(g, "Error: %s", m.argc >= 1 ? m.argv[0] : "?");
        break;
    }

    case MSG_ROOMS: {
        long n;
        if (m.argc < 1 || parse_long(m.argv[0], 0, 1000000000L, &n) != 0)
            break;
        if (n == 0) {
            set_status(g, "No open rooms available.");
            break;
        }
        set_status(g, "Open rooms:");
        for (int i = 1; i < m.argc && i < MAX_ARGS; i++) {
            const char *colon = strchr(m.argv[i], ':');
            if (colon)
                append_status(g, "  #%.*s (%s)", (int)(colon - m.argv[i]), m.argv[i], colon + 1);
        }
        break;
    }

    case MSG_WAITING: {
        if (m.argc != 1 || parse_long(m.argv[0], 1, 1000000000L, &id) != 0)
            break;
        g->room_id = (int)id;
        g->state = ST_WAITING;
        g->chat_count = 0;
        g->show_help = 0;
        set_status(g, "Room #%d created, waiting for an opponent...", g->room_id);
        break;
    }

    case MSG_START: {
        int c = m.argc == 4 ? parse_color(m.argv[1]) : -1;
        if (c < 0 || parse_long(m.argv[0], 1, 1000000000L, &id) != 0)
            break;
        if (g->room_id != (int)id)
            g->chat_count = 0;
        g->room_id = (int)id;
        g->my_color = c;
        snprintf(g->opp_name, sizeof(g->opp_name), "%s", m.argv[2]);
        board_init(&g->board);
        g->turn = BLACK;
        g->state = ST_PLAYING;
        g->clock_ms[BLACK] = g->clock_ms[WHITE] = TOTAL_MS;
        g->clock_sync_ms = now_ms();
        g->rematch_sent = 0;
        g->show_help = 0;
        g->last_row = -1;
        g->last_col = -1;
        set_status(g, "You are %s. (Type 'help' to view available commands.)",
                   c == BLACK ? "[X]" : "[O]");
        break;
    }

    case MSG_TURN: {
        long b, w;
        int t = m.argc == 3 ? parse_color(m.argv[0]) : -1;
        if (t < 0 || parse_long(m.argv[1], -1, TOTAL_MS, &b) != 0
                  || parse_long(m.argv[2], -1, TOTAL_MS, &w) != 0)
            break;
        g->turn = t;
        g->clock_ms[BLACK] = b;
        g->clock_ms[WHITE] = w;
        g->clock_sync_ms = now_ms();
        break;
    }

    case MSG_MOVED: {
        long row, col;
        char where[3];
        int c = m.argc == 3 ? parse_color(m.argv[0]) : -1;
        if (c < 0 || parse_long(m.argv[1], 0, 7, &row) != 0
                  || parse_long(m.argv[2], 0, 7, &col) != 0)
            break;
        if (board_apply(&g->board, c, (int)row, (int)col) == 0) {
            set_status(g, "[Warning: local board out of sync]");
            break;
        }
        g->last_row = (int)row;
        g->last_col = (int)col;
        coord_format((int)row, (int)col, where);
        set_status(g, "%s played %s.", c == g->my_color ? "You" : g->opp_name, where);
        break;
    }

    /*
     * PASS, REMATCH_REQ and OPP_LEFT add to the status line instead of replacing it: they
     * follow a message the player still needs (the move just played, the game result).
     */
    case MSG_PASS: {
        int c = m.argc == 1 ? parse_color(m.argv[0]) : -1;
        if (c < 0)
            break;
        append_status(g, "  %s %s no legal moves and must pass.",
                      c == g->my_color ? "You" : g->opp_name,
                      c == g->my_color ? "have" : "has");
        break;
    }

    case MSG_GAMEOVER: {
        long b, w;
        int lb, lw, winner;
        const char *result;
        if (m.argc != 4 || parse_long(m.argv[2], 0, 64, &b) != 0
                    || parse_long(m.argv[3], 0, 64, &w) != 0)
            break;
        winner = parse_color(m.argv[0]);
        result = winner < 0 ? "Draw" : winner == g->my_color ? "You win!" : "You lose.";
        g->state = ST_FINISHED;
        g->decide_deadline_ms = now_ms() + DECIDE_MS;
        g->rematch_sent = 0;
        g->show_help = 0;
        set_status(g, "%s (%s)  X %ld : O %ld.", result, reason_text(m.argv[1]), b, w);
        board_count(&g->board, &lb, &lw);
        if (lb != b || lw != w)
            append_status(g, " [sync %d:%d]", lb, lw);
        break;
    }

    case MSG_CHAT: {
        const char *text;
        if (m.argc < 2)
            break;
        text = msg_tail_text(m.raw, 2);
        if (text != NULL)
            push_chat(g, m.argv[0], text);
        break;
    }

    case MSG_REMATCH_REQ:
        append_status(g, "  %s wants a rematch.", g->opp_name);
        break;

    case MSG_OPP_LEFT:
        append_status(g, "  %s left.", g->opp_name);
        opp_left = 1;
        break;

    /*
     * When the opponent leaves, the server sends GAMEOVER, OPP_LEFT and LOBBY back to back;
     * keep "You win! (resignation) ... bob left." on the lobby screen so the player sees why.
     */
    case MSG_LOBBY:
        if (g->state == ST_WAITING)
            set_status(g, "Room #%d closed.", g->room_id);
        else if (!opp_left)
            set_status(g, "Returned to the lobby.");
        opp_left = 0;
        g->state = ST_LOBBY;
        g->room_id = 0;
        g->opp_name[0] = '\0';
        g->rematch_sent = 0;
        g->show_help = 0;
        g->chat_count = 0;
        g->last_row = -1;
        g->last_col = -1;
        break;

    default:
        break;
    }
    ui_render(g);
}