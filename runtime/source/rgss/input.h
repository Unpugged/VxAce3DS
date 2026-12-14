#pragma once
#include <stdbool.h>

/* RGSS3 input codes (the numbers behind Input::DOWN, Input::C, ...). */
typedef enum
{
	RGSS_DOWN = 2, RGSS_LEFT = 4, RGSS_RIGHT = 6, RGSS_UP = 8,
	RGSS_A = 11, RGSS_B = 12, RGSS_C = 13, RGSS_X = 14, RGSS_Y = 15, RGSS_Z = 16,
	RGSS_L = 17, RGSS_R = 18,
	RGSS_SHIFT = 21, RGSS_CTRL = 22, RGSS_ALT = 23,
	RGSS_F5 = 25, RGSS_F6 = 26, RGSS_F7 = 27, RGSS_F8 = 28, RGSS_F9 = 29,
	RGSS_KEY_MAX = 30,
} RgssKey;

/* Read the buttons now (keyboard scripts that replace Input.update). */
void input_scan(void);
/* Call once per drawn frame: reads them if the game hasn't since the last call. */
void input_poll(void);

/* Call once per frame (Input.update). */
void input_update(void);

bool input_press(int key);
bool input_trigger(int key);
/* Trigger, then again after 24 frames held and every 6 frames after that (RGSS3 timing). */
bool input_repeat(int key);
/* 0, or 2/4/6/8 for the most recently pressed direction. */
int input_dir4(void);
/* 0, or 1-9 numpad-style including diagonals. */
int input_dir8(void);

/* Code for a name such as "C" or "DOWN"; 0 if unknown. */
int input_key_from_name(const char* name);
const char* input_key_name(int key);
