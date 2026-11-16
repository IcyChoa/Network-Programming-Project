#ifndef UI_H
#define UI_H

#include "client/client.h"

/* Replace / append to the status line (printf-style). Shown at the bottom of every screen. */
void set_status(game_t *g, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void append_status(game_t *g, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/* Clear the screen and draw the whole screen for the current state */
void ui_render(const game_t *g);

/* Called about once a second: redraw only the clock line, leaving what the user is typing alone */
void ui_tick(const game_t *g);

#endif
