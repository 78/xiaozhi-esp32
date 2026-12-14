#ifndef MINDBUDDY_BOARD_CONFIG_H
#define MINDBUDDY_BOARD_CONFIG_H

#include <driver/gpio.h>

// ==========================================
// MINDBUDDY ESP32-S3 N16R8
// ==========================================

// Hardware
#define MINDBUDDY_FLASH_SIZE_MB 16
#define MINDBUDDY_PSRAM_SIZE_MB 8

// MAX98357A speaker test image only: 1 plays a one-shot 1 kHz tone after the
// codec starts and logs I2S write counters. Keep 0 for normal firmware.
#define MINDBUDDY_SPEAKER_TEST 0

// ==========================================
// AUDIO CONFIGURATION
// ==========================================

#define AUDIO_INPUT_SAMPLE_RATE 16000
#define AUDIO_OUTPUT_SAMPLE_RATE 24000

#define AUDIO_I2S_METHOD_SIMPLEX

// INMP441 Microphone
#define AUDIO_I2S_MIC_GPIO_SCK GPIO_NUM_4
#define AUDIO_I2S_MIC_GPIO_WS GPIO_NUM_5
#define AUDIO_I2S_MIC_GPIO_DIN GPIO_NUM_6

// MAX98357A Speaker Amplifier
#define AUDIO_I2S_SPK_GPIO_BCLK GPIO_NUM_15
#define AUDIO_I2S_SPK_GPIO_LRCK GPIO_NUM_16
#define AUDIO_I2S_SPK_GPIO_DOUT GPIO_NUM_7

// ==========================================
// DISPLAY CONFIGURATION
// ==========================================

// 2.4-inch SPI TFT
#define DISPLAY_SPI_HOST SPI3_HOST

#define DISPLAY_WIDTH 320
#define DISPLAY_HEIGHT 240
#define DISPLAY_MOSI_PIN GPIO_NUM_11
#define DISPLAY_CLK_PIN GPIO_NUM_12
#define DISPLAY_CS_PIN GPIO_NUM_8
#define DISPLAY_DC_PIN GPIO_NUM_9
#define DISPLAY_RST_PIN GPIO_NUM_10

#define DISPLAY_SPI_MODE 0

#define DISPLAY_MIRROR_X true
#define DISPLAY_MIRROR_Y false
#define DISPLAY_SWAP_XY true
#define DISPLAY_OFFSET_X 0
#define DISPLAY_OFFSET_Y 0

// The 2.4-inch module is natively 240x320 (portrait); SWAP_XY above drives it
// as 320x240 landscape. It is driven with the ST7789 panel driver. To try an
// ILI9341 module instead, replace this define with LCD_TYPE_ILI9341_SERIAL.
#define LCD_TYPE_ST7789_SERIAL
// Inversion off: with it on, the panel showed the dark UI as a negative
// (white background, black eyes). Set back to true if colours look inverted.
#define DISPLAY_INVERT_COLOR false
#define DISPLAY_RGB_ORDER LCD_RGB_ELEMENT_ORDER_BGR

// Backlight will initially be handled separately.
#define DISPLAY_BACKLIGHT_PIN GPIO_NUM_NC
#define DISPLAY_BACKLIGHT_OUTPUT_INVERT false

#endif