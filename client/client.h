#ifndef CLIENT_H
#define CLIENT_H

/*
 * local states of a client
 */

#include "common/net.h"
#include "common/othello.h"
#include "common/protocol.h"

#define CHAT_HISTORY 16

typedef enum {
    ST_NAMING,          /* waiting for user to input a nickname / waiting for WELCOME */
    ST_LOBBY,           /* In lobby */
    ST_WAITING,         /* waiting for an opponent in a room */
    ST_PLAYING,         /* playing in a room */
    ST_FINISHED         /* gameover, can rematch / leave */
} cstate_t;

typedef struct {
    char sender[MAX_NAME + 1];
    char text[CHAT_MAX_LEN + 1];
    int  is_me;
} chat_entry_t;

typedef struct {
    int          sock;
    cstate_t     state;
    char         name[MAX_NAME + 1];
    int          room_id;
    int          my_color;
    char         opp_name[MAX_NAME + 2];
    board_t      board;
    int          turn;
    long         clock_ms[2];             /* remaining time for both players; -1 if no time limit */
    long long    clock_sync_ms;           /* sync clock time as server */
    long long    decide_deadline_ms;      /* after GAMEOVER: local time when the 60 s window ends */
    int          rematch_sent;
    int          show_help;               /* 1 when 'help' guide is expanded in game screen */
    int          last_row;                /* last move row (-1 if none) */
    int          last_col;                /* last move col (-1 if none) */
    char         status[MAX_LINE + 1];    /* message to display */
    char         input_buf[MAX_LINE + 1]; /* live user input buffer rendered inside frame */
    int          input_len;               /* current length of input_buf */
    chat_entry_t chat_msgs[CHAT_HISTORY];
    int          chat_count;
} game_t;

#endif