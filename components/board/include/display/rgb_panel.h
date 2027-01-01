#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_lcd_types.h"

#define BOARD_MARQUEE_SLOTS 3

esp_err_t board_rgb_panel_create(esp_lcd_panel_handle_t *out_panel);
/* A rectangle in the UI's 480x320, native RGB565; x2/y2 exclusive. */
void board_rgb_panel_blit(int x1, int y1, int x2, int y2, const uint16_t *pixels);
/* Puts what was blitted on the glass, after the next vsync. */
void board_rgb_panel_present(void);
uint32_t board_rgb_panel_frames(void);
/* Lines of text the driver moves itself, one glass pixel a frame. The mask is
 * the line's coverage in logical pixels; place() gives the window it shows
 * through, also logical. */
bool board_rgb_panel_marquee_mask(unsigned slot, const uint8_t *mask, int width, int height);
void board_rgb_panel_marquee_place(unsigned slot, int x, int y, int w, int h, uint16_t colour,
                                   bool bounce);
void board_rgb_panel_marquee_off(unsigned slot);
/* Both apply to what is drawn from now on. */
void board_rgb_panel_set_flip(bool flip_x, bool flip_y);
void board_rgb_panel_set_invert(bool invert);
