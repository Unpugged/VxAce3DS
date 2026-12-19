#pragma once
/* Map zoom (controls_map_zoom): while a map is on the screen, what belongs to it is drawn bigger around the
 * player, and windows, pictures and other things fixed to the screen stay as they are. */
#include <stdbool.h>

#include "rgss/graphics.h"

/* The part of the game's screen that the map is cut down to; it fills the whole picture. */
typedef struct { bool on; float x, y, w, h, scale_x, scale_y; } ZoomView;

/* Works out this frame's view and which Drawables belong to the map (Drawable.on_map). */
void zoom_frame(Drawable** list, int count, ZoomView* view);
