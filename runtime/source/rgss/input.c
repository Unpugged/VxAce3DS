#include <3ds.h>
#include <string.h>

#include "rgss/input.h"

/*
 * 3DS button -> RGSS key. On PC: C = Z/Enter (confirm), B = X/Esc (cancel, menu),
 * A = Shift (dash), X/Y/Z = A/S/D, L/R = Q/W (page up/down).
 * KEY_UP etc. cover both the D-pad and the Circle Pad.
 */
static const struct { int key; u32 buttons; } KeyMap[] =
{
	{ RGSS_DOWN,  KEY_DOWN },
	{ RGSS_LEFT,  KEY_LEFT },
	{ RGSS_RIGHT, KEY_RIGHT },
	{ RGSS_UP,    KEY_UP },
	{ RGSS_C,     KEY_A },
	{ RGSS_B,     KEY_B | KEY_START },
	{ RGSS_A,     KEY_Y },
	{ RGSS_SHIFT, KEY_Y },
	{ RGSS_X,     KEY_X },
	{ RGSS_Y,     KEY_ZL },
	{ RGSS_Z,     KEY_ZR },
	{ RGSS_L,     KEY_L },
	{ RGSS_R,     KEY_R },
};

static const char* const KeyNames[RGSS_KEY_MAX] =
{
	[RGSS_DOWN] = "DOWN", [RGSS_LEFT] = "LEFT", [RGSS_RIGHT] = "RIGHT", [RGSS_UP] = "UP",
	[RGSS_A] = "A", [RGSS_B] = "B", [RGSS_C] = "C", [RGSS_X] = "X", [RGSS_Y] = "Y", [RGSS_Z] = "Z",
	[RGSS_L] = "L", [RGSS_R] = "R", [RGSS_SHIFT] = "SHIFT", [RGSS_CTRL] = "CTRL", [RGSS_ALT] = "ALT",
	[RGSS_F5] = "F5", [RGSS_F6] = "F6", [RGSS_F7] = "F7", [RGSS_F8] = "F8", [RGSS_F9] = "F9",
};

/* Frames each key has been held (0 = not pressed). */
static unsigned held[RGSS_KEY_MAX];
/* Frame number each direction was last pressed, for dir4/dir8 priority. */
static unsigned pressed_at[RGSS_KEY_MAX];
static unsigned frame;

static bool valid(int key) { return key > 0 && key < RGSS_KEY_MAX; }

void input_update(void)
{
	hidScanInput();
	u32 down = hidKeysHeld();
	frame++;

	bool now[RGSS_KEY_MAX] = { false };
	for (size_t i = 0; i < sizeof(KeyMap) / sizeof(KeyMap[0]); i++)
		if (down & KeyMap[i].buttons) now[KeyMap[i].key] = true;

	for (int k = 1; k < RGSS_KEY_MAX; k++)
	{
		if (!now[k]) { held[k] = 0; continue; }
		if (held[k] == 0) pressed_at[k] = frame;
		held[k]++;
	}
}

bool input_press(int key) { return valid(key) && held[key] > 0; }

bool input_trigger(int key) { return valid(key) && held[key] == 1; }

bool input_repeat(int key)
{
	if (!valid(key)) return false;
	unsigned h = held[key];
	return h == 1 || (h >= 24 && (h - 24) % 6 == 0);
}

int input_dir4(void)
{
	static const int dirs[] = { RGSS_DOWN, RGSS_LEFT, RGSS_RIGHT, RGSS_UP };
	int best = 0;
	unsigned best_at = 0;
	for (int i = 0; i < 4; i++)
	{
		int d = dirs[i];
		if (held[d] && pressed_at[d] >= best_at) { best = d; best_at = pressed_at[d]; }
	}
	return best;
}

int input_dir8(void)
{
	bool up = held[RGSS_UP], down = held[RGSS_DOWN], left = held[RGSS_LEFT], right = held[RGSS_RIGHT];
	if (up && down) up = down = false;
	if (left && right) left = right = false;
	int row = down ? 0 : up ? 2 : 1;      /* numpad rows: 1-3 bottom, 7-9 top */
	int col = left ? 1 : right ? 3 : 2;
	int dir = row * 3 + col;
	return dir == 5 ? 0 : dir;
}

int input_key_from_name(const char* name)
{
	for (int k = 1; k < RGSS_KEY_MAX; k++)
		if (KeyNames[k] && strcmp(KeyNames[k], name) == 0) return k;
	return 0;
}

const char* input_key_name(int key) { return valid(key) && KeyNames[key] ? KeyNames[key] : "?"; }
