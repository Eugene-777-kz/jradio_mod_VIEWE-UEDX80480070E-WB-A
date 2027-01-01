#include "board_touch.h"

#include "board_config.h"
#include "board_parts.h"
#include "board_display_profile.h"
#include "board_i2c.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "touch_chip.h"

static const char *TAG = "touch";

#define TOUCH_I2C_HZ 100000U
#define TOUCH_I2C_TIMEOUT_MS 50
#define TOUCH_I2C_TRIES 3

static i2c_master_dev_handle_t s_device;
static int s_int_gpio = BOARD_PIN_NONE;
static volatile bool s_mirror_x;
static volatile bool s_mirror_y;
static bool s_down;
static board_touch_point_t s_point;

void board_touch_set_mirror(bool mirror_x, bool mirror_y)
{
    s_mirror_x = mirror_x;
    s_mirror_y = mirror_y;
}

static bool s_axs;
#if TFT_RGB_PANEL
static bool s_gt911;
static uint16_t s_gt_width = 800;
static uint16_t s_gt_height = 480;
static int64_t s_gt_seen_us;
#define GT911_REG_CONFIG_SIZE 0x8048U
#define GT911_REG_STATUS 0x814EU
#define GT911_LIFT_US (60 * 1000)
#ifndef TOUCH_MIRROR_X
#define TOUCH_MIRROR_X 0
#endif
#ifndef TOUCH_MIRROR_Y
#define TOUCH_MIRROR_Y 0
#endif
#endif
static int64_t s_axs_seen_us;
static int64_t s_axs_asked_us;
#define TOUCH_AXS_LIFT_US (80 * 1000)
/* The touch is in the cells: the same electrodes drive the picture and sense
 * the finger, in turns the controller keeps. Asked every pass of the UI loop
 * at 100 kHz, it spent a fifth of its time answering, and the picture went
 * pale and kept ghosts a little more with every touch (2026-12-06). Once in
 * 20 ms at 400 kHz is FusionEdge's pace on this board. */
#define TOUCH_AXS_PERIOD_US (20 * 1000)
#define TOUCH_AXS_I2C_HZ 400000U

/* The AXS15231B's touch has no chip id to read: a probe of its address is
 * the whole check, and it is polled - its interrupt line is not known to be
 * wired to anything on the JC3248W535. */
static esp_err_t board_touch_init_axs(i2c_master_bus_handle_t bus, const board_config_t *board)
{
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < TOUCH_I2C_TRIES && err != ESP_OK; ++attempt) {
        err = i2c_master_probe(bus, TOUCH_AXS_I2C_ADDRESS, TOUCH_I2C_TIMEOUT_MS);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no AXS15231B touch on SDA %d / SCL %d: %s", board->i2c0_sda,
                 board->i2c0_scl, esp_err_to_name(err));
        return err;
    }
    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = TOUCH_AXS_I2C_ADDRESS,
        .scl_speed_hz = TOUCH_AXS_I2C_HZ,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &config, &s_device), TAG, "device");
    s_axs = true;
    ESP_LOGI(TAG, "AXS15231B touch found on SDA %d / SCL %d, polled", board->i2c0_sda,
             board->i2c0_scl);
    return ESP_OK;
}

#if TFT_RGB_PANEL
static esp_err_t gt911_read(uint16_t reg, uint8_t *out, size_t length)
{
    const uint8_t address[2] = {(uint8_t)(reg >> 8), (uint8_t)reg};
    return i2c_master_transmit_receive(s_device, address, sizeof(address), out, length,
                                       TOUCH_I2C_TIMEOUT_MS);
}

