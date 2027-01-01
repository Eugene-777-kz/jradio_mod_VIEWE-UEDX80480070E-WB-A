#include "ui_marquee.h"

#include <stdint.h>
#include <string.h>

#include "board.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#define SLOTS 3
#define MAX_TEXT_WIDTH 2000

static const char *TAG = "marquee";

static struct {
    bool on;
    bool hidden;   // blanked under a menu
    uint32_t key;  // of the text the driver holds
} s_slot[SLOTS];

// Whether `obj` or anything inside it paints over `area`.
static bool paints(lv_obj_t *obj, const lv_area_t *area)
{
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return false;
    lv_area_t at;
    lv_obj_get_coords(obj, &at);
    if (at.x2 < area->x1 || at.x1 > area->x2 || at.y2 < area->y1 || at.y1 > area->y2) return false;
    if (lv_obj_check_type(obj, &lv_label_class)) return lv_label_get_text(obj)[0] != '\0';
    if (!lv_obj_check_type(obj, &lv_obj_class)) return true;
    if (lv_obj_get_style_bg_opa(obj, LV_PART_MAIN) > LV_OPA_MIN) return true;
    const uint32_t count = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < count; ++i) {
        if (paints(lv_obj_get_child(obj, (int32_t)i), area)) return true;
    }
    return false;
}

// Anything drawn after the box: its later siblings, its parents', the overlays.
static bool covered(lv_obj_t *box, const lv_area_t *area)
{
    for (lv_obj_t *obj = box; lv_obj_get_parent(obj) != NULL; obj = lv_obj_get_parent(obj)) {
        lv_obj_t *parent = lv_obj_get_parent(obj);
        const uint32_t count = lv_obj_get_child_count(parent);
        for (uint32_t i = (uint32_t)lv_obj_get_index(obj) + 1U; i < count; ++i) {
            if (paints(lv_obj_get_child(parent, (int32_t)i), area)) return true;
        }
    }
    lv_obj_t *const layers[] = {lv_layer_top(), lv_layer_sys()};
    for (unsigned l = 0; l < 2U; ++l) {
        const uint32_t count = lv_obj_get_child_count(layers[l]);
        for (uint32_t i = 0; i < count; ++i) {
            if (paints(lv_obj_get_child(layers[l], (int32_t)i), area)) return true;
        }
    }
    return false;
}

// FNV-1a over what decides the line's pixels.
static uint32_t line_key(const char *text, const lv_font_t *font, int32_t space)
{
    uint32_t hash = 2166136261U;
    for (const char *p = text; *p != '\0'; ++p) hash = (hash ^ (uint8_t)*p) * 16777619U;
    hash = (hash ^ (uint32_t)(uintptr_t)font) * 16777619U;
    return (hash ^ (uint32_t)space) * 16777619U;
}

// Draws the line once, white on black, and gives the driver its coverage.
static bool send_line(unsigned slot, const char *text, const lv_font_t *font, int32_t space,
                      int32_t width, int32_t height)
{
    uint16_t *pixels = heap_caps_aligned_alloc(
        64, (size_t)lv_draw_buf_width_to_stride((uint32_t)width, LV_COLOR_FORMAT_RGB565) * height,
        MALLOC_CAP_SPIRAM);
    uint8_t *mask = heap_caps_malloc((size_t)width * height, MALLOC_CAP_SPIRAM);
    bool sent = false;
    if (pixels != NULL && mask != NULL) {
        lv_obj_t *canvas = lv_canvas_create(NULL);
        if (canvas != NULL) {
            lv_canvas_set_buffer(canvas, pixels, width, height, LV_COLOR_FORMAT_RGB565);
            lv_canvas_fill_bg(canvas, lv_color_black(), LV_OPA_COVER);
            lv_layer_t layer;
            lv_canvas_init_layer(canvas, &layer);
            lv_draw_label_dsc_t dsc;
            lv_draw_label_dsc_init(&dsc);
            dsc.color = lv_color_white();
            dsc.font = font;
            dsc.text = text;
            dsc.letter_space = space;
            dsc.flag = LV_TEXT_FLAG_EXPAND;
            const lv_area_t area = {0, 0, width - 1, height - 1};
            lv_draw_label(&layer, &dsc, &area);
            lv_canvas_finish_layer(canvas, &layer);
            const lv_draw_buf_t *buf = lv_canvas_get_draw_buf(canvas);
            for (int32_t y = 0; y < height; ++y) {
                const uint16_t *row = (const uint16_t *)(buf->data + y * buf->header.stride);
                for (int32_t x = 0; x < width; ++x) {
                    const unsigned green = (row[x] >> 5) & 0x3FU;
                    mask[y * width + x] = (uint8_t)((green << 2) | (green >> 4));
                }
            }
            lv_obj_delete(canvas);
            sent = board_marquee_mask(slot, mask, width, height);
        }
    }
    heap_caps_free(pixels);
    heap_caps_free(mask);
    return sent;
}

