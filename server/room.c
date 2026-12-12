/*
 * room thread
 *
 * a thread per room.
 * room thread includes room_t and client_t in the room.
 *
 */
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>

#include "common/timeutil.h"
#include "server/ai.h"
#include "server/room.h"

#define AI_DELAY_MS 500   /* an AI move takes at least this long, thinking included, for experience */

static void handle_room_msg(room_t *r, client_t *c, const msg_t *m);

/* boardcast to all clients in the room */
static void broadcast(room_t *r, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void broadcast(room_t *r, const char *fmt, ...)
{
    char buf[LINE_BUF];
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = vformat_line(buf, fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    for (int i = 0; i < 2; i++) {
        client_t *c = r->member[i];
        if (c && c->alive)
            send_all(c->fd, buf, (size_t)n);  /* 失敗代表對方斷線，下一次 read 會發現 */
    }
}

/* return the clock for a specific color in the room, -1 if AI */
static long clock_for(const room_t *r, int color)
{
    if (r->is_ai && color == r->ai_color)
        return -1;
    return r->clock_ms[color];
}

static void broadcast_turn(room_t *r)
{
    broadcast(r, "TURN %c %ld %ld", color_to_char(r->turn),
              clock_for(r, BLACK), clock_for(r, WHITE));
}

/* ------------------------------------------------------------------ */
/* game process                                                         */
/* ------------------------------------------------------------------ */

/* assign colors to the players in the room */
/* first random, then alternate */
static void assign_colors(room_t *r)
{
    int c0, c1;

    if (r->games_played == 0)
        c0 = rand_r(&r->seed) % 2 ? BLACK : WHITE;
    else
        c0 = color_opponent(r->member[0]->color);
    c1 = color_opponent(c0);

    r->member[0]->color = c0;
    r->player[c0] = r->member[0];
    if (r->is_ai) {
        r->ai_color = c1;
        r->player[c1] = NULL;
    } else {
        r->member[1]->color = c1;
        r->player[c1] = r->member[1];
    }
}

static void start_game(room_t *r)
{
    assign_colors(r);
    board_init(&r->board);
    r->state = RS_PLAYING;
    r->turn = BLACK;
    r->clock_ms[BLACK] = TOTAL_MS;
    r->clock_ms[WHITE] = TOTAL_MS;
    r->turn_start_ms = now_ms();
    r->games_played++;

    for (int i = 0; i < 2; i++) {
        client_t *c = r->member[i];
        const char *opp;

        if (c == NULL || !c->alive)
            continue;
        c->rematch = 0;
        opp = r->is_ai ? AI_NAME : r->member[1 - i]->name;
        send_line(c->fd, "START %d %c %s %ld", r->id, color_to_char(c->color), opp, TOTAL_MS);
    }
    broadcast_turn(r);
    server_log("room %d: game %d started", r->id, r->games_played);
}

/* end the game and go to RS_FINISHED state */
/* input winner is BLACK / WHITE, draw -1 */
static void end_game(room_t *r, int winner, const char *reason)
{
    int black, white;

    board_count(&r->board, &black, &white);
    r->state = RS_FINISHED;
    r->decide_deadline_ms = now_ms() + DECIDE_MS;
    for (int i = 0; i < 2; i++)
        if (r->member[i])
            r->member[i]->rematch = 0;

    broadcast(r, "GAMEOVER %c %s %d %d",
              winner < 0 ? 'D' : color_to_char(winner), reason, black, white);
    server_log("room %d: game over (%s), %d:%d", r->id, reason, black, white);
}

/*
 * room dismiss, client online is returned to lobby.
 * cause is LEAVE or disconnect, others will receive OPP_LEFT first; when cause is NULL (e.g., end of game after 60 seconds without a decision), everyone only receives LOBBY.
 */
static void room_dissolve(room_t *r, client_t *cause)
{
    for (int i = 0; i < 2; i++) {
        client_t *c = r->member[i];
        if (c == NULL || !c->alive)
            continue;
        if (cause && c != cause)
            send_line(c->fd, "OPP_LEFT");
        send_line(c->fd, "LOBBY");
    }
    r->state = RS_CLOSED;
}

/*
    apply the move to the board, update clocks. 
    0 if success, -1 if illegal move.
 */
static int apply_move(room_t *r, int color, int row, int col)
{
    int human = !(r->is_ai && color == r->ai_color);
    long long elapsed = now_ms() - r->turn_start_ms;
    int next_color;

    if (human && r->clock_ms[color] - elapsed <= 0) {
        r->clock_ms[color] = 0;
        end_game(r, color_opponent(color), R_TIMEOUT);
        return 0;
    }
    if (board_apply(&r->board, color, row, col) == 0)
        return -1;
    if (human)
        r->clock_ms[color] -= (long)elapsed;

    broadcast(r, "MOVED %c %d %d", color_to_char(color), row, col);

    switch (board_next(&r->board, color, &next_color)) {
    case NEXT_OPPONENT:
        r->turn = next_color;
        r->turn_start_ms = now_ms();
        broadcast_turn(r);
        break;
    case NEXT_PASS:
        broadcast(r, "PASS %c", color_to_char(color_opponent(color)));
        r->turn = next_color;
        r->turn_start_ms = now_ms();
        broadcast_turn(r);
        break;
    case NEXT_GAMEOVER: {
        int black, white;
        board_count(&r->board, &black, &white);
        end_game(r, black > white ? BLACK : white > black ? WHITE : -1, R_NORMAL);
        break;
    }
    }
    return 0;
}

static void on_move(room_t *r, client_t *c, const msg_t *m)
{
    if(r->state != RS_PLAYING) {
        reply_err(c, E_NOT_IN_GAME, NULL);
        return;
    }
    if(r->turn != c->color) {
        reply_err(c, E_NOT_YOUR_TURN, NULL);
        return;
    }
    if(m->argc != 2) {
        reply_err(c, E_BAD_FORMAT, "expected 2 arguments");
        return;
    }
    long row, col;
    if (m->argc != 2 ||
        parse_long(m->argv[0], 0, 7, &row) != 0 ||
        parse_long(m->argv[1], 0, 7, &col) != 0){
        reply_err(c, E_BAD_FORMAT, "usage: MOVE row col (0-7)");
        return;
    }
    if(apply_move(r, c->color, (int)row, (int)col) != 0) {
        reply_err(c, E_ILLEGAL_MOVE, NULL);
        return;
    }
}

static void on_rematch(room_t *r, client_t *c, const msg_t *m)
{
    (void)m;
    if(r->state != RS_FINISHED) {
        reply_err(c, E_INVALID_STATE, NULL);
        return;
    }

    if(c->rematch){
        return;
    }
    c->rematch = 1;

    if(r->is_ai || (r->member[0]->rematch && r->member[1]->rematch)) {
        start_game(r);
    } else {
        client_t *opp = r->member[0] == c ? r->member[1] : r->member[0];
        if(opp && opp->alive) {
            send_line(opp->fd, "REMATCH_REQ");
        }
    }
}

static void on_resign(room_t *r, client_t *c, const msg_t *m)
{
    (void)m;
    if (r->state != RS_PLAYING) {
        reply_err(c, E_NOT_IN_GAME, NULL);
        return;
    }
    end_game(r, color_opponent(c->color), R_RESIGN);
}

/* resign and leave if in game, leave if in RS_FINISHED */
static void on_leave(room_t *r, client_t *c, const msg_t *m)
{
    (void)m;
    if (r->state == RS_PLAYING)
        end_game(r, color_opponent(c->color), R_RESIGN);
    room_dissolve(r, c);
}

static void on_chat(room_t *r, client_t *c, const msg_t *m)
{
    const char *text;
    char clean[CHAT_MAX_LEN + 1];
    size_t j = 0;

    if (r->state != RS_PLAYING && r->state != RS_FINISHED) {
        reply_err(c, E_NOT_IN_GAME, NULL);
        return;
    }
    if (r->is_ai) {
        reply_err(c, E_INVALID_STATE, "cannot chat with AI");
        return;
    }
    text = msg_tail_text(m->raw, 1);
    if (text == NULL) {
        reply_err(c, E_BAD_FORMAT, "usage: CHAT <message>");
        return;
    }

    /* 過濾控制字元（避免 ANSI escape code 破壞對方畫面）並限制長度 */
    for (size_t i = 0; text[i] != '\0' && j < CHAT_MAX_LEN; i++) {
        unsigned char ch = (unsigned char)text[i];
        clean[j++] = (ch < 32 || ch == 127) ? ' ' : (char)ch;
    }
    clean[j] = '\0';

    /* 廣播給房間內雙方（讓發話者也收到確認，保持訊息順序一致） */
    broadcast(r, "CHAT %s %s", c->name, clean);
}

static void on_disconnect(room_t *r, client_t *c)
{
    server_log("room %d: %s disconnected", r->id, c->name);
    close(c->fd);
    c->fd = -1;
    c->alive = 0;
    if (r->state == RS_PLAYING)
        end_game(r, color_opponent(c->color), R_DISCONNECT);
    room_dissolve(r, c);
}

/* timeout in RS_FINISHED */
static void on_timeout(room_t *r)
{
    if (r->state == RS_PLAYING) {
        r->clock_ms[r->turn] = 0;
        end_game(r, color_opponent(r->turn), R_TIMEOUT);
    } else if (r->state == RS_FINISHED) {
        room_dissolve(r, NULL);
    }
}

static void ai_turn(room_t *r)
{
    long long start = now_ms(), rest;
    move_t mv;

    mv = ai_choose_move(&r->board, r->ai_color, r->ai_level, &r->seed);
    rest = AI_DELAY_MS - (now_ms() - start);
    if (rest > 0) {
        struct timespec delay = { (time_t)(rest / 1000), (long)(rest % 1000) * 1000000L };
        nanosleep(&delay, NULL);
    }
    if (mv.row < 0 || apply_move(r, r->ai_color, mv.row, mv.col) != 0) {
        server_log("room %d: AI could not move, dissolving room", r->id);
        room_dissolve(r, NULL);
    }
}

/* ------------------------------------------------------------------ */
/* message handling                                                   */
/* ------------------------------------------------------------------ */

static void handle_room_msg(room_t *r, client_t *c, const msg_t *m)
{
    switch (m->type) {
    case MSG_MOVE:    on_move(r, c, m);    break;
    case MSG_RESIGN:  on_resign(r, c, m);  break;
    case MSG_REMATCH: on_rematch(r, c, m); break;
    case MSG_LEAVE:   on_leave(r, c, m);   break;
    case MSG_CHAT:    on_chat(r, c, m);    break;
    case MSG_HELLO:
    case MSG_LIST:
    case MSG_CREATE:
    case MSG_JOIN:    reply_err(c, E_ALREADY_IN_ROOM, NULL); break;
    default:          reply_err(c, E_BAD_FORMAT, NULL);      break;
    }
}

// process all complete lines in the client's input buffer, in room thread
static void process_lines(room_t *r, client_t *c)
{
    char line[MAX_LINE + 1];
    msg_t m;
    int rc;

    /* 房間解散後就停下，剩下的行留給大廳 thread 處理 */
    while (r->state != RS_CLOSED && c->alive && (rc = lb_next_line(&c->in, line)) != LB_NONE) {
        if (rc == LB_TOO_LONG) {
            reply_err(c, E_BAD_FORMAT, "line too long");
            continue;
        }
        if (msg_parse(line, &m) != 0)
            continue;
        handle_room_msg(r, c, &m);
    }
}

/* ------------------------------------------------------------------ */
/* main room thread                                                      */
/* ------------------------------------------------------------------ */

/* how much time is left in the current turn. -1 if time unlimited */
static long long time_left_ms(const room_t *r)
{
    long long left;

    if (r->state == RS_PLAYING) {
        if (r->is_ai && r->turn == r->ai_color)
            return -1;
        left = r->clock_ms[r->turn] - (now_ms() - r->turn_start_ms);
    } else if (r->state == RS_FINISHED) {
        left = r->decide_deadline_ms - now_ms();
    } else {
        return -1;
    }
    return left < 0 ? 0 : left;
}

static void report_to_lobby(room_t *r)
{
    ssize_t n;

    do {
        n = write(g_report_pipe[1], &r, sizeof r); 
    } while (n < 0 && errno == EINTR);
    if (n != (ssize_t)sizeof r)
        perror("write report pipe");
}

static void *room_thread(void *arg)
{
    room_t *r = arg;

    start_game(r);
    for (int i = 0; i < 2; i++)
        if (r->member[i] && r->member[i]->alive)
            process_lines(r, r->member[i]);

    while (r->state != RS_CLOSED) {
        fd_set rset;
        struct timeval tv, *tvp = NULL;
        long long left;
        int maxfd = -1, n;

        if (r->state == RS_PLAYING && r->is_ai && r->turn == r->ai_color) {
            ai_turn(r);
            continue;
        }

        /* check time first in case the opponent keeps sending messages and select might never return 0 */
        left = time_left_ms(r);
        if (left == 0) {
            on_timeout(r);
            continue;
        }
        if (left > 0) {
            tv.tv_sec = left / 1000;
            tv.tv_usec = (left % 1000) * 1000;
            tvp = &tv;
        }

        FD_ZERO(&rset);
        for (int i = 0; i < 2; i++) {
            client_t *c = r->member[i];
            if (c && c->alive) {
                FD_SET(c->fd, &rset);
                if (c->fd > maxfd)
                    maxfd = c->fd;
            }
        }

        n = select(maxfd + 1, &rset, NULL, NULL, tvp);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            perror("select (room)");
            room_dissolve(r, NULL);
            break;
        }
        if (n == 0) {
            on_timeout(r);
            continue;
        }

        for (int i = 0; i < 2 && r->state != RS_CLOSED; i++) {
            client_t *c = r->member[i];
            if (c == NULL || !c->alive || !FD_ISSET(c->fd, &rset))
                continue;
            if (lb_fill(&c->in, c->fd) <= 0) {
                on_disconnect(r, c);
                continue;
            }
            process_lines(r, c);
        }
    }

    report_to_lobby(r);
    return NULL;
}

// start a new thread for the room, return 0 if success, -1 if failed
int room_start_thread(room_t *r)
{
    pthread_attr_t attr;
    pthread_t tid;
    int err;

    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    err = pthread_create(&tid, &attr, room_thread, r);
    pthread_attr_destroy(&attr);
    if (err != 0) {
        fprintf(stderr, "pthread_create: %s\n", strerror(err));
        return -1;
    }
    return 0;
}
