/*
 * main client loop
 *
 * usage: ./bin/client <host> <port>
 * single thread，use select to wait for input from both keyboard and socket. Ctrl+D to end。
 */
#include <netdb.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include <errno.h>

#include "client/client.h"
#include "client/handler.h"
#include "client/input.h"
#include "client/ui.h"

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

int main(int argc, char **argv)
{
    game_t g;
    linebuf_t net_in, user_in;
    char line[MAX_LINE + 1];

    if (argc != 3) {
        fprintf(stderr, "usage: %s <host> <port>\n", argv[0]);
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);

    memset(&g, 0, sizeof g);
    g.state = ST_NAMING;
    g.sock = connect_to(argv[1], argv[2]);
    if (g.sock < 0)
        return 1;
    lb_init(&net_in);
    lb_init(&user_in);

    ui_render(&g);                        /* nickname prompt */

    for (;;) {
        fd_set rset;
        struct timeval tv = { 1, 0 };     /* update the clock every second */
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
                printf("\nDisconnected from server.\n");
                break;
            }
            while ((rc = lb_next_line(&net_in, line)) != LB_NONE)
                if (rc == LB_LINE)
                    handler_on_line(&g, line);
        }

        if (FD_ISSET(STDIN_FILENO, &rset)) {
            if (lb_fill(&user_in, STDIN_FILENO) <= 0)
                break;                      /* Ctrl+D to disconnect, server handle it by disconnect*/
            while ((rc = lb_next_line(&user_in, line)) != LB_NONE) {
                if (rc == LB_LINE)
                    input_on_line(&g, line);
                else
                    printf("Input too long.\n");
            }
        }
    }

    close(g.sock);
    return 0;
}
