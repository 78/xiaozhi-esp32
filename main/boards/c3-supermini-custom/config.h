#ifndef _BOARD_CONFIG_H_
#define _BOARD_CONFIG_H_

#include <driver/gpio.h>

#define AUDIO_INPUT_SAMPLE_RATE  16000
#define AUDIO_OUTPUT_SAMPLE_RATE 24000

// Общие линии тактирования I2S для микрофона и усилителя (Simplex)
#define AUDIO_I2S_GPIO_BCLK GPIO_NUM_0
#define AUDIO_I2S_GPIO_WS   GPIO_NUM_1
#define AUDIO_I2S_GPIO_DIN  GPIO_NUM_3  // Данные с микрофона INMP441
#define AUDIO_I2S_GPIO_DOUT GPIO_NUM_2  // Данные на динамик MAX98357A

// Общая шина I2C (OLED + MPU6050)
#define DISPLAY_SDA_PIN GPIO_NUM_4
#define DISPLAY_SCL_PIN GPIO_NUM_5
#define DISPLAY_WIDTH   128
#define DISPLAY_HEIGHT  64
#define DISPLAY_MIRROR_X true
#define DISPLAY_MIRROR_Y true

// Кнопка TTP223B и периферия
#define BOOT_BUTTON_GPIO GPIO_NUM_9
#define VIBRO_PWM_GPIO   GPIO_NUM_6
#define BUZZER_PWM_GPIO  GPIO_NUM_7
#define MPU6050_I2C_ADDR 0x68

#endif // _BOARD_CONFIG_H_
