/*
 * SPDX-FileCopyrightText: 2026 Waveshare
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "esp_lcd_touch_cst836u.h"
#include <stdlib.h>
#include <string.h>
#include "esp_lcd_panel_io.h"
#include "esp_log.h"

static const char* TAG = "CST836U";

/* CST836U registers */
#define ESP_LCD_TOUCH_CST836U_TOUCH_COUNT_REG 0x02
#define ESP_LCD_TOUCH_CST836U_FIRST_POINT_REG 0x03

/* CST836U parameters */
#define CST836U_MAX_TOUCH_POINTS 2
#define CST836U_REPORT_BYTES 20
#define CST836U_READ_BYTES 5
#define CST836U_POINT_BYTES 6
#define CST836U_POINT_COORD_BYTES 4
#define CST836U_MAX_REPORT_POINTS                                                                 \
    (1 +                                                                                          \
     (CST836U_REPORT_BYTES - ESP_LCD_TOUCH_CST836U_FIRST_POINT_REG - CST836U_POINT_COORD_BYTES) / \
         CST836U_POINT_BYTES)
#define CST836U_CONTACT_HOLD_MS 60
#define CST836U_ERROR_LOG_INTERVAL_MS 2000

_Static_assert(CONFIG_ESP_LCD_TOUCH_MAX_POINTS >= CST836U_MAX_TOUCH_POINTS,
               "Enable at least two touch points in esp_lcd_touch");

typedef struct {
    esp_lcd_touch_t touch;
    uint32_t last_error_log_ms;
    uint32_t last_report_log_ms;
    uint32_t last_seen_ms[CST836U_MAX_TOUCH_POINTS];
    uint8_t primary_id;
    bool logged_error;
    bool logged_report;
    bool had_two_contacts;
} cst836u_t;

typedef struct {
    uint8_t reported;
    uint8_t count;
    uint8_t active;
    uint8_t released;
    bool irregular;
} cst836u_frame_t;

/*******************************************************************************
 * Function definitions
 *******************************************************************************/
static esp_err_t esp_lcd_touch_cst836u_read_data(esp_lcd_touch_handle_t tp);
static bool esp_lcd_touch_cst836u_get_xy(esp_lcd_touch_handle_t tp, uint16_t* x, uint16_t* y,
                                         uint16_t* strength, uint8_t* point_num,
                                         uint8_t max_point_num);
static esp_err_t esp_lcd_touch_cst836u_get_track_id(esp_lcd_touch_handle_t tp, uint8_t* ids,
                                                    uint8_t point_num);
static esp_err_t esp_lcd_touch_cst836u_del(esp_lcd_touch_handle_t tp);
static esp_err_t cst836u_read_report(esp_lcd_panel_io_handle_t io,
                                     uint8_t report[CST836U_REPORT_BYTES]);
static cst836u_frame_t cst836u_decode_report(
    const uint8_t report[CST836U_REPORT_BYTES],
    esp_lcd_touch_point_data_t contacts[CST836U_MAX_TOUCH_POINTS]);

/*******************************************************************************
 * Public API functions
 *******************************************************************************/
esp_err_t esp_lcd_touch_new_i2c_cst836u(const esp_lcd_panel_io_handle_t io,
                                        const esp_lcd_touch_config_t* config,
                                        esp_lcd_touch_handle_t* out_touch) {
    if (!io || !config || !out_touch) {
        return ESP_ERR_INVALID_ARG;
    }
    *out_touch = NULL;
    if (config->rst_gpio_num != GPIO_NUM_NC || config->int_gpio_num != GPIO_NUM_NC) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    cst836u_t* dev = calloc(1, sizeof(*dev));
    if (!dev) {
        return ESP_ERR_NO_MEM;
    }

    dev->touch.io = io;
    dev->touch.read_data = esp_lcd_touch_cst836u_read_data;
    dev->touch.get_xy = esp_lcd_touch_cst836u_get_xy;
    dev->touch.get_track_id = esp_lcd_touch_cst836u_get_track_id;
    dev->touch.del = esp_lcd_touch_cst836u_del;
    dev->touch.config = *config;
    dev->touch.data.lock = (portMUX_TYPE)portMUX_INITIALIZER_UNLOCKED;
    dev->primary_id = UINT8_MAX;
    *out_touch = &dev->touch;

    ESP_LOGI(TAG, "I2C polling, up to two contacts");
    return ESP_OK;
}

