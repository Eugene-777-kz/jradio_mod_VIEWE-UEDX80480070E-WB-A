#include "board_display_profile.h"

#if TFT_RGB_PANEL

#include <string.h>

#include "display/rgb_panel.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

/* The UI draws 480x320 or wider logical pixels; they reach the glass at 3:2.
 *
 * s_draw takes the UI's bands, present() copies the finished rectangle to
 * s_live, and one task composes s_live plus the marquees into whichever frame
 * buffer is off the glass, then switches at a frame boundary. A marquee moves
 * one glass pixel a frame, which the UI's own redraw could not do. */

static const char *TAG = "rgb_panel";

#define VIEW_WIDTH (TFT_WIDTH * 3 / 2)
#define VIEW_HEIGHT (TFT_HEIGHT * 3 / 2)
#define VIEW_X ((RGB_PANEL_H_RES - VIEW_WIDTH) / 2)
#define VIEW_Y ((RGB_PANEL_V_RES - VIEW_HEIGHT) / 2)
_Static_assert(VIEW_X >= 0 && VIEW_Y >= 0, "scaled UI does not fit the glass");

/* In frames of the glass, about 35 a second: a 7 s rest at the start of a
 * line between travels, 1.5 s at its far end. */
#define MARQUEE_REST_FRAMES 245
#define MARQUEE_END_FRAMES 52

typedef struct {
    int x1, y1, x2, y2;  // logical, x2/y2 exclusive; empty when x2 <= x1
} rect_t;

typedef struct {
    bool on;
    bool bounce;
    uint8_t *mask;  // glass resolution, one coverage byte a pixel
    int mask_w, mask_h;
    int x, y, w, h;  // the window, logical
    uint16_t colour;
    int offset;  // glass pixels travelled
    int dir;
    int hold;
} marquee_t;

static uint16_t *s_fbs[2];
static unsigned s_back = 1;
static esp_lcd_panel_handle_t s_panel_handle;
static uint16_t *s_draw;
static uint16_t *s_live;
static SemaphoreHandle_t s_frame_done;
static SemaphoreHandle_t s_lock;  // s_live, s_dirty, the marquees
static rect_t s_pending;          // drawn, not yet presented; the UI task's
static rect_t s_dirty;            // presented, not yet composed
static rect_t s_previous[1 + BOARD_MARQUEE_SLOTS];  // what the other buffer lacks
static marquee_t s_marquee[BOARD_MARQUEE_SLOTS];
static bool s_flip_x;
static bool s_flip_y;
static uint16_t s_invert;

static void join(rect_t *to, int x1, int y1, int x2, int y2)
{
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > TFT_WIDTH) x2 = TFT_WIDTH;
    if (y2 > TFT_HEIGHT) y2 = TFT_HEIGHT;
    if (x2 <= x1 || y2 <= y1) return;
    if (to->x2 <= to->x1) {
        *to = (rect_t){x1, y1, x2, y2};
        return;
    }
    if (x1 < to->x1) to->x1 = x1;
    if (y1 < to->y1) to->y1 = y1;
    if (x2 > to->x2) to->x2 = x2;
    if (y2 > to->y2) to->y2 = y2;
}

static IRAM_ATTR bool on_frame_done(esp_lcd_panel_handle_t panel,
                                    const esp_lcd_rgb_panel_event_data_t *data, void *user)
{
    (void)panel;
    (void)data;
    (void)user;
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_frame_done, &woken);
    return woken == pdTRUE;
}

// The mean of two RGB565 pixels, channel by channel.
static inline uint16_t mix(uint16_t a, uint16_t b)
{
    return (uint16_t)((a & b) + (((a ^ b) & 0xF7DEU) >> 1));
}

// `colour` over `under`, by coverage.
static inline uint16_t blend(uint16_t colour, uint16_t under, unsigned coverage)
{
    const uint32_t alpha = (coverage + 4U) >> 3;  // 0..32
    const uint32_t f = (colour | ((uint32_t)colour << 16)) & 0x07E0F81FU;
    const uint32_t b = (under | ((uint32_t)under << 16)) & 0x07E0F81FU;
    const uint32_t r = ((((f - b) * alpha) >> 5) + b) & 0x07E0F81FU;
    return (uint16_t)(r | (r >> 16));
}

// Where view pixel (dx, dy) lives in `fb`.
static inline uint16_t *view_pixel(uint16_t *fb, int dx, int dy)
{
    const int col = VIEW_X + (s_flip_x ? VIEW_WIDTH - 1 - dx : dx);
    const int row = VIEW_Y + (s_flip_y ? VIEW_HEIGHT - 1 - dy : dy);
    return fb + (size_t)row * RGB_PANEL_H_RES + col;
}

/* 3:2 with the middle pixel blended: two source pixels a, b become
 * a, (a+b)/2, b, both ways. Works on whole 2x2 blocks, so no seams. */
static void compose_rect(uint16_t *fb, rect_t r)
{
    if (r.x2 <= r.x1 || r.y2 <= r.y1) return;
    const ptrdiff_t step = s_flip_x ? -1 : 1;
    const ptrdiff_t pitch = s_flip_y ? -RGB_PANEL_H_RES : RGB_PANEL_H_RES;
    for (int y = r.y1 & ~1; y < r.y2; y += 2) {
        const uint16_t *top = s_live + (size_t)y * TFT_WIDTH;
        const uint16_t *low = top + TFT_WIDTH;
        for (int x = r.x1 & ~1; x < r.x2; x += 2) {
            const uint16_t a = top[x], b = top[x + 1], c = low[x], d = low[x + 1];
            const uint16_t ab = mix(a, b), cd = mix(c, d);
            const uint16_t block[3][3] = {
                {a, ab, b}, {mix(a, c), mix(ab, cd), mix(b, d)}, {c, cd, d}};
            uint16_t *out = view_pixel(fb, x * 3 / 2, y * 3 / 2);
            for (int row = 0; row < 3; ++row, out += pitch) {
                out[0] = block[row][0] ^ s_invert;
                out[step] = block[row][1] ^ s_invert;
                out[2 * step] = block[row][2] ^ s_invert;
            }
        }
    }
}

// The whole blocks a marquee's window touches.
static rect_t marquee_rect(const marquee_t *m)
{
    return (rect_t){m->x & ~1, m->y & ~1, (m->x + m->w + 1) & ~1, (m->y + m->h + 1) & ~1};
}

static void marquee_draw(uint16_t *fb, const marquee_t *m)
{
    const int left = m->x * 3 / 2;
    const int top = m->y * 3 / 2;
    const int width = m->w * 3 / 2;
    const uint16_t colour = m->colour ^ s_invert;
    const ptrdiff_t step = s_flip_x ? -1 : 1;
    for (int row = 0; row < m->mask_h && top + row < VIEW_HEIGHT; ++row) {
        const uint8_t *in = m->mask + (size_t)row * m->mask_w + m->offset;
        uint16_t *out = view_pixel(fb, left, top + row);
        for (int col = 0; col < width && left + col < VIEW_WIDTH; ++col, out += step) {
            if (m->offset + col >= m->mask_w) break;
            if (in[col] != 0U) *out = blend(colour, *out, in[col]);
        }
    }
}

static void marquee_advance(marquee_t *m)
{
    const int distance = m->mask_w - m->w * 3 / 2;
    if (distance <= 0) {
        m->offset = 0;
        return;
    }
    if (m->hold > 0) {
        --m->hold;
        return;
    }
    if (!m->bounce && m->offset >= distance) {
        m->offset = 0;  // back to the start, and rest there
        m->hold = MARQUEE_REST_FRAMES;
        return;
    }
    m->offset += m->dir;
    if (m->offset >= distance) {
        m->offset = distance;
        m->dir = m->bounce ? -1 : 1;
        m->hold = MARQUEE_END_FRAMES;
    } else if (m->offset <= 0) {
        m->offset = 0;
        m->dir = 1;
        m->hold = MARQUEE_REST_FRAMES;
    }
}

// One frame: everything that changed, into the buffer that is off the glass.
static void compose_frame(void)
{
    rect_t now[1 + BOARD_MARQUEE_SLOTS] = {0};
    (void)xSemaphoreTake(s_lock, portMAX_DELAY);
    now[0] = s_dirty;
    s_dirty = (rect_t){0};
    bool work = now[0].x2 > now[0].x1;
    for (int i = 0; i < BOARD_MARQUEE_SLOTS; ++i) {
        if (s_marquee[i].on) {
            marquee_advance(&s_marquee[i]);
            now[1 + i] = marquee_rect(&s_marquee[i]);
            work = true;
        }
    }
    for (int i = 0; i <= BOARD_MARQUEE_SLOTS; ++i) {
        if (s_previous[i].x2 > s_previous[i].x1) work = true;
    }
    if (!work) {
        (void)xSemaphoreGive(s_lock);
        return;
    }
    uint16_t *const fb = s_fbs[s_back];
    for (int i = 0; i <= BOARD_MARQUEE_SLOTS; ++i) {
        compose_rect(fb, now[i]);
        compose_rect(fb, s_previous[i]);
    }
    // After every background: any of them may have painted over a line.
    for (int i = 0; i < BOARD_MARQUEE_SLOTS; ++i) {
        if (s_marquee[i].on) marquee_draw(fb, &s_marquee[i]);
    }
    memcpy(s_previous, now, sizeof(s_previous));
    (void)xSemaphoreGive(s_lock);

    // Given its own buffer, the driver only switches to it at the next frame.
    (void)esp_lcd_panel_draw_bitmap(s_panel_handle, 0, 0, RGB_PANEL_H_RES, RGB_PANEL_V_RES, fb);
    (void)xSemaphoreTake(s_frame_done, 0);  // the next one frees the other buffer
    s_back ^= 1U;
}

