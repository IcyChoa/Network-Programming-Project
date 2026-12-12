#ifndef PROTOCOL_H
#define PROTOCOL_H

/*
- protocol definitions for server and client
 *
- a message is a line of text, ending with '\n', with fields separated by spaces, the first field being the message type.
 */

/* ---- 上限與常數 ---- */
#define MAX_LINE     512                 /* max bytes for a line, excluding '\n' */
#define MAX_NAME     16                  /* max bytes for a nickname */
#define MAX_ARGS     (MAX_ROOMS + 2)     /* max arguments in a message */
#define MAX_CLIENTS  64                  /* max concurrent connections */
#define MAX_ROOMS    16                  /* max number of rooms (waiting + in game) */
#define CHAT_MAX_LEN 200                 /* max bytes for a single chat message */

#define TOTAL_MS     (5L * 60 * 1000)    /* total time for each player in a game */
#define DECIDE_MS    (60L * 1000)        /* time limit for rematch / leave when game over */
#define AI_NAME      "@AI" 

/* ---- message types ---- */
typedef enum {
    MSG_UNKNOWN = 0,

    /* client → server */
    MSG_HELLO,          /* HELLO name */
    MSG_LIST,           /* LIST */
    MSG_CREATE,         /* CREATE | CREATE AI [level 1-3, default 2] */
    MSG_JOIN,           /* JOIN room_id */
    MSG_MOVE,           /* MOVE row col */
    MSG_RESIGN,         /* RESIGN */
    MSG_REMATCH,        /* REMATCH */
    MSG_LEAVE,          /* LEAVE */
    MSG_CHAT,           /* C->S: CHAT text... | S->C: CHAT sender text... */

    /* server → client */
    MSG_WELCOME,        /* WELCOME name */
    MSG_ERR,            /* ERR code [description] */
    MSG_ROOMS,          /* ROOMS n id:owner ... */
    MSG_WAITING,        /* WAITING room_id */
    MSG_START,          /* START room_id my_color opp_name total_ms */
    MSG_TURN,           /* TURN color black_ms white_ms（AI is -1） */
    MSG_MOVED,          /* MOVED color row col */
    MSG_PASS,           /* PASS color */
    MSG_GAMEOVER,       /* GAMEOVER winner reason black white */
    MSG_REMATCH_REQ,    /* REMATCH_REQ */
    MSG_OPP_LEFT,       /* OPP_LEFT */
    MSG_LOBBY,          /* LOBBY */

    MSG_TYPE_COUNT
} msg_type_t;

/* ---- error codes: ERR <code> [description] ---- */
#define E_BAD_FORMAT      "BAD_FORMAT"
#define E_NOT_LOGGED_IN   "NOT_LOGGED_IN"
#define E_NAME_TAKEN      "NAME_TAKEN"
#define E_NAME_INVALID    "NAME_INVALID"
#define E_NO_SUCH_ROOM    "NO_SUCH_ROOM"
#define E_ALREADY_IN_ROOM "ALREADY_IN_ROOM"
#define E_NOT_IN_GAME     "NOT_IN_GAME"
#define E_NOT_YOUR_TURN   "NOT_YOUR_TURN"
#define E_ILLEGAL_MOVE    "ILLEGAL_MOVE"
#define E_INVALID_STATE   "INVALID_STATE"
#define E_SERVER_FULL     "SERVER_FULL"

/* ---- reason of GAMEOVER ---- */
#define R_NORMAL     "NORMAL"
#define R_RESIGN     "RESIGN"
#define R_TIMEOUT    "TIMEOUT"
#define R_DISCONNECT "DISCONNECT"

/* structure of a parsed message. */
typedef struct {
    msg_type_t type;
    int        argc;              /* argument count */
    char      *argv[MAX_ARGS];    /* argument values: pointers to buf */
    char       buf[MAX_LINE + 1];
    char       raw[MAX_LINE + 1]; /* original unsplit line */
} msg_t;

/* parse a line (without '\n'). Return 0 on success (MSG_UNKNOWN for unknown types); return -1 on empty or too long lines. */
int         msg_parse(const char *line, msg_t *m);

/* message type → keyword, e.g., MSG_MOVE → "MOVE" */
const char *msg_name(msg_type_t type);

/* check if a name is valid: 1–MAX_NAME characters of [A-Za-z0-9_] */
int         name_is_valid(const char *name);

/* transform a string to an integer in [lo, hi]. Return 0 on success, -1 on format error or out of range. */
int         parse_long(const char *s, long lo, long hi, long *out);

/* extract trailing text after skipping `skip_fields` space-separated tokens from `raw`.
   Returns pointer inside `raw` (or NULL if empty). */
const char *msg_tail_text(const char *raw, int skip_fields);

#endif