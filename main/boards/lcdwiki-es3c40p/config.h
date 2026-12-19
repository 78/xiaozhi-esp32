#ifndef _BOARD_CONFIG_H_
#define _BOARD_CONFIG_H_

#include <driver/gpio.h>

// Tần số lấy mẫu âm thanh (ES8311)
#define AUDIO_INPUT_SAMPLE_RATE  24000
#define AUDIO_OUTPUT_SAMPLE_RATE 24000

// Chân I2S âm thanh (ES8311 + Amp FM8002E)
#define AUDIO_I2S_GPIO_MCLK      GPIO_NUM_4
#define AUDIO_I2S_GPIO_BCLK      GPIO_NUM_5
#define AUDIO_I2S_GPIO_WS        GPIO_NUM_7
#define AUDIO_I2S_GPIO_DOUT      GPIO_NUM_8   // ESP32 -> Loa (ES8311 DSDIN)
#define AUDIO_I2S_GPIO_DIN       GPIO_NUM_6   // Mic -> ESP32 (ES8311 ASDOUT)
#define AUDIO_CODEC_PA_PIN       GPIO_NUM_1   // FM8002E Enable (Mức thấp = Bật)
#define AUDIO_CODEC_I2C_SDA_PIN  GPIO_NUM_16
#define AUDIO_CODEC_I2C_SCL_PIN  GPIO_NUM_15
#define AUDIO_CODEC_ES8311_ADDR  ES8311_CODEC_DEFAULT_ADDR

// Nút bấm & Đèn RGB
#define BOOT_BUTTON_GPIO         GPIO_NUM_0
#define BUILTIN_LED_GPIO         GPIO_NUM_42

// Màn hình 4.0 inch ST7796S (SPI)
#define DISPLAY_SPI_SCK_PIN      GPIO_NUM_12
#define DISPLAY_SPI_MOSI_PIN     GPIO_NUM_11
#define DISPLAY_SPI_MISO_PIN     GPIO_NUM_13
#define DISPLAY_SPI_CS_PIN       GPIO_NUM_10
#define DISPLAY_DC_PIN           GPIO_NUM_46
#define DISPLAY_RST_PIN          GPIO_NUM_NC
#define DISPLAY_BACKLIGHT_PIN    GPIO_NUM_45
#define DISPLAY_BACKLIGHT_OUTPUT_INVERT false

// Độ phân giải (Xoay ngang 480x320 cho giao diện Xiaozhi đẹp nhất)
#define DISPLAY_WIDTH            480
#define DISPLAY_HEIGHT           320
#define DISPLAY_MIRROR_X         false
#define DISPLAY_MIRROR_Y         false
#define DISPLAY_SWAP_XY          true
#define DISPLAY_OFFSET_X         0
#define DISPLAY_OFFSET_Y         0

// Cảm ứng điện dung FT6336U (Dùng chung bus I2C 16/15)
#define TOUCH_I2C_SDA_PIN        GPIO_NUM_16
#define TOUCH_I2C_SCL_PIN        GPIO_NUM_15
#define TOUCH_RST_PIN            GPIO_NUM_18
#define TOUCH_INT_PIN            GPIO_NUM_17

#endif // _BOARD_CONFIG_H_