/*******************************************************************************
 * Private functions
 *******************************************************************************/
static esp_err_t esp_lcd_touch_cst836u_read_data(esp_lcd_touch_handle_t tp) {
    cst836u_t* dev = (cst836u_t*)tp;
    uint8_t report[CST836U_REPORT_BYTES];
    esp_lcd_touch_point_data_t contacts[CST836U_MAX_TOUCH_POINTS];
    esp_err_t ret = cst836u_read_report(tp->io, report);
    cst836u_frame_t frame = {0};
    if (ret == ESP_OK) {
        frame = cst836u_decode_report(report, contacts);
    }
    uint8_t count = frame.count;
    uint32_t now = esp_log_timestamp();

    portENTER_CRITICAL(&tp->data.lock);
    for (uint8_t i = 0; i < frame.count; ++i) {
        dev->last_seen_ms[contacts[i].track_id] = now;
    }

    /* Keep a missing dual contact briefly across an ambiguous report. */
    if (count < CST836U_MAX_TOUCH_POINTS &&
        (tp->data.points == CST836U_MAX_TOUCH_POINTS || frame.irregular)) {
        uint8_t accounted = frame.active | frame.released;
        for (uint8_t i = 0; i < tp->data.points; ++i) {
            esp_lcd_touch_point_data_t previous = tp->data.coords[i];
            uint8_t id = previous.track_id;
            if (!(accounted & (1U << id)) &&
                now - dev->last_seen_ms[id] < CST836U_CONTACT_HOLD_MS) {
                contacts[count++] = previous;
            }
        }
    }

    /* Keep the current LVGL pointer on the same contact if the report reorders it. */
    if (count == CST836U_MAX_TOUCH_POINTS && contacts[1].track_id == dev->primary_id) {
        esp_lcd_touch_point_data_t first = contacts[0];
        contacts[0] = contacts[1];
        contacts[1] = first;
    }
    dev->primary_id = count ? contacts[0].track_id : UINT8_MAX;

    memcpy(tp->data.coords, contacts, count * sizeof(contacts[0]));
    tp->data.points = count;
    portEXIT_CRITICAL(&tp->data.lock);

    if (ret != ESP_OK) {
        if (!dev->logged_error || now - dev->last_error_log_ms >= CST836U_ERROR_LOG_INTERVAL_MS) {
            ESP_LOGW(TAG, "Report read failed: %s", esp_err_to_name(ret));
            dev->last_error_log_ms = now;
            dev->logged_error = true;
        }
    } else if ((frame.irregular || frame.count != count) &&
               (!dev->logged_report ||
                now - dev->last_report_log_ms >= CST836U_ERROR_LOG_INTERVAL_MS)) {
        ESP_LOGI(TAG, "Touch report: raw=%u, decoded=%u, shown=%u", frame.reported, frame.count,
                 count);
        ESP_LOG_BUFFER_HEX_LEVEL(TAG, report, sizeof(report), ESP_LOG_INFO);
        dev->last_report_log_ms = now;
        dev->logged_report = true;
    }
    if (ret == ESP_OK && count == CST836U_MAX_TOUCH_POINTS && !dev->had_two_contacts) {
        ESP_LOGI(TAG, "Contacts=2: ID %u (%u,%u), ID %u (%u,%u)", contacts[0].track_id,
                 contacts[0].x, contacts[0].y, contacts[1].track_id, contacts[1].x, contacts[1].y);
    } else if (ret == ESP_OK && count < CST836U_MAX_TOUCH_POINTS && dev->had_two_contacts) {
        ESP_LOGI(TAG, "Contacts=%u", count);
    }
    dev->had_two_contacts = count == CST836U_MAX_TOUCH_POINTS;

    /* The LVGL port treats an error return as fatal. */
    return ESP_OK;
}

