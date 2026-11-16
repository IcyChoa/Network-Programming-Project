#ifndef CLIENT_H
#define CLIENT_H

/*
 * local states of a client
 */

#include "common/net.h"
#include "common/othello.h"
#include "common/protocol.h"

// local states of a client
typedef enum {
    ST_NAMING,          /* waiting for user to input a nickname / waiting for WELCOME */
    ST_LOBBY,           /* In lobby */
    ST_WAITING,         /* waiting for an opponent in a room */
    ST_PLAYING,         /* playing in a room */
    ST_FINISHED         /* gameover, can rematch / leave */
} cstate_t;

// a client seat in a room
typedef struct {
    int        sock;
    cstate_t   state;
    char       name[MAX_NAME + 1];
    int        room_id;
    int        my_color;
    char       opp_name[MAX_NAME + 2];
    board_t    board;
    int        turn;
    long       clock_ms[2];             /* remaining time for both players；-1 if no time limit */
    long long  clock_sync_ms;           /* sync clock time as server */
    long long  decide_deadline_ms;      /* after GAMEOVER: local time when the 60 s window ends */
    int        rematch_sent;
    char       status[MAX_LINE + 1];    /* message to display */
} game_t;

#endif