static esp_err_t board_touch_init_gt911(i2c_master_bus_handle_t bus, const board_config_t *board)
{
    // The address is latched from the INT line at reset, which is not wired.
    static const uint8_t addresses[] = {0x5D, 0x14};
    uint8_t found = 0U;
    for (int attempt = 0; attempt < TOUCH_I2C_TRIES && found == 0U; ++attempt) {
        for (size_t i = 0U; i < sizeof(addresses) && found == 0U; ++i) {
            if (i2c_master_probe(bus, addresses[i], TOUCH_I2C_TIMEOUT_MS) == ESP_OK) {
                found = addresses[i];
            }
        }
    }
    if (found == 0U) {
        ESP_LOGE(TAG, "no GT911 on SDA %d / SCL %d", board->i2c0_sda, board->i2c0_scl);
        return ESP_ERR_NOT_FOUND;
    }
    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = found,
        .scl_speed_hz = 400000U,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &config, &s_device), TAG, "device");
    uint8_t size[4];
    if (gt911_read(GT911_REG_CONFIG_SIZE, size, sizeof(size)) == ESP_OK) {
        const uint16_t width = (uint16_t)(size[0] | (size[1] << 8));
        const uint16_t height = (uint16_t)(size[2] | (size[3] << 8));
        if (width != 0U && height != 0U) {
            s_gt_width = width;
            s_gt_height = height;
        }
    }
    s_gt911 = true;
    ESP_LOGI(TAG, "GT911 at 0x%02x, %ux%u", found, s_gt_width, s_gt_height);
    return ESP_OK;
}

static int gt911_clamp(int value, int limit)
{
    return value < 0 ? 0 : value >= limit ? limit - 1 : value;
}

static bool board_touch_read_gt911(board_touch_point_t *point)
{
    uint8_t regs[6];  // status, track id, x low/high, y low/high
    const int64_t now_us = esp_timer_get_time();
    if (gt911_read(GT911_REG_STATUS, regs, sizeof(regs)) == ESP_OK && (regs[0] & 0x80U) != 0U) {
        const unsigned count = regs[0] & 0x0FU;
        s_down = count > 0U && count <= 5U;
        if (s_down) {
            s_gt_seen_us = now_us;
            // To the glass's 800x480, then into the centred 720x480 view.
            const int gx = (regs[2] | (regs[3] << 8)) * RGB_PANEL_H_RES / s_gt_width;
            const int gy = (regs[4] | (regs[5] << 8)) * RGB_PANEL_V_RES / s_gt_height;
            int x = gt911_clamp((gx - (RGB_PANEL_H_RES - TFT_WIDTH * 3 / 2) / 2) * 2 / 3, TFT_WIDTH);
            int y = gt911_clamp((gy - (RGB_PANEL_V_RES - TFT_HEIGHT * 3 / 2) / 2) * 2 / 3, TFT_HEIGHT);
            if (s_mirror_x != (bool)TOUCH_MIRROR_X) x = TFT_WIDTH - 1 - x;
            if (s_mirror_y != (bool)TOUCH_MIRROR_Y) y = TFT_HEIGHT - 1 - y;
            s_point = (board_touch_point_t){x, y};
        }
        const uint8_t clear[3] = {GT911_REG_STATUS >> 8, GT911_REG_STATUS & 0xFF, 0};
        (void)i2c_master_transmit(s_device, clear, sizeof(clear), TOUCH_I2C_TIMEOUT_MS);
    } else if (s_down && now_us - s_gt_seen_us > GT911_LIFT_US) {
        s_down = false;
    }
    if (s_down) *point = s_point;
    return s_down;
}
#endif

esp_err_t board_touch_init(void)
{
    const board_config_t *board = board_config_get();
    i2c_master_bus_handle_t bus = NULL;
    ESP_RETURN_ON_ERROR(board_i2c0_bus(&bus), TAG, "bus");
#if TFT_RGB_PANEL
    if (board->touch == TOUCH_CHIP_GT911) return board_touch_init_gt911(bus, board);
#endif
    if (board->touch == TOUCH_CHIP_AXS15231B) return board_touch_init_axs(bus, board);
    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = TOUCH_CHIP_I2C_ADDRESS,
        .scl_speed_hz = TOUCH_I2C_HZ,
    };
    i2c_master_dev_handle_t device = NULL;
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &config, &device), TAG, "device");

    const uint8_t id_reg = TOUCH_CHIP_REG_ID;
    uint8_t id = 0U;
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < TOUCH_I2C_TRIES && err != ESP_OK; ++attempt) {
        err = i2c_master_transmit_receive(device, &id_reg, 1, &id, 1, TOUCH_I2C_TIMEOUT_MS);
    }
    if (err == ESP_OK && id != TOUCH_CHIP_ID_FT6336U) err = ESP_ERR_NOT_FOUND;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no FT6336U on SDA %d / SCL %d (chip id 0x%02x): %s", board->i2c0_sda,
                 board->i2c0_scl, id, esp_err_to_name(err));
        (void)i2c_master_bus_rm_device(device);
        return err;
    }

    /* Without the level mode the line only pulses, and read as a level it
     * would say nobody is touching: fall back to asking the chip every time. */
    const uint8_t mode[2] = {TOUCH_CHIP_REG_MODE, TOUCH_CHIP_MODE_LEVEL};
    err = ESP_FAIL;
    for (int attempt = 0; attempt < TOUCH_I2C_TRIES && err != ESP_OK; ++attempt) {
        err = i2c_master_transmit(device, mode, sizeof(mode), TOUCH_I2C_TIMEOUT_MS);
    }
    if (board->touch_int >= 0 && err == ESP_OK) {
        const gpio_config_t input = {
            .pin_bit_mask = 1ULL << board->touch_int,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
        };
        ESP_RETURN_ON_ERROR(gpio_config(&input), TAG, "interrupt pin");
        s_int_gpio = board->touch_int;
    }
    s_device = device;
    ESP_LOGI(TAG, "FT6336U found on SDA %d / SCL %d, %s", board->i2c0_sda, board->i2c0_scl,
             s_int_gpio >= 0 ? "interrupt line in use" : "polled");
    return ESP_OK;
}

