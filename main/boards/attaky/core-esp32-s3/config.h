#ifndef _BOARD_CONFIG_H_
#define _BOARD_CONFIG_H_

#include <driver/gpio.h>

#define AUDIO_INPUT_SAMPLE_RATE 24000
#define AUDIO_OUTPUT_SAMPLE_RATE 24000

#define AUDIO_I2S_MIC_GPIO_WS GPIO_NUM_9
#define AUDIO_I2S_MIC_GPIO_SCK GPIO_NUM_39
#define AUDIO_I2S_MIC_GPIO_DIN GPIO_NUM_16
#define AUDIO_I2S_SPK_GPIO_DOUT GPIO_NUM_18
#define AUDIO_I2S_SPK_GPIO_BCLK GPIO_NUM_17
#define AUDIO_I2S_SPK_GPIO_LRCK GPIO_NUM_21

#define BOOT_BUTTON_GPIO GPIO_NUM_38
#define FACTORY_RESET_PRESS_MS 10000

// Every key except BOOT is wired to port 0 of an I2C expander, active low.
#define KEY_EXPANDER_I2C_SDA_PIN GPIO_NUM_2
#define KEY_EXPANDER_I2C_SCL_PIN GPIO_NUM_1
#define I2C_SPEED_HZ (400 * 1000)
#define KEY_EXPANDER_I2C_ADDR 0x59
#define KEY_DOWN_MASK (1 << 0)
#define KEY_LEFT_MASK (1 << 1)
#define KEY_SELECT_MASK (1 << 2)
#define KEY_RIGHT_MASK (1 << 3)
#define KEY_UP_MASK (1 << 4)
#define KEY_L1_MASK (1 << 5)
#define KEY_R1_MASK (1 << 6)
#define KEY_POWER_MASK (1 << 7)

// The power key interrupts the key expander, whose interrupt output is an input (port 1, bit 7)
// of a second expander. The interrupt output of that one is the wake-up line, active low.
#define WAKE_EXPANDER_I2C_ADDR 0x58
#define WAKE_EXPANDER_KEY_MASK (1 << 7)
#define KEY_WAKE_GPIO GPIO_NUM_4

// The touch panel is on the same I2C bus. Port 1, bit 3 of the key expander resets it, active low.
#define TOUCH_RESET_MASK (1 << 3)
#define TOUCH_SWAP_XY true
#define TOUCH_MIRROR_X false
#define TOUCH_MIRROR_Y true

#define SCREEN_OFF_SECONDS 60
#define DEEP_SLEEP_SECONDS (10 * 60)

#define DISPLAY_SPI_SCK_PIN GPIO_NUM_11
#define DISPLAY_SPI_MOSI_PIN GPIO_NUM_13
#define DISPLAY_SPI_CS_PIN GPIO_NUM_45
#define DISPLAY_DC_PIN GPIO_NUM_12
#define DISPLAY_RST_PIN GPIO_NUM_10
#define DISPLAY_SPI_MODE 3
#define DISPLAY_SPI_SCLK_HZ (40 * 1000 * 1000)

#define DISPLAY_WIDTH 320
#define DISPLAY_HEIGHT 240
#define DISPLAY_SWAP_XY true
#define DISPLAY_MIRROR_X false
#define DISPLAY_MIRROR_Y true
#define DISPLAY_OFFSET_X 0
#define DISPLAY_OFFSET_Y 0

#define DISPLAY_BACKLIGHT_PIN GPIO_NUM_14
#define DISPLAY_BACKLIGHT_OUTPUT_INVERT false

#endif  // _BOARD_CONFIG_H_
