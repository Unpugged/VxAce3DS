#pragma once
#include <stdbool.h>

/* The controls screen: a button in the corner of the bottom screen opens it, and it then fills the
 * bottom screen until its X is tapped. The game is paused meanwhile. */

/* Draw the corner button (over the log console's banner). */
void ctlpanel_draw_button(void);

/* Call once per frame, after the frame is shown. Returns at once unless the corner button was
 * tapped; then it runs the panel and returns when it's closed. True if it ran. */
bool ctlpanel_update(void);
