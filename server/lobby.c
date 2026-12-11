/*
 * lobby thread
 *
 * 1. accept new client, HELLO / LIST / CREATE / JOIN / LEAVE
 * 2. hand over room to room thread when two players/ AI are ready
 * 3. lobby and room threads communicate via g_report_pipe, lobby read from g_report_pipe[0], room write to g_report_pipe[1].
 *
 * static data here only being handled by lobby thread
 */
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include "server/ai.h"
#include "server/lobby.h"
#include "server/room.h"
#include "server/server.h"

int g_report_pipe[2] = { -1, -1 };

static client_t *slots[MAX_CLIENTS];             /* all connected clients */
static int       owned[MAX_CLIENTS];             /* 1：clinets belong to lobby thread */
static char      names[MAX_CLIENTS][MAX_NAME + 1]; /* table of nicknames；"" means not logged in or empty slot */
static room_t   *waiting[MAX_ROOMS];             /* rooms waiting for players */
static int       running_rooms;                  /* number of rooms given to room threads */
static int       next_room_id = 1;

static void process_lines(client_t *c);

/* ------------------------------------------------------------------ */
/* client                                                         */
/* ------------------------------------------------------------------ */

static void accept_client(int listenfd)
{
    int fd, slot = -1, on = 1;
    client_t *c;

    fd = accept(listenfd, NULL, NULL);
    if (fd < 0) {
        if (errno != EINTR && errno != ECONNABORTED)
            perror("accept");
        return;
    }

    if (setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on) < 0)
        perror("setsockopt TCP_NODELAY");

    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (slots[i] == NULL) {
            slot = i;
            break;
        }
    }
    // server is full
    if (slot < 0 || fd >= FD_SETSIZE || (c = calloc(1, sizeof *c)) == NULL) {
        send_line(fd, "ERR %s", E_SERVER_FULL);
        close(fd);
        return;
    }

    c->fd = fd;
    c->slot = slot;
    c->state = CS_UNAUTH;
    c->alive = 1;
    lb_init(&c->in);
    slots[slot] = c;
    owned[slot] = 1;
    names[slot][0] = '\0';
    server_log("client #%d connected (fd %d)", slot, fd);
}

/* close and free a client */
static void free_client(client_t *c)
{
    server_log("client #%d (%s) freed", c->slot, c->name[0] ? c->name : "-");
    if (c->fd >= 0)
        close(c->fd);
    names[c->slot][0] = '\0';
    slots[c->slot] = NULL;
    owned[c->slot] = 0;
    free(c);
}

/* ------------------------------------------------------------------ */
/* waiting rooms                                                       */
/* ------------------------------------------------------------------ */

static int count_waiting(void)
{
    int n = 0;
    for (int i = 0; i < MAX_ROOMS; i++)
        if (waiting[i])
            n++;
    return n;
}

static room_t *find_waiting(int id)
{
    for (int i = 0; i < MAX_ROOMS; i++)
        if (waiting[i] && waiting[i]->id == id)
            return waiting[i];
    return NULL;
}

static void remove_waiting(room_t *r)
{
    for (int i = 0; i < MAX_ROOMS; i++)
        if (waiting[i] == r)
            waiting[i] = NULL;
}

static int add_waiting(room_t *r)
{
    for (int i = 0; i < MAX_ROOMS; i++) {
        if (waiting[i] == NULL) {
            waiting[i] = r;
            return 0;
        }
    }
    return -1;
}

static room_t *new_room(client_t *owner)
{
    room_t *r;

    if (count_waiting() + running_rooms >= MAX_ROOMS)
        return NULL;
    r = calloc(1, sizeof *r);
    if (r == NULL)
        return NULL;
    r->id = next_room_id++;
    r->state = RS_WAITING;
    r->member[0] = owner;
    r->seed = (unsigned)rand();
    owner->room = r;
    return r;
}

static void destroy_waiting_room(room_t *r)
{
    remove_waiting(r);
    if (r->member[0])
        r->member[0]->room = NULL;
    server_log("room %d dissolved while waiting", r->id);
    free(r);
}

/*
 * hand over the room to room thread. 
 */