static void compose_task(void *unused)
{
    (void)unused;
    for (;;) {
        if (xSemaphoreTake(s_frame_done, pdMS_TO_TICKS(100)) == pdTRUE) compose_frame();
    }
}

esp_err_t board_rgb_panel_create(esp_lcd_panel_handle_t *out_panel)
{
    const esp_lcd_rgb_panel_config_t config = {
        .clk_src = LCD_CLK_SRC_DEFAULT,
        .timings = {
            .pclk_hz = DISPLAY_PIXEL_CLOCK_HZ,
            .h_res = RGB_PANEL_H_RES,
            .v_res = RGB_PANEL_V_RES,
            .hsync_pulse_width = RGB_HSYNC_PULSE,
            .hsync_back_porch = RGB_HSYNC_BACK,
            .hsync_front_porch = RGB_HSYNC_FRONT,
            .vsync_pulse_width = RGB_VSYNC_PULSE,
            .vsync_back_porch = RGB_VSYNC_BACK,
            .vsync_front_porch = RGB_VSYNC_FRONT,
            .flags.pclk_active_neg = RGB_PCLK_ACTIVE_NEG,
        },
        .data_width = 16,
        .bits_per_pixel = 16,
        .num_fbs = 2,
        .bounce_buffer_size_px = RGB_BOUNCE_PIXELS,
        .dma_burst_size = 64,
        .hsync_gpio_num = RGB_PIN_HSYNC,
        .vsync_gpio_num = RGB_PIN_VSYNC,
        .de_gpio_num = RGB_PIN_DE,
        .pclk_gpio_num = RGB_PIN_PCLK,
        .disp_gpio_num = -1,
        .data_gpio_nums = RGB_PIN_DATA,
        .flags.fb_in_psram = 1,
    };
    esp_lcd_panel_handle_t panel = NULL;
    ESP_RETURN_ON_ERROR(esp_lcd_new_rgb_panel(&config, &panel), TAG, "new panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(panel), TAG, "reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel), TAG, "init");
    void *fb0 = NULL;
    void *fb1 = NULL;
    ESP_RETURN_ON_ERROR(esp_lcd_rgb_panel_get_frame_buffer(panel, 2, &fb0, &fb1), TAG,
                        "frame buffers");
    s_fbs[0] = fb0;
    s_fbs[1] = fb1;
    s_panel_handle = panel;
    s_draw = heap_caps_calloc((size_t)TFT_WIDTH * TFT_HEIGHT, sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    s_live = heap_caps_calloc((size_t)TFT_WIDTH * TFT_HEIGHT, sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    s_frame_done = xSemaphoreCreateBinary();
    s_lock = xSemaphoreCreateMutex();
    if (s_draw == NULL || s_live == NULL || s_frame_done == NULL || s_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }
    const esp_lcd_rgb_panel_event_callbacks_t callbacks = {.on_frame_buf_complete = on_frame_done};
    ESP_RETURN_ON_ERROR(esp_lcd_rgb_panel_register_event_callbacks(panel, &callbacks, NULL), TAG,
                        "frame callback");
    if (xTaskCreate(compose_task, "rgb_compose", 3072, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    *out_panel = panel;
    return ESP_OK;
}

void board_rgb_panel_blit(int x1, int y1, int x2, int y2, const uint16_t *pixels)
{
    if (s_draw == NULL) return;
    const size_t width = (size_t)(x2 - x1);
    for (int y = y1; y < y2; ++y, pixels += width) {
        memcpy(s_draw + (size_t)y * TFT_WIDTH + x1, pixels, width * sizeof(uint16_t));
    }
    join(&s_pending, x1, y1, x2, y2);
}

void board_rgb_panel_present(void)
{
    if (s_live == NULL || s_pending.x2 <= s_pending.x1) return;
    const rect_t r = s_pending;
    s_pending = (rect_t){0};
    (void)xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int y = r.y1; y < r.y2; ++y) {
        const size_t at = (size_t)y * TFT_WIDTH + r.x1;
        memcpy(s_live + at, s_draw + at, (size_t)(r.x2 - r.x1) * sizeof(uint16_t));
    }
    join(&s_dirty, r.x1, r.y1, r.x2, r.y2);
    (void)xSemaphoreGive(s_lock);
}

bool board_rgb_panel_marquee_mask(unsigned slot, const uint8_t *mask, int width, int height)
{
    if (slot >= BOARD_MARQUEE_SLOTS || s_lock == NULL || width < 1 || height < 1) return false;
    const int gw = (width + 1) / 2 * 3;
    const int gh = (height + 1) / 2 * 3;
    uint8_t *glass = heap_caps_calloc((size_t)gw * gh, 1, MALLOC_CAP_SPIRAM);
    if (glass == NULL) return false;
    for (int y = 0; y < height; y += 2) {
        for (int x = 0; x < width; x += 2) {
            const unsigned a = mask[y * width + x];
            const unsigned b = x + 1 < width ? mask[y * width + x + 1] : 0U;
            const unsigned c = y + 1 < height ? mask[(y + 1) * width + x] : 0U;
            const unsigned d = x + 1 < width && y + 1 < height ? mask[(y + 1) * width + x + 1] : 0U;
            const unsigned block[3][3] = {{a, (a + b) / 2, b},
                                          {(a + c) / 2, (a + b + c + d) / 4, (b + d) / 2},
                                          {c, (c + d) / 2, d}};
            for (int row = 0; row < 3; ++row) {
                for (int col = 0; col < 3; ++col) {
                    glass[(y / 2 * 3 + row) * gw + x / 2 * 3 + col] = (uint8_t)block[row][col];
                }
            }
        }
    }
    (void)xSemaphoreTake(s_lock, portMAX_DELAY);
    marquee_t *m = &s_marquee[slot];
    heap_caps_free(m->mask);
    m->mask = glass;
    m->mask_w = gw;
    m->mask_h = gh;
    m->offset = 0;
    m->dir = 1;
    m->hold = MARQUEE_REST_FRAMES;
    (void)xSemaphoreGive(s_lock);
    return true;
}

void board_rgb_panel_marquee_place(unsigned slot, int x, int y, int w, int h, uint16_t colour,
                                   bool bounce)
{
    if (slot >= BOARD_MARQUEE_SLOTS || s_lock == NULL) return;
    if (x < 0 || y < 0 || w < 1 || h < 1 || x + w > TFT_WIDTH || y + h > TFT_HEIGHT) return;
    (void)xSemaphoreTake(s_lock, portMAX_DELAY);
    marquee_t *m = &s_marquee[slot];
    if (m->mask != NULL) {
        if (m->on && (m->x != x || m->y != y || m->w != w || m->h != h)) {
            const rect_t old = marquee_rect(m);
            join(&s_dirty, old.x1, old.y1, old.x2, old.y2);
        }
        m->x = x;
        m->y = y;
        m->w = w;
        m->h = h;
        m->colour = colour;
        m->bounce = bounce;
        m->on = true;
    }
    (void)xSemaphoreGive(s_lock);
}

void board_rgb_panel_marquee_off(unsigned slot)
{
    if (slot >= BOARD_MARQUEE_SLOTS || s_lock == NULL) return;
    (void)xSemaphoreTake(s_lock, portMAX_DELAY);
    marquee_t *m = &s_marquee[slot];
    if (m->on) {
        const rect_t old = marquee_rect(m);
        join(&s_dirty, old.x1, old.y1, old.x2, old.y2);
        m->on = false;
        m->offset = 0;
        m->dir = 1;
        m->hold = MARQUEE_REST_FRAMES;
    }
    (void)xSemaphoreGive(s_lock);
}

static void redraw_all(void)
{
    if (s_lock == NULL) return;
    (void)xSemaphoreTake(s_lock, portMAX_DELAY);
    join(&s_dirty, 0, 0, TFT_WIDTH, TFT_HEIGHT);
    (void)xSemaphoreGive(s_lock);
}

void board_rgb_panel_set_flip(bool flip_x, bool flip_y)
{
    s_flip_x = flip_x;
    s_flip_y = flip_y;
    redraw_all();
}

void board_rgb_panel_set_invert(bool invert)
{
    s_invert = invert ? 0xFFFFU : 0U;
    redraw_all();
}

#endif
