#ifndef HANDLER_H
#define HANDLER_H

#include "client/client.h"

/* handle a line of text received from the server */
void handler_on_line(game_t *g, const char *line);

#endif
