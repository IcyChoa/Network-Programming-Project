/*
 * main script for server, create lobby thread
 *
 * usage:./bin/server <port> [network weights, default models/othello_net.bin]
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "server/ai.h"
#include "server/lobby.h"
#include "server/server.h"

#define DEFAULT_WEIGHTS "models/othello_net.bin"

// print a line to stderr, whole line a time, no mixing problems
void server_log(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    fprintf(stderr, "[server] %s\n", buf);
}

void reply_err(client_t *c, const char *code, const char *detail)
{
    if (detail)
        send_line(c->fd, "ERR %s %s", code, detail);
    else
        send_line(c->fd, "ERR %s", code);
}
// open a listen socket on the specified port, return fd or -1 on error
static int open_listen_socket(int port)
{
    struct sockaddr_in addr;
    int fd, on = 1;

    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        return -1;
    }
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);

    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);   /* accepts any other addr, not just 127.0.0.1. For testing on different machines */
    addr.sin_port = htons((unsigned short)port);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(fd);
        return -1;
    }
    if (listen(fd, 16) < 0) {
        perror("listen");
        close(fd);
        return -1;
    }
    return fd;
}

int main(int argc, char **argv)
{
    const char *weights = argc == 3 ? argv[2] : DEFAULT_WEIGHTS;
    char err[256];
    long port;
    int listenfd;

    if (argc < 2 || argc > 3 || parse_long(argv[1], 1, 65535, &port) != 0) {
        fprintf(stderr, "usage: %s <port> [network weights, default %s]\n", argv[0], DEFAULT_WEIGHTS);
        return 1;
    }

    // avoid SIGPIPE signal when writing to a closed socket, so the whole process won't be killed
    signal(SIGPIPE, SIG_IGN);
    srand((unsigned)time(NULL) ^ (unsigned)getpid());

    // before any room thread starts: the network is shared read-only afterwards
    if (ai_init(weights, err, sizeof err) == 0)
        server_log("AI network loaded from %s", weights);
    else
        server_log("warning: %s; AI levels 2 and 3 will play like level 1", err);

    listenfd = open_listen_socket((int)port);
    if (listenfd < 0) {
        ai_shutdown();
        return 1;
    }
    server_log("listening on port %ld", port);

    lobby_run(listenfd);

    close(listenfd);
    ai_shutdown();
    return 0;
}
