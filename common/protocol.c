#include "protocol.h"

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

static const char *const NAMES[MSG_TYPE_COUNT] = {
    [MSG_UNKNOWN]     = "UNKNOWN",
    [MSG_HELLO]       = "HELLO",
    [MSG_LIST]        = "LIST",
    [MSG_CREATE]      = "CREATE",
    [MSG_JOIN]        = "JOIN",
    [MSG_MOVE]        = "MOVE",
    [MSG_RESIGN]      = "RESIGN",
    [MSG_REMATCH]     = "REMATCH",
    [MSG_LEAVE]       = "LEAVE",
    [MSG_CHAT]        = "CHAT",
    [MSG_WELCOME]     = "WELCOME",
    [MSG_ERR]         = "ERR",
    [MSG_ROOMS]       = "ROOMS",
    [MSG_WAITING]     = "WAITING",
    [MSG_START]       = "START",
    [MSG_TURN]        = "TURN",
    [MSG_MOVED]       = "MOVED",
    [MSG_PASS]        = "PASS",
    [MSG_GAMEOVER]    = "GAMEOVER",
    [MSG_REMATCH_REQ] = "REMATCH_REQ",
    [MSG_OPP_LEFT]    = "OPP_LEFT",
    [MSG_LOBBY]       = "LOBBY",
};

const char *msg_name(msg_type_t type)
{
    if ((int)type < 0 || type >= MSG_TYPE_COUNT)
        return NAMES[MSG_UNKNOWN];
    return NAMES[type];
}

int msg_parse(const char *line, msg_t *m)
{
    size_t len = strlen(line);
    char *save = NULL;
    char *tok;

    m->type = MSG_UNKNOWN;
    m->argc = 0;
    if (len > MAX_LINE)
        return -1;
    memcpy(m->buf, line, len + 1);
    memcpy(m->raw, line, len + 1);

    tok = strtok_r(m->buf, " \t", &save);
    if (tok == NULL)
        return -1;                          /* empty line */

    for (int t = MSG_UNKNOWN + 1; t < MSG_TYPE_COUNT; t++) {
        if (strcmp(tok, NAMES[t]) == 0) {
            m->type = (msg_type_t)t;
            break;
        }
    }

    while ((tok = strtok_r(NULL, " \t", &save)) != NULL) {
        if (m->argc < MAX_ARGS)
            m->argv[m->argc] = tok;
        m->argc++;
    }
    return 0;
}

int name_is_valid(const char *name)
{
    size_t len = strlen(name);

    if (len == 0 || len > MAX_NAME)
        return 0;
    for (; *name != '\0'; name++) {
        if (!isalnum((unsigned char)*name) && *name != '_')
            return 0;
    }
    return 1;
}

int parse_long(const char *s, long lo, long hi, long *out)
{
    char *end;
    long v;

    if (s == NULL || *s == '\0')
        return -1;
    errno = 0;
    v = strtol(s, &end, 10);
    if (errno != 0 || *end != '\0' || v < lo || v > hi)
        return -1;
    *out = v;
    return 0;
}

const char *msg_tail_text(const char *raw, int skip_fields)
{
    const char *p = raw;

    for (int i = 0; i < skip_fields; i++) {
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '\0')
            return NULL;
        while (*p != '\0' && *p != ' ' && *p != '\t')
            p++;
    }
    while (*p == ' ' || *p == '\t')
        p++;
    return (*p == '\0') ? NULL : p;
}