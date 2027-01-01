#pragma once

#include <stdbool.h>

#include "lvgl.h"

/* Hands a travelling line to the display driver, or takes it back. Call from
 * the LVGL task every pass. True while the caller must leave the label alone:
 * the driver has it, or something covers it and it is blanked. */
bool ui_marquee_sync(unsigned slot, lv_obj_t *box, lv_obj_t *label, bool wanted, bool bounce);
