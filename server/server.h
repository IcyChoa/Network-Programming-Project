#ifndef SERVER_H
#define SERVER_H

/*
 * Server side data structures and functions
 *
 * every client_t / room_t belongs to a single thread at any time
 * transfer ownership through g_report_pipe
 */

#include "common/net.h"
#include "common/othello.h"
#include "common/protocol.h"

// client states on server side
typedef enum {
    CS_UNAUTH,          /* 已連線，尚未 HELLO */
    CS_LOBBY,           /* 在大廳 */
    CS_WAITING,         /* 開了房間，等待對手 */
    CS_IN_ROOM          /* 已交給房間 thread（對局中或終局） */
} client_state_t;

// client on server side
typedef struct client {
    int            fd;            /* client socket fd, -1 if closed */
    int            slot;          /* position in slots[] */
    client_state_t state;
    char           name[MAX_NAME + 1];
    struct room   *room;          /* valid in CS_WAITING / CS_IN_ROOM */
    int            color;         /* playing as BLACK / WHITE */
    int            rematch;       /* whether REMATCH is sent in RS_FINISHED */
    int            alive;         /* 0 means client disconnected */
    linebuf_t      in;            /* line buffer the client owns */
} client_t;

typedef enum {
    RS_WAITING,         /* 大廳中，等第二個人 */
    RS_PLAYING,         /* 對局中 */
    RS_FINISHED,        /* 終局，等兩人決定 rematch / leave */
    RS_CLOSED           /* 已解散，房間 thread 即將交回大廳 */
} room_state_t;

typedef struct room {
    int           id;
    room_state_t  state;
    client_t     *member[2];      /* [0] room owner、[1] attendee；[1] is NULL if playing with AI */
    client_t     *player[2];      /* use color：[BLACK]、[WHITE]；NULL if AI */
    int           is_ai;
    int           ai_color;
    int           ai_level;       /* AI_LEVEL_MIN..AI_LEVEL_MAX, see server/ai.h */
    board_t       board;
    int           turn;           /* color of the current turn */
    long          clock_ms[2];    /* left time for each player, in ms */
    long long     turn_start_ms;  /* starting time of the current turn */
    long long     decide_deadline_ms; /* In RS_FINISHED: deadline for deciding rematch / leave */
    int           games_played;   /* number of games player in the room */
    unsigned      seed;
} room_t;


/* when closing, write room_t* to g_report_pipe[1], collected by lobby thread */
extern int g_report_pipe[2];

/* write a line to stderr, server side */
void server_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* reply ERR <code> [detail]；detail can be NULL */
void reply_err(client_t *c, const char *code, const char *detail);

#endif
