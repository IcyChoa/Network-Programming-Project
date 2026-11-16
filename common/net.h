#ifndef NET_H
#define NET_H

/*
 * Socket read and write
 *
 * To handle TCP stream, which may split a message to multiple packets or multiple messages in one packet.
 * Each connection has its own linebuf_t, stored inside client_t. commands are split by '\n'.
 */

#include <stddef.h>
#include <stdarg.h>
#include <sys/types.h>

#include "protocol.h"

#define LB_CAP   (2 * MAX_LINE)   /* size of the line buffer payload: 2 commands */
#define LINE_BUF (MAX_LINE + 2)   /* size of line buffer */

typedef struct {
    char   data[LB_CAP];          // actual bytes in the buffer
    size_t len;                   // number of bytes in buffer
    int    discarding;            /* true if currently discarding a line that is too long */
} linebuf_t;

enum {
    LB_TOO_LONG = -1,             /* this line exceeds MAX_LINE, has been discarded */
    LB_NONE     = 0,              /* no complete line in the buffer */
    LB_LINE     = 1               /* a complete line is available, '\n' and trailing '\r' have been removed */
};

void    lb_init(linebuf_t *lb);

/* read once from socket fd into the buffer. Return the result of read(): > 0 bytes read, 0 peer closed, < 0 error. */
ssize_t lb_fill(linebuf_t *lb, int fd);

/* get next line and return it in out. Remove trailing '\n' and '\r'. */
int     lb_next_line(linebuf_t *lb, char out[MAX_LINE + 1]);

/* send all len bytes. 0 if success, -1 if failure. */
int     send_all(int fd, const void *buf, size_t len);

/* form a line with trailing '\n' and send it. Bytes after MAX_LINE will be truncated. */
int     send_line(int fd, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/* form a line with trailing '\n' and put it in out. Return the length (excluding '\0'). Return -1 on failure.*/
int     vformat_line(char out[LINE_BUF], const char *fmt, va_list ap);

#endif