static bool esp_lcd_touch_cst836u_get_xy(esp_lcd_touch_handle_t tp, uint16_t* x, uint16_t* y,
                                         uint16_t* strength, uint8_t* point_num,
                                         uint8_t max_point_num) {
    portENTER_CRITICAL(&tp->data.lock);
    *point_num = tp->data.points < max_point_num ? tp->data.points : max_point_num;
    for (uint8_t i = 0; i < *point_num; ++i) {
        x[i] = tp->data.coords[i].x;
        y[i] = tp->data.coords[i].y;
        if (strength) {
            strength[i] = tp->data.coords[i].strength;
        }
    }
    portEXIT_CRITICAL(&tp->data.lock);
    return *point_num > 0;
}

static esp_err_t esp_lcd_touch_cst836u_get_track_id(esp_lcd_touch_handle_t tp, uint8_t* ids,
                                                    uint8_t point_num) {
    if (point_num > CST836U_MAX_TOUCH_POINTS) {
        return ESP_ERR_INVALID_ARG;
    }
    portENTER_CRITICAL(&tp->data.lock);
    for (uint8_t i = 0; i < point_num; ++i) {
        ids[i] = tp->data.coords[i].track_id;
    }
    portEXIT_CRITICAL(&tp->data.lock);
    return ESP_OK;
}

static esp_err_t esp_lcd_touch_cst836u_del(esp_lcd_touch_handle_t tp) {
    free((cst836u_t*)tp);
    return ESP_OK;
}

static esp_err_t cst836u_read_report(esp_lcd_panel_io_handle_t io,
                                     uint8_t report[CST836U_REPORT_BYTES]) {
    /* Keep a STOP between the register write and each 5-byte read. */
    for (uint8_t offset = 0; offset < CST836U_REPORT_BYTES; offset += CST836U_READ_BYTES) {
        esp_err_t ret = esp_lcd_panel_io_tx_param(io, offset, NULL, 0);
        if (ret != ESP_OK) {
            return ret;
        }
        ret = esp_lcd_panel_io_rx_param(io, -1, report + offset, CST836U_READ_BYTES);
        if (ret != ESP_OK) {
            return ret;
        }
    }
    return ESP_OK;
}

static cst836u_frame_t cst836u_decode_report(
    const uint8_t report[CST836U_REPORT_BYTES],
    esp_lcd_touch_point_data_t contacts[CST836U_MAX_TOUCH_POINTS]) {
    cst836u_frame_t frame = {
        .reported = report[ESP_LCD_TOUCH_CST836U_TOUCH_COUNT_REG] & 0x0F,
    };
    frame.irregular = frame.reported > CST836U_MAX_TOUCH_POINTS;
    uint8_t records =
        frame.reported < CST836U_MAX_REPORT_POINTS ? frame.reported : CST836U_MAX_REPORT_POINTS;

    for (uint8_t i = 0; i < records; ++i) {
        const uint8_t* point =
            report + ESP_LCD_TOUCH_CST836U_FIRST_POINT_REG + i * CST836U_POINT_BYTES;
        uint8_t event = point[0] >> 6;
        uint8_t id = point[2] >> 4;
        if (id >= CST836U_MAX_TOUCH_POINTS || ((frame.active | frame.released) & (1U << id))) {
            frame.irregular = true;
            continue;
        }
        uint8_t bit = 1U << id;
        if (event == 1 || event == 3) {
            frame.released |= bit;
            continue;
        }
        contacts[frame.count++] = (esp_lcd_touch_point_data_t){
            .track_id = id,
            .x = ((point[0] & 0x0F) << 8) | point[1],
            .y = ((point[2] & 0x0F) << 8) | point[3],
            .strength = 1,
        };
        frame.active |= bit;
    }
    return frame;
}