static int hand_over_room(room_t *r)
{
    remove_waiting(r);
    for (int i = 0; i < 2; i++) {
        client_t *c = r->member[i];
        if (c) {
            owned[c->slot] = 0;
            c->state = CS_IN_ROOM;
            c->room = r;
        }
    }
    running_rooms++;

    if (room_start_thread(r) != 0) {
        /* 開 thread 失敗：把人放回大廳 */
        running_rooms--;
        for (int i = 0; i < 2; i++) {
            client_t *c = r->member[i];
            if (c) {
                owned[c->slot] = 1;
                c->state = CS_LOBBY;
                c->room = NULL;
                reply_err(c, E_SERVER_FULL, "cannot start room");
            }
        }
        free(r);
        return -1;
    }
    server_log("room %d handed to room thread", r->id);
    return 0;
}

/* ------------------------------------------------------------------ */
/* message handler                                            */
/* ------------------------------------------------------------------ */

static void on_hello(client_t *c, const msg_t *m)
{
    if (c->state != CS_UNAUTH) {
        reply_err(c, E_INVALID_STATE, NULL);
        return;
    }
    if (m->argc != 1) {
        reply_err(c, E_BAD_FORMAT, "usage: HELLO name");
        return;
    }
    if (!name_is_valid(m->argv[0])) {
        reply_err(c, E_NAME_INVALID, "1-16 chars of [A-Za-z0-9_]");
        return;
    }
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (strcmp(names[i], m->argv[0]) == 0) {
            reply_err(c, E_NAME_TAKEN, NULL);
            return;
        }
    }
    strcpy(names[c->slot], m->argv[0]);
    strcpy(c->name, m->argv[0]);
    c->state = CS_LOBBY;
    send_line(c->fd, "WELCOME %s", c->name);
    server_log("client #%d logged in as %s", c->slot, c->name);
}

static void on_list(client_t *c, const msg_t *m)
{
    char items[MAX_LINE + 1] = "";
    size_t used = 0;
    int count = 0;

    if (m->argc != 0) {
        reply_err(c, E_BAD_FORMAT, "usage: LIST");
        return;
    }
    for (int i = 0; i < MAX_ROOMS; i++) {
        char item[MAX_NAME + 16];
        int n;

        if (waiting[i] == NULL)
            continue;
        n = snprintf(item, sizeof item, " %d:%s", waiting[i]->id, waiting[i]->member[0]->name);
        if (used + (size_t)n > MAX_LINE - 16)
            break;                          /* 一行放不下就只列前面幾間 */
        memcpy(items + used, item, (size_t)n + 1);
        used += (size_t)n;
        count++;
    }
    send_line(c->fd, "ROOMS %d%s", count, items);
}

static void on_create(client_t *c, const msg_t *m)
{
    int ai;
    long level = AI_LEVEL_DEFAULT;
    room_t *r;

    if (c->state == CS_WAITING) {
        reply_err(c, E_ALREADY_IN_ROOM, NULL);
        return;
    }
    if (m->argc == 0)
        ai = 0;
    else if (m->argc <= 2 && strcmp(m->argv[0], "AI") == 0 &&
             (m->argc == 1 || parse_long(m->argv[1], AI_LEVEL_MIN, AI_LEVEL_MAX, &level) == 0))
        ai = 1;
    else {
        reply_err(c, E_BAD_FORMAT, "usage: CREATE [AI [1-3]]");
        return;
    }

    r = new_room(c);
    if (r == NULL) {
        reply_err(c, E_SERVER_FULL, "too many rooms");
        return;
    }

    if (ai) {
        r->is_ai = 1;
        r->ai_level = (int)level;
        server_log("%s created room %d against AI level %d", c->name, r->id, r->ai_level);
        hand_over_room(r);                  /* 跟 AI 下：立刻開始 */
        return;
    }
    add_waiting(r);                         /* new_room 已確認有空位 */
    c->state = CS_WAITING;
    send_line(c->fd, "WAITING %d", r->id);
    server_log("%s created room %d", c->name, r->id);
}

static void on_join(client_t *c, const msg_t *m)
{
    long id;
    room_t *r;

    if (c->state == CS_WAITING) {
        reply_err(c, E_ALREADY_IN_ROOM, NULL);
        return;
    }
    if (m->argc != 1 || parse_long(m->argv[0], 1, 1000000000L, &id) != 0) {
        reply_err(c, E_BAD_FORMAT, "usage: JOIN room_id");
        return;
    }
    r = find_waiting((int)id);
    if (r == NULL) {
        reply_err(c, E_NO_SUCH_ROOM, NULL);
        return;
    }
    r->member[1] = c;
    server_log("%s joined room %d", c->name, r->id);
    hand_over_room(r);
}

