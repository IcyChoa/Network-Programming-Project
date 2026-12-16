/*
 * main client loop
 *
 * usage: ./bin/client <host> <port>
 * Uses raw/cbreak terminal mode so live typing inside the double-line frame never overwrites
 * borders, Backspace never erases '> ', Ctrl+D exits cleanly below the frame, and 1-second clock
 * ticks preserve the exact cursor position.
 */
#include <errno.h>
#include <netdb.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>

#include "client/client.h"
#include "client/handler.h"
#include "client/input.h"
#include "client/ui.h"

static struct termios orig_termios;
static int term_raw_enabled = 0;

static void disable_raw_mode(void)
{
    if (term_raw_enabled) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_termios);
        term_raw_enabled = 0;
    }
}

/*
 * Killed, terminal closed or crashed: atexit() does not run when a signal ends the process,
 * so put the terminal back here, then die of the same signal. tcsetattr is async-signal-safe.
 */
static void on_fatal_signal(int sig)
{
    if (term_raw_enabled)
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_termios);
    signal(sig, SIG_DFL);
    raise(sig);
}

/*
 * ISIG is off too: Ctrl+C then arrives as byte 0x03 and quits cleanly like Ctrl+D (with SIGINT
 * the process would die with echo still off), and Ctrl+Z cannot suspend us in raw mode.
 */
static void enable_raw_mode(void)
{
    struct termios raw;

    if (!isatty(STDIN_FILENO))
        return;
    if (tcgetattr(STDIN_FILENO, &orig_termios) < 0)
        return;
    atexit(disable_raw_mode);

    raw = orig_termios;
    raw.c_lflag &= (tcflag_t)~(ICANON | ECHO | ISIG);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) == 0) {
        term_raw_enabled = 1;
        signal(SIGTERM, on_fatal_signal);
        signal(SIGHUP, on_fatal_signal);
        signal(SIGSEGV, on_fatal_signal);
        signal(SIGABRT, on_fatal_signal);
    }
}

static int connect_to(const char *host, const char *port)
{
    struct addrinfo hints, *res, *p;
    int fd = -1, err;

    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    err = getaddrinfo(host, port, &hints, &res);
    if (err != 0) {
        fprintf(stderr, "getaddrinfo: %s\n", gai_strerror(err));
        return -1;
    }
    for (p = res; p != NULL; p = p->ai_next) {
        fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0)
            continue;
        if (connect(fd, p->ai_addr, p->ai_addrlen) == 0)
            break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0)
        fprintf(stderr, "cannot connect to %s:%s\n", host, port);
    return fd;
}

static void exit_below_frame(const game_t *g, const char *msg)
{
    int bottom_row = 20;
    if (g->state == ST_LOBBY)
        bottom_row = 19;
    else if (g->state == ST_WAITING)
        bottom_row = 12;
    else if (g->state == ST_PLAYING || g->state == ST_FINISHED)
        bottom_row = g->show_help ? 29 : 23;

    disable_raw_mode();
    printf("\033[%d;1H\n%s\n", bottom_row, msg);
    fflush(stdout);
}

int main(int argc, char **argv)
{
    game_t g;
    linebuf_t net_in;
    char line[MAX_LINE + 1];
    int esc = 0;                /* 1 = after ESC, 2 = inside an escape sequence */

    if (argc != 3) {
        fprintf(stderr, "usage: %s <host> <port>\n", argv[0]);
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);

    memset(&g, 0, sizeof g);
    g.state = ST_NAMING;
    g.last_row = -1;
    g.last_col = -1;
    g.sock = connect_to(argv[1], argv[2]);
    if (g.sock < 0)
        return 1;
    lb_init(&net_in);
    enable_raw_mode();

    ui_render(&g);

    for (;;) {
        fd_set rset;
        struct timeval tv = { 1, 0 };
        int n, rc;

        FD_ZERO(&rset);
        FD_SET(STDIN_FILENO, &rset);
        FD_SET(g.sock, &rset);

        n = select(g.sock + 1, &rset, NULL, NULL, &tv);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            perror("select");
            break;
        }
        if (n == 0) {
            ui_tick(&g);
            continue;
        }

        if (FD_ISSET(g.sock, &rset)) {
            if (lb_fill(&net_in, g.sock) <= 0) {
                exit_below_frame(&g, "Disconnected from server.");
                break;
            }
            while ((rc = lb_next_line(&net_in, line)) != LB_NONE)
                if (rc == LB_LINE)
                    handler_on_line(&g, line);
        }

        if (FD_ISSET(STDIN_FILENO, &rset)) {
            unsigned char ch;
            ssize_t r = read(STDIN_FILENO, &ch, 1);
            if (r <= 0 || ch == 0x04 || ch == 0x03) { /* EOF, Ctrl+D or Ctrl+C */
                exit_below_frame(&g, "Goodbye!");
                break;
            }
            /*
             * Arrow, Home, Delete... keys send an escape sequence: ESC '[' or 'O', parameters,
             * then a final byte in 0x40..0x7E (ESC [ A is Up). Drop the whole sequence, or
             * "[A" would land in the input line.
             */
            if (esc == 1) {
                esc = (ch == '[' || ch == 'O') ? 2 : 0;
                continue;
            }
            if (esc == 2) {
                if (ch >= 0x40 && ch <= 0x7e)
                    esc = 0;
                continue;
            }
            if (ch == 0x1b) {
                esc = 1;
                continue;
            }
            if (ch == '\r' || ch == '\n') {
                char submitted[MAX_LINE + 1];
                memcpy(submitted, g.input_buf, (size_t)g.input_len + 1);
                g.input_buf[0] = '\0';
                g.input_len = 0;
                input_on_line(&g, submitted);
            } else if (ch == 0x7f || ch == 0x08) { /* Backspace / Delete */
                if (g.input_len > 0) {
                    /* Remove one UTF-8 character safely */
                    while (g.input_len > 0 && (g.input_buf[g.input_len - 1] & 0xC0) == 0x80)
                        g.input_len--;
                    if (g.input_len > 0)
                        g.input_len--;
                    g.input_buf[g.input_len] = '\0';
                    ui_render(&g);
                }
            } else if (ch == 0x15) { /* Ctrl+U: clear current input line */
                g.input_buf[0] = '\0';
                g.input_len = 0;
                ui_render(&g);
            } else if (ch >= 0x20) { /* Printable ASCII / UTF-8 byte */
                if (g.input_len < MAX_LINE) {
                    g.input_buf[g.input_len++] = (char)ch;
                    g.input_buf[g.input_len] = '\0';
                    ui_render(&g);
                }
            }
        }
    }

    disable_raw_mode();
    close(g.sock);
    return 0;
}