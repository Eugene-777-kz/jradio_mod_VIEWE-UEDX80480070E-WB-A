#pragma once

#include "board_options.h"

/* VIEWE UEDX80480070E-WB-A (ESP32-S3 N16R8, EK9716 glass, GT911).
 * Set both to 1 if the picture comes up upside down. */
#define TFT_RGB_PANEL 2
#define TFT_WIDTH 532
#define TFT_HEIGHT 320
#define BOARD_DISPLAY_PORTRAIT 0
#define TFT_SWAP_XY 0
/* TFT_ROTATION 2 of the reference config: turned 180 degrees. Set both to 0
 * if the picture comes up upside down. */
#define TFT_MIRROR_X 0
#define TFT_MIRROR_Y 0
#define TFT_RGB_ORDER_BGR 0
#define TFT_INVERT_COLOR 0
/* Native RGB565 straight into the frame buffer. */
#define TFT_PIXEL_BYTE_SWAP 0
#define LCD_DRAW_LINES 10
#define BACKLIGHT_MIN_PERCENT 25
/* The PWM that lights this board's backlight in FusionBeat; 5 kHz did not.
 * Defined here, before the profile's shared defaults. */
#define BACKLIGHT_PWM_HZ 1000
#define BACKLIGHT_DUTY_BITS 10

#define RGB_PANEL_H_RES 800
#define RGB_PANEL_V_RES 480
/* The owner's tested values were 13 MHz, about 27 frames a second; 15 MHz
 * gives 31. If the picture drifts or stays dark, go back to 13. */
#ifndef DISPLAY_PIXEL_CLOCK_HZ
#define DISPLAY_PIXEL_CLOCK_HZ (13 * 1000 * 1000)
#endif
#define RGB_HSYNC_PULSE 48
#define RGB_HSYNC_BACK 40
#define RGB_HSYNC_FRONT 40
#define RGB_VSYNC_PULSE 31
#define RGB_VSYNC_BACK 13
#define RGB_VSYNC_FRONT 1
#define RGB_PCLK_ACTIVE_NEG 1
/* Internal SRAM: two buffers of this many pixels, 2 bytes each. */
#define RGB_BOUNCE_PIXELS (800 * 10)

#define RGB_PIN_HSYNC 39
#define RGB_PIN_VSYNC 41
#define RGB_PIN_DE 40
#define RGB_PIN_PCLK 42
/* B0..B4, G0..G5, R0..R4 */
#define RGB_PIN_DATA {8, 3, 46, 9, 1, 5, 6, 7, 15, 16, 4, 45, 48, 47, 21, 14}

#define BOARD_PANEL_NAME "VIEWE RGB 800x480"