static void on_leave(client_t *c, const msg_t *m)
{
    (void)m;
    if (c->state != CS_WAITING) {
        reply_err(c, E_INVALID_STATE, NULL);
        return;
    }
    destroy_waiting_room(c->room);
    c->state = CS_LOBBY;
    send_line(c->fd, "LOBBY");
}

static void dispatch(client_t *c, const msg_t *m)
{
    if (m->type == MSG_UNKNOWN) {
        reply_err(c, E_BAD_FORMAT, "unknown message");
        return;
    }
    if (c->state == CS_UNAUTH && m->type != MSG_HELLO) {
        reply_err(c, E_NOT_LOGGED_IN, NULL);
        return;
    }

    switch (m->type) {
    case MSG_HELLO:   on_hello(c, m);  break;
    case MSG_LIST:    on_list(c, m);   break;
    case MSG_CREATE:  on_create(c, m); break;
    case MSG_JOIN:    on_join(c, m);   break;
    case MSG_LEAVE:   on_leave(c, m);  break;
    case MSG_MOVE:
    case MSG_RESIGN:
    case MSG_REMATCH: reply_err(c, E_NOT_IN_GAME, NULL); break;
    default:          reply_err(c, E_BAD_FORMAT, "not a client message"); break;
    }
}

/* process all complete lines in the buffer. once a client is handed over to the room thread, stop and leave the remaining lines for the room thread. */
static void process_lines(client_t *c)
{
    char line[MAX_LINE + 1];
    msg_t m;
    int slot = c->slot;
    int rc;

    while (owned[slot] && (rc = lb_next_line(&c->in, line)) != LB_NONE) {
        if (rc == LB_TOO_LONG) {
            reply_err(c, E_BAD_FORMAT, "line too long");
            continue;
        }
        if (msg_parse(line, &m) != 0)
            continue;                       /* 空行忽略 */
        dispatch(c, &m);
    }
}

static void lobby_disconnect(client_t *c)
{
    if (c->state == CS_WAITING)
        destroy_waiting_room(c->room);
    free_client(c);
}

static void handle_readable(client_t *c)
{
    if (lb_fill(&c->in, c->fd) <= 0) {
        lobby_disconnect(c);
        return;
    }
    process_lines(c);
}

/* room thread return to lobby：cleanup room, collect online clients */
static void handle_report(void)
{
    room_t *r;
    client_t *back[2];
    int nback = 0;
    ssize_t n;

    n = read(g_report_pipe[0], &r, sizeof r);
    if (n != (ssize_t)sizeof r) {
        if (n < 0 && errno == EINTR)
            return;
        perror("read report pipe");
        return;
    }

    running_rooms--;
    for (int i = 0; i < 2; i++) {
        client_t *c = r->member[i];
        if (c == NULL)
            continue;
        if (c->alive) {
            c->state = CS_LOBBY;
            c->room = NULL;
            c->rematch = 0;
            owned[c->slot] = 1;
            back[nback++] = c;
        } else {
            free_client(c);
        }
    }
    server_log("room %d returned to lobby", r->id);
    free(r);

    /* 房間 thread 沒處理完的行（例如 LEAVE 之後緊接著送的 LIST） */
    for (int i = 0; i < nback; i++)
        process_lines(back[i]);
}

/* ------------------------------------------------------------------ */
/* main lobby loop                                                      */
/* ------------------------------------------------------------------ */

void lobby_run(int listenfd)
{
    if (pipe(g_report_pipe) < 0) {
        perror("pipe");
        return;
    }

    for (;;) {
        fd_set rset;
        int maxfd = listenfd > g_report_pipe[0] ? listenfd : g_report_pipe[0];

        FD_ZERO(&rset);
        FD_SET(listenfd, &rset);
        FD_SET(g_report_pipe[0], &rset);
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (slots[i] && owned[i]) {
                FD_SET(slots[i]->fd, &rset);
                if (slots[i]->fd > maxfd)
                    maxfd = slots[i]->fd;
            }
        }

        if (select(maxfd + 1, &rset, NULL, NULL, NULL) < 0) {
            if (errno == EINTR)
                continue;
            perror("select");
            return;
        }

        if (FD_ISSET(listenfd, &rset))
            accept_client(listenfd);

        for (int i = 0; i < MAX_CLIENTS; i++) {
            /* recheck own, in case changed by earlier JOIN */
            if (slots[i] && owned[i] && FD_ISSET(slots[i]->fd, &rset))
                handle_readable(slots[i]);
        }

        if (FD_ISSET(g_report_pipe[0], &rset))
            handle_report();
    }
}
