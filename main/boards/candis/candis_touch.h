#pragma once

#include <esp_lcd_touch.h>
#include <lvgl.h>

#include <functional>

class CandisTouch {
public:
    using ActivityCallback = std::function<void()>;

    esp_err_t Initialize(lv_display_t* display);
    ~CandisTouch();

    // Called from the LVGL input read, on every transition into a pressed report. The board
    // uses it to count a touch as user activity.
    void OnActivity(ActivityCallback callback) { on_activity_ = std::move(callback); }

private:
    static void Interrupt(esp_lcd_touch_handle_t touch);
    static void ReadCallback(lv_indev_t* indev, lv_indev_data_t* data);
    void Read();
    void ReleaseTouch();

    esp_lcd_touch_handle_t touch_ = nullptr;
    lv_indev_t* indev_ = nullptr;
    lv_point_t last_point_{};
    uint8_t track_id_ = 0;
    bool pressed_ = false;
    bool activity_reported_ = false;
    unsigned failures_ = 0;
    ActivityCallback on_activity_;
};
