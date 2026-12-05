#pragma once

/* Bottom-screen "loading" banner and progress bar shown while the game loads its data.
 * The top third of the bottom console becomes a banner; the log keeps scrolling below it. */

/* Call once, just before the game's scripts start. */
void loadscreen_start(void);

/* Call every frame with the time (ms) the scripts took since the previous frame. */
void loadscreen_frame(double script_ms);

/* Call when the game exits; stops the bar if loading never finished. */
void loadscreen_stop(void);