static bool give_back(unsigned slot, lv_obj_t *label)
{
    if (s_slot[slot].on || s_slot[slot].hidden) {
        board_marquee_off(slot);
        lv_obj_remove_local_style_prop(label, LV_STYLE_TEXT_OPA, LV_PART_MAIN);
        s_slot[slot].on = false;
        s_slot[slot].hidden = false;
        ESP_LOGD(TAG, "line %u back to LVGL", slot);
    }
    return false;
}

bool ui_marquee_sync(unsigned slot, lv_obj_t *box, lv_obj_t *label, bool wanted, bool bounce)
{
    if (slot >= SLOTS || box == NULL || label == NULL) return false;
    // is_visible also sees a hidden parent.
    if (!wanted || !lv_obj_is_visible(box) || lv_obj_has_flag(label, LV_OBJ_FLAG_HIDDEN)) {
        return give_back(slot, label);
    }
    lv_obj_update_layout(box);
    lv_area_t view;
    lv_obj_get_content_coords(box, &view);
    lv_area_t line;
    lv_obj_get_coords(label, &line);
    const char *text = lv_label_get_text(label);
    const lv_font_t *font = lv_obj_get_style_text_font(label, LV_PART_MAIN);
    const int32_t space = lv_obj_get_style_text_letter_space(label, LV_PART_MAIN);
    lv_point_t size = {0};
    lv_text_get_size(&size, text, font, space, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);

    const int32_t top = line.y1 > view.y1 ? line.y1 : view.y1;
    const int32_t bottom = line.y2 < view.y2 ? line.y2 : view.y2;
    const lv_area_t window = {view.x1, top, view.x2, bottom};
    // A line that fits rests in place; LVGL draws it.
    if (bottom <= top) return give_back(slot, label);
    // Under a menu the line is not shown at all: nothing moves, nothing redraws.
    if (covered(box, &window)) {
        if (!s_slot[slot].hidden) {
            board_marquee_off(slot);
            lv_obj_set_style_text_opa(label, LV_OPA_TRANSP, LV_PART_MAIN);
            s_slot[slot].on = false;
            s_slot[slot].hidden = true;
        }
        return true;
    }
    if (size.x <= lv_area_get_width(&view) || size.x > MAX_TEXT_WIDTH) {
        return give_back(slot, label);
    }

    const uint32_t key = line_key(text, font, space);
    if (key != s_slot[slot].key) {
        if (!send_line(slot, text, font, space, size.x, bottom - top + 1)) {
            return give_back(slot, label);
        }
        s_slot[slot].key = key;
    }
    const lv_color_t colour = lv_obj_get_style_text_color(label, LV_PART_MAIN);
    board_marquee_place(slot, view.x1, top, lv_area_get_width(&view), bottom - top + 1,
                        lv_color_to_u16(colour), bounce);
    if (!s_slot[slot].on) {
        lv_obj_set_x(label, 0);
        lv_obj_set_style_text_opa(label, LV_OPA_TRANSP, LV_PART_MAIN);
        s_slot[slot].on = true;
        s_slot[slot].hidden = false;
        ESP_LOGI(TAG, "line %u moved by the display driver", slot);
    }
    return true;
}
