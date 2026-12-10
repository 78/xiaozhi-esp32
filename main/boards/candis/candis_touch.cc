#include "candis_touch.h"

#include "config.h"

#include <esp_log.h>
#include <esp_lvgl_port.h>
#include <bsp/esp-bsp.h>
#include <algorithm>
#include <atomic>

namespace {
constexpr char kTag[] = "CandisTouch";
// The BSP exposes one standalone controller. Its ISR never retains an LVGL
// device or board object, even if rail/IO cleanup needs a retry.
std::atomic<bool> report_pending{false};

int MirrorCoordinate(uint16_t raw, int extent) {
    return extent - 1 - std::min<int>(raw, extent - 1);
}
}  // namespace

esp_err_t CandisTouch::Initialize(lv_display_t* display) {
    if (!display)
        return ESP_ERR_INVALID_ARG;
    if (!lvgl_port_lock(0))
        return ESP_ERR_TIMEOUT;
    if (indev_ || touch_) {
        lvgl_port_unlock();
        return ESP_ERR_INVALID_STATE;
    }

    // Install the input while the display task cannot start another BSP transfer.
    indev_ = lv_indev_create();
    esp_err_t err = ESP_ERR_NO_MEM;
    if (indev_) {
        const candis_touch_config_t config = {.manage_power = true};
        for (int attempt = 0; attempt < 8; ++attempt) {
            err = candis_touch_new_with_config(&config, &touch_);
            if (err != ESP_ERR_INVALID_STATE)
                break;
            vTaskDelay(1);
        }
        if (err == ESP_OK) {
            lv_indev_set_type(indev_, LV_INDEV_TYPE_POINTER);
            lv_indev_set_driver_data(indev_, this);
            lv_indev_set_display(indev_, display);
            lv_indev_set_read_cb(indev_, ReadCallback);
            report_pending.store(false, std::memory_order_relaxed);
            err = esp_lcd_touch_register_interrupt_callback(touch_, Interrupt);
        }

        if (err != ESP_OK) {
            lv_indev_delete(indev_);
            indev_ = nullptr;
            ReleaseTouch();
        }
    }
    lvgl_port_unlock();
    if (err != ESP_OK)
        ESP_LOGW(kTag, "CST9220 initialization failed: %s", esp_err_to_name(err));
    return err;
}

CandisTouch::~CandisTouch() {
    if (!indev_ && !touch_)
        return;
    lvgl_port_lock(0);
    if (indev_)
        lv_indev_delete(indev_);
    ReleaseTouch();
    lvgl_port_unlock();
}

void CandisTouch::ReleaseTouch() {
    if (!touch_)
        return;
    auto err = bsp_touch_del(touch_);
    touch_ = nullptr;
    // The BSP can consume the handle before it finishes releasing IO/power.
    for (int attempt = 0; err != ESP_OK && attempt < 8; ++attempt) {
        vTaskDelay(1);
        err = bsp_touch_del(nullptr);
    }
    if (err != ESP_OK)
        ESP_LOGW(kTag, "CST9220 cleanup failed: %s", esp_err_to_name(err));
}

void CandisTouch::Interrupt(esp_lcd_touch_handle_t) {
    report_pending.store(true, std::memory_order_relaxed);
    lvgl_port_task_wake(LVGL_PORT_EVENT_TOUCH, nullptr);
}

void CandisTouch::ReadCallback(lv_indev_t* indev, lv_indev_data_t* data) {
    auto* self = static_cast<CandisTouch*>(lv_indev_get_driver_data(indev));
    self->Read();
    data->point = self->last_point_;
    data->state = self->pressed_ ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    // Report the start of a touch once, so the board can treat it as user activity even
    // when the tap itself does not reach the conversation path.
    if (self->pressed_ && !self->activity_reported_) {
        self->activity_reported_ = true;
        if (self->on_activity_) {
            self->on_activity_();
        }
    } else if (!self->pressed_) {
        self->activity_reported_ = false;
    }
}

void CandisTouch::Read() {
    // An idle HYN212 report decodes as zero points too. Consume only an announced
    // report; the periodic input timer also recovers a missed wake or a busy BSP.
    if (!report_pending.exchange(false, std::memory_order_relaxed) && gpio_get_level(TOUCH_INT_PIN))
        return;

    candis_touch_point_t points[2]{};
    uint8_t count = 0;
    const auto err = candis_touch_read(touch_, points, &count);
    if (err == ESP_ERR_INVALID_STATE) {
        report_pending.store(true, std::memory_order_relaxed);
        return;
    }
    if (err == ESP_ERR_NOT_FINISHED)
        return;
    if (err != ESP_OK) {
        if (++failures_ < 3) {
            report_pending.store(true, std::memory_order_relaxed);
        } else {
            ESP_LOGW(kTag, "CST9220 read failed: %s", esp_err_to_name(err));
            if (pressed_)
                lv_indev_wait_release(indev_);
            pressed_ = false;
            failures_ = 0;
        }
        return;
    }

    failures_ = 0;
    if (count) {
        if (count > 1 || (pressed_ && points[0].track_id != track_id_)) {
            lv_indev_wait_release(indev_);
        }
        track_id_ = points[0].track_id;
        last_point_.x = MirrorCoordinate(points[0].x, DISPLAY_WIDTH);
        last_point_.y = MirrorCoordinate(points[0].y, DISPLAY_HEIGHT);
    }
    pressed_ = count != 0;
}
