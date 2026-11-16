#include "net.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

void lb_init(linebuf_t *lb)
{
    lb->len = 0;
    lb->discarding = 0;
}

ssize_t lb_fill(linebuf_t *lb, int fd)
{
    ssize_t n;

    if (lb->len == LB_CAP) {
        lb->len = 0;
        lb->discarding = 1;
    }
    do {
        n = read(fd, lb->data + lb->len, LB_CAP - lb->len);
    } while (n < 0 && errno == EINTR); // retry if interrupted by signal

    if (n > 0)
        lb->len += (size_t)n;
    return n;
}

int lb_next_line(linebuf_t *lb, char out[MAX_LINE + 1])
{
    for (;;) {
        char *nl = memchr(lb->data, '\n', lb->len);

        if (nl == NULL) {
            if (lb->len > MAX_LINE) {
                /* exceed the maximum line length, discard the rest until '\n'*/
                int already = lb->discarding;
                lb->len = 0;
                lb->discarding = 1;
                if (!already)
                    return LB_TOO_LONG;
            }
            return LB_NONE;
        }

        size_t linelen = (size_t)(nl - lb->data);
        int was_discarding = lb->discarding;
        int too_long = linelen > MAX_LINE;

        if (!was_discarding && !too_long) {
            memcpy(out, lb->data, linelen);
            out[linelen] = '\0';
            if (linelen > 0 && out[linelen - 1] == '\r')
                out[linelen - 1] = '\0';
        }

        lb->len -= linelen + 1;
        memmove(lb->data, nl + 1, lb->len);
        lb->discarding = 0;

        if (was_discarding)
            continue;
        return too_long ? LB_TOO_LONG : LB_LINE;
    }
}

int send_all(int fd, const void *buf, size_t len)
{
    const char *p = buf;

    while (len > 0) {
        ssize_t n = write(fd, p, len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

int vformat_line(char out[LINE_BUF], const char *fmt, va_list ap)
{
    int n = vsnprintf(out, MAX_LINE + 1, fmt, ap);

    if (n < 0)
        return -1;
    if (n > MAX_LINE)
        n = MAX_LINE;
    out[n] = '\n';
    out[n + 1] = '\0';
    return n + 1;
}

int send_line(int fd, const char *fmt, ...)
{
    char buf[LINE_BUF];
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = vformat_line(buf, fmt, ap);
    va_end(ap);
    if (n < 0)
        return -1;
    return send_all(fd, buf, (size_t)n);
}
