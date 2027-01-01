// Waveshare ESP32-C6-Touch-LCD-1.47: display, touch, accelerometer, backlight and BOOT button.
#pragma once
#include <stdbool.h>

void board_init(void);              // display + touch + LVGL task
void board_backlight(int percent);  // at 0 the screen sleeps too; needs the LVGL lock
void board_rest(bool rest);         // let the processor slow down when it has nothing to do
// Clockwise turns of the remote itself, as seen from the front: 0 = normal portrait,
// 1 = left edge up, 2 = upside down, 3 = right edge up.
void board_set_turns(int turns);    // rotate picture and touch; needs the LVGL lock
int board_read_turns(void);         // from gravity; -1 = lying flat or in between
bool board_moved(void);             // was the remote being moved at the latest board_read_turns?

bool board_button_pressed(void);    // BOOT
void board_off(void);               // everything; only the RST button turns it on. Needs the LVGL lock
