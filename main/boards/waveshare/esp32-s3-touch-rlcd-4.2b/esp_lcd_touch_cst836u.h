/*
 * SPDX-FileCopyrightText: 2026 Waveshare
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief ESP LCD touch driver for CST836U.
 */

#pragma once

#include "esp_lcd_touch.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Create a CST836U touch controller in polling mode.
 *
 * @param[in] io I2C panel IO handle owned by the caller.
 * @param[in] config Touch controller configuration.
 * @param[out] out_touch Returned touch controller handle.
 */
esp_err_t esp_lcd_touch_new_i2c_cst836u(const esp_lcd_panel_io_handle_t io,
                                        const esp_lcd_touch_config_t* config,
                                        esp_lcd_touch_handle_t* out_touch);

#define ESP_LCD_TOUCH_IO_I2C_CST836U_ADDRESS (0x15)

#define ESP_LCD_TOUCH_IO_I2C_CST836U_CONFIG()             \
    {                                                     \
        .dev_addr = ESP_LCD_TOUCH_IO_I2C_CST836U_ADDRESS, \
        .control_phase_bytes = 1,                         \
        .dc_bit_offset = 0,                               \
        .lcd_cmd_bits = 8,                                \
        .flags =                                          \
            {                                             \
                .disable_control_phase = 1,               \
            },                                            \
    }

#ifdef __cplusplus
}
#endif
