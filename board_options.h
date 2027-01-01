#pragma once
/* board_options.h - VIEWE UEDX80480070E-WB-A (7" 800x480 RGB, ESP32-S3 N16R8). */
#include "board_parts.h"
#include "board_options_guard.h"

/* RGB pins and timings: components/board/include/display/sunton_8048s070.h */
#define DISPLAY DISPLAY_VIEWE_UEDX80480070
#define DISPLAY_SPI_PERIPHERAL 2  // not used by the RGB panel
#define TFT_CS_GPIO -1
#define TFT_DC_GPIO -1
#define TFT_BACKLIGHT_GPIO 2

/* GT911 touch. */
#define TOUCH_CHIP TOUCH_CHIP_GT911
#define FM_I2C_SDA_GPIO 19
#define FM_I2C_SCL_GPIO 20
/* Set to 1 if touches land mirrored. */
#define TOUCH_MIRROR_X 0
#define TOUCH_MIRROR_Y 0

/* No encoder and no buttons: their usual pins are the panel's. */
#define ENCODER_RIGHT_GPIO -1
#define ENCODER_LEFT_GPIO -1
#define ENCODER_BUTTON_GPIO -1
#define ENCODER_AS_BUTTONS 0

//#define IR_RECEIVER_GPIO 38

/* I2S to the on-board amplifier; no MCLK. For an external stereo DAC set
 * AUDIO_DAC_MONO to 0. */
#define AUDIO_DAC DAC_PCM5102
#define AUDIO_DAC_MONO 0
#define I2S_DOUT_GPIO 17
#define I2S_BCLK_GPIO 44
#define I2S_LRCK_GPIO 18
#define I2S_MCLK -1 

/* microSD over SPI3: the slot's CMD is MOSI, D0 is MISO, D3 (GPIO10) is CS. */
#define SDC_CS_GPIO 10
#define SDC_SCK_GPIO 12
#define SDC_MOSI_GPIO 11
#define SDC_MISO_GPIO 13

/* No USB drive: GPIO19/20 carry the touch panel's I2C.
 * No WS2812: GPIO1 is the panel's G5. */

#define YANDEX_MUSIC FEATURE_ON
#define DLNA FEATURE_ON
