#include "candis_display.h"

#include "application.h"
#include "board.h"
#include "lvgl_theme.h"
#include "settings.h"

#include <algorithm>
#include <atomic>
#include <cstring>

#include <esp_heap_caps.h>
#include <esp_lcd_panel_ops.h>
#include <esp_log.h>
#include <esp_lvgl_port.h>
#include <esp_psram.h>
#include <bsp/esp-bsp.h>
#include <src/misc/cache/lv_cache.h>

namespace {
constexpr char kTag[] = "CandisDisplay";
// AM214Q480480LK2 drawing: R5.80 mm on a 38.39 mm active width (~73 px).
// At 16 px from an edge the corner cuts about 28 px off each side.
constexpr int kSideInset = 48;
constexpr int kEdgeInset = 16;
constexpr int kTapSlop = 12;
constexpr size_t kPackedPixels = BSP_LCD_H_RES * 32;
std::atomic<int> requested_brightness{-1};

bool CanToggleChat() {
    const auto state = Application::GetInstance().GetDeviceState();
    return state == kDeviceStateIdle || state == kDeviceStateListening ||
           state == kDeviceStateSpeaking;
}
}  // namespace

CandisDisplay::CandisDisplay(esp_lcd_panel_io_handle_t, esp_lcd_panel_handle_t panel, int width,
                             int height)
    // Deleting the BSP panel also releases its IO.
    : LcdDisplay(nullptr, panel, width, height) {
    lvgl_port_cfg_t config = ESP_LVGL_PORT_INIT_CONFIG();
    config.task_priority = 1;
#if CONFIG_SOC_CPU_CORES_NUM > 1
    config.task_affinity = 1;
#endif
    ESP_ERROR_CHECK(lvgl_port_init(&config));
    DisplayLockGuard lock(this);
    if (!lock) {
        return;
    }
#if CONFIG_SPIRAM
    const size_t psram_mb = esp_psram_get_size() / (1024 * 1024);
    if (psram_mb >= 2) {
        lv_image_cache_resize(psram_mb >= 8 ? 2 * 1024 * 1024 : 512 * 1024, true);
    }
#endif

    const size_t bytes = width * height * sizeof(uint16_t);
    const uint32_t caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    frame_ = static_cast<uint16_t*>(heap_caps_aligned_alloc(LV_DRAW_BUF_ALIGN, bytes, caps));
    if (!frame_) {
        ESP_LOGE(kTag, "Framebuffer allocation failed");
        return;
    }
    service_ = lv_timer_create(ServicePanel, LV_DEF_REFR_PERIOD, this);
    if (!service_ || !(display_ = lv_display_create(width, height))) {
        if (service_) {
            lv_timer_delete(service_);
            service_ = nullptr;
        }
        heap_caps_free(frame_);
        frame_ = nullptr;
        ESP_LOGE(kTag, "Display registration failed");
        return;
    }
    packed_ = static_cast<uint16_t*>(heap_caps_malloc(kPackedPixels * sizeof(uint16_t), caps));
    lv_display_set_color_format(display_, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display_, frame_, nullptr, bytes, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_user_data(display_, this);
    lv_display_set_flush_cb(display_, FlushCallback);
    lv_display_add_event_cb(
        display_, [](lv_event_t*) { lvgl_port_task_wake(LVGL_PORT_EVENT_DISPLAY, nullptr); },
        LV_EVENT_REFR_REQUEST, nullptr);
    lv_display_set_default(display_);

#if LV_USE_THEME_DEFAULT
    // Use the LVGL default for XiaoZhi's named theme until a preference is saved.
    if (!current_theme_ || Settings("display").GetString("theme").empty()) {
        current_theme_ =
            LvglThemeManager::GetInstance().GetTheme(LV_THEME_DEFAULT_DARK ? "dark" : "light");
    }
#endif
    if (auto* theme = static_cast<LvglTheme*>(current_theme_)) {
        lv_obj_set_style_bg_color(lv_display_get_screen_active(display_), theme->background_color(),
                                  0);
    }
}

void CandisDisplayTeardown::BeginTeardown() { locked_ = lvgl_port_lock(0); }

CandisDisplayTeardown::~CandisDisplayTeardown() {
    if (locked_)
        lvgl_port_unlock();
}

CandisDisplay::~CandisDisplay() {
    // Either callback can be waiting for the LVGL lock.
    if (preview_timer_)
        esp_timer_stop_blocking(preview_timer_, portMAX_DELAY);
    if (notification_timer_)
        esp_timer_stop_blocking(notification_timer_, portMAX_DELAY);
    BeginTeardown();
    if (service_)
        lv_timer_delete(service_);
    if (display_) {
        lv_timer_pause(lv_display_get_refr_timer(display_));
        lv_display_set_flush_cb(display_, nullptr);
        lv_display_set_user_data(display_, nullptr);
    }
    heap_caps_free(packed_);
    heap_caps_free(frame_);
    // LcdDisplay deletes the bars and screen before LvglDisplay runs.
    // Their children are released recursively by LVGL.
    network_label_ = notification_label_ = status_label_ = nullptr;
    mute_label_ = battery_label_ = low_battery_popup_ = nullptr;
}

void CandisDisplay::SetupUI() {
    DisplayLockGuard lock(this);
    if (!lock || !display_ || setup_ui_called_)
        return;
    LcdDisplay::SetupUI();

    lv_obj_set_style_pad_left(top_bar_, kSideInset, 0);
    lv_obj_set_style_pad_right(top_bar_, kSideInset, 0);
    lv_obj_set_style_pad_top(top_bar_, kEdgeInset, 0);
    lv_obj_set_style_pad_top(status_bar_, kEdgeInset, 0);
    // Reserve space for two status icons on either side of the center label.
    const int center_width = width_ - 2 * (kSideInset + 72);
    lv_obj_set_width(status_label_, center_width);
    lv_obj_set_width(notification_label_, center_width);

    if (bottom_bar_ && chat_message_label_) {
        lv_obj_set_style_pad_left(bottom_bar_, kSideInset, 0);
        lv_obj_set_style_pad_right(bottom_bar_, kSideInset, 0);
        lv_obj_set_style_pad_bottom(bottom_bar_, kEdgeInset, 0);
        lv_obj_set_height(bottom_bar_, LV_SIZE_CONTENT);
        lv_obj_set_width(chat_message_label_, lv_pct(100));
        lv_label_set_long_mode(chat_message_label_, LV_LABEL_LONG_WRAP);
    }
    if (emoji_box_ && emoji_label_) {
        lv_obj_set_style_min_width(emoji_box_, 128, 0);
        lv_obj_set_style_min_height(emoji_box_, 128, 0);
        lv_obj_center(emoji_label_);
        lv_obj_set_style_transform_pivot_x(emoji_label_, lv_pct(50), 0);
        lv_obj_set_style_transform_pivot_y(emoji_label_, lv_pct(50), 0);
        lv_obj_set_style_transform_scale(emoji_label_, LV_SCALE_NONE * 2, 0);
    }

    // Only the passive background and the central emotion accept chat taps.
    for (auto* surface : {container_, emoji_box_}) {
        if (!surface)
            continue;
        lv_obj_add_flag(surface, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(surface, LV_OBJ_FLAG_PRESS_LOCK);
        lv_obj_add_event_cb(surface, HomeTouchEvent, LV_EVENT_PRESSED, this);
        lv_obj_add_event_cb(surface, HomeTouchEvent, LV_EVENT_PRESSING, this);
        lv_obj_add_event_cb(surface, HomeTouchEvent, LV_EVENT_SHORT_CLICKED, this);
    }
}

void CandisDisplay::UpdateStatusBar(bool update_all) {
    LcdDisplay::UpdateStatusBar(update_all);

    // Clear stale indicators when the battery is absent or its charge level is unavailable.
    DisplayLockGuard lock(this);
    if (!lock || !battery_icon_) {
        return;
    }
    int level;
    bool charging, discharging;
    if (Board::GetInstance().GetBatteryLevel(level, charging, discharging)) {
        return;
    }
    lv_label_set_text(battery_label_, "");
    battery_icon_ = nullptr;
    if (low_battery_popup_) {
        lv_obj_add_flag(low_battery_popup_, LV_OBJ_FLAG_HIDDEN);
    }
}

void CandisDisplay::HomeTouchEvent(lv_event_t* event) {
    auto* indev = lv_event_get_indev(event);
    if (!indev || lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER ||
        lv_event_get_target(event) != lv_event_get_current_target(event))
        return;
    auto* self = static_cast<CandisDisplay*>(lv_event_get_user_data(event));
    lv_point_t point;
    lv_indev_get_point(indev, &point);
    if (lv_event_get_code(event) == LV_EVENT_PRESSED) {
        self->press_origin_ = point;
        self->tap_candidate_ = CanToggleChat();
        return;
    }
    const int dx = point.x - self->press_origin_.x;
    const int dy = point.y - self->press_origin_.y;
    if (dx * dx + dy * dy > kTapSlop * kTapSlop)
        self->tap_candidate_ = false;
    if (lv_event_get_code(event) == LV_EVENT_SHORT_CLICKED && self->tap_candidate_ &&
        CanToggleChat()) {
        self->tap_candidate_ = false;
        Application::GetInstance().ToggleChatState();
    }
}

void CandisDisplay::FlushCallback(lv_display_t* display, const lv_area_t* area, uint8_t*) {
    auto* self = static_cast<CandisDisplay*>(lv_display_get_user_data(display));
    if (self->pending_) {
        auto& d = self->dirty_;
        d = {std::min(d.x1, area->x1), std::min(d.y1, area->y1), std::max(d.x2, area->x2),
             std::max(d.y2, area->y2)};
    } else {
        self->dirty_ = *area;
        self->pending_ = true;
    }
    if (lv_display_flush_is_last(display))
        self->Present();
    lv_display_flush_ready(display);
}

void CandisDisplay::Present() {
    // Direct mode retains the entire frame, including pixels added by rounding.
    // Pack small regions for the BSP. Large regions can go straight from PSRAM
    // as a full-width band, with one TE wait for the whole LVGL refresh.
    if (!panel_on_ || !pending_)
        return;
    int left = dirty_.x1 & ~1;
    int right = (dirty_.x2 | 1) + 1;
    const int top = dirty_.y1 & ~1;
    const int bottom = (dirty_.y2 | 1) + 1;
    const int width = right - left;
    const uint16_t* pixels = frame_ + top * width_;
    if (width < width_ && packed_ && static_cast<size_t>(width * (bottom - top)) <= kPackedPixels) {
        for (int y = 0; y < bottom - top; ++y) {
            std::memcpy(packed_ + y * width, pixels + y * width_ + left, width * sizeof(uint16_t));
        }
        pixels = packed_;
    } else {
        left = 0;
        right = width_;
    }
    const auto err = esp_lcd_panel_draw_bitmap(panel_, left, top, right, bottom, pixels);
    if (err == ESP_OK)
        pending_ = false;
}

void CandisDisplay::ServicePanel(lv_timer_t* timer) {
    auto* self = static_cast<CandisDisplay*>(lv_timer_get_user_data(timer));
    if (!self->panel_on_) {
        self->panel_on_ = esp_lcd_panel_disp_on_off(self->panel_, true) == ESP_OK;
        if (!self->panel_on_)
            return;
    }
    const int brightness = requested_brightness.load(std::memory_order_relaxed);
    if (brightness >= 0 && brightness != self->brightness_ &&
        bsp_display_brightness_set(brightness) == ESP_OK)
        self->brightness_ = brightness;
    self->Present();
}

void CandisBacklight::SetBrightnessImpl(uint8_t brightness) {
    // The native fade runs in ESP_TIMER_TASK. Keep BSP lock and DMA waits out of it.
    requested_brightness.store(brightness, std::memory_order_relaxed);
}