bool board_touch_read(board_touch_point_t *point)
{
    if (s_device == NULL) return false;
    if (s_int_gpio >= 0 && gpio_get_level(s_int_gpio) != 0) {
        s_down = false;
        return false;
    }
#if TFT_RGB_PANEL
    if (s_gt911) return board_touch_read_gt911(point);
#endif
    if (s_axs) {
        const int64_t asked_us = esp_timer_get_time();
        if (asked_us - s_axs_asked_us < TOUCH_AXS_PERIOD_US) {
            if (s_down) *point = s_point;
            return s_down;
        }
        s_axs_asked_us = asked_us;
        uint8_t report[TOUCH_AXS_REPORT_BYTES];
        esp_err_t err = i2c_master_transmit(s_device, touch_axs_command,
                                            TOUCH_AXS_COMMAND_BYTES, TOUCH_I2C_TIMEOUT_MS);
        if (err == ESP_OK) {
            err = i2c_master_receive(s_device, report, sizeof(report), TOUCH_I2C_TIMEOUT_MS);
        }
        if (err == ESP_OK) {
            touch_chip_point_t chip;
            /* A finger held still reads back as all 0xFF every so often -
             * gaps of 14 to 51 ms on the bench, 2026-12-05 - and a lift reads
             * the same, so only time tells them apart. Taken as lifts, they
             * cut every hold and every drag short: no way out of a screen,
             * no volume. */
            const int64_t now_us = esp_timer_get_time();
            if (touch_axs_decode(report, &chip)) {
                s_down = true;
                s_axs_seen_us = now_us;
            } else if (now_us - s_axs_seen_us >= TOUCH_AXS_LIFT_US) {
                s_down = false;
            }
            if (s_down && s_axs_seen_us == now_us) {
                const touch_chip_point_t screen =
                    touch_axs_place(chip, TFT_WIDTH, TFT_HEIGHT, !BOARD_DISPLAY_PORTRAIT, s_mirror_x,
                                    s_mirror_y);
                s_point = (board_touch_point_t){screen.x, screen.y};
            }
        }
        if (s_down) *point = s_point;
        return s_down;
    }
    const uint8_t first = TOUCH_CHIP_REG_REPORT;
    uint8_t regs[TOUCH_CHIP_REPORT_REGS];
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < TOUCH_I2C_TRIES && err != ESP_OK; ++attempt) {
        err = i2c_master_transmit_receive(s_device, &first, 1, regs, sizeof(regs),
                                          TOUCH_I2C_TIMEOUT_MS);
    }
    if (err == ESP_OK) {
        touch_chip_point_t chip;
        s_down = touch_chip_decode(regs, &chip);
        if (s_down) {
            const touch_chip_point_t screen = touch_chip_place(
                chip, TFT_WIDTH, TFT_HEIGHT, TFT_SWAP_XY, s_mirror_x, s_mirror_y);
            s_point = (board_touch_point_t){screen.x, screen.y};
        }
    }
    if (s_down) *point = s_point;
    return s_down;
}
