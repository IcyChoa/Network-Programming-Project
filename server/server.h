#ifndef SERVER_H
#define SERVER_H

/*
 * Each client and room has one owner at a time. The lobby starts
 * room threads, which return their clients through g_report_pipe.
 */

#include "common/net.h"
#include "common/othello.h"
#include "common/protocol.h"

// client states on server side
typedef enum {
    CS_UNAUTH,          /* connected, awaiting HELLO */
    CS_LOBBY,           /* in the lobby */
    CS_WAITING,         /* room owner waiting for an opponent */
    CS_IN_ROOM          /* managed by the room thread during and after play */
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
    RS_WAITING,         /* waiting for a second player in the lobby */
    RS_PLAYING,         /* game in progress */
    RS_FINISHED,        /* waiting for rematch or leave */
    RS_CLOSED           /* room closed, ready to return to the lobby */
} room_state_t;

typedef struct room {
    int           id;
    room_state_t  state;
    client_t     *member[2];      /* owner first, then guest (NULL for AI) */
    client_t     *player[2];      /* indexed by color, NULL for AI */
    int           is_ai;
    int           ai_color;
    int           ai_level;       /* AI_LEVEL_MIN..AI_LEVEL_MAX, see server/ai.h */
    board_t       board;
    int           turn;           /* color to move */
    long          clock_ms[2];    /* time left per player in ms */
    long long     turn_start_ms;  /* starting time of the current turn */
    long long     decide_deadline_ms; /* rematch deadline in RS_FINISHED */
    int           games_played;   /* games started in this room */
    unsigned      seed;
} room_t;


/* The room thread returns a room_t pointer to the lobby via this pipe. */
extern int g_report_pipe[2];

/* Log one line to stderr. */
void server_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Send ERR <code> [detail]. Pass NULL to omit the detail. */
void reply_err(client_t *c, const char *code, const char *detail);

#endif
