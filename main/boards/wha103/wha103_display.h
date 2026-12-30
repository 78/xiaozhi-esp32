#pragma once

#include "board.h"
#include "display/oled_display.h"

#include <cstdio>

class Wha103OledDisplay : public OledDisplay {
public:
    using OledDisplay::OledDisplay;

    void SetupUI() override {
        OledDisplay::SetupUI();
        DisplayLockGuard lock(this);
        percentage_label_ = nullptr;
        shown_level_ = -2;
        if (battery_label_ == nullptr || status_label_ == nullptr) {
            return;
        }
        lv_obj_t* right_icons = lv_obj_get_parent(battery_label_);
        percentage_label_ = lv_label_create(right_icons);
        lv_label_set_text(percentage_label_, "--%");
        // Insert immediately before battery_label_ so mute_label_ remains leftmost.
        lv_obj_move_to_index(percentage_label_, lv_obj_get_index(battery_label_));
        lv_obj_set_style_pad_column(right_icons, 2, 0);

        // Reserve the right side for 100% plus the icon; keep long status text scrollable.
        lv_obj_set_width(status_label_, width_ - 16 - 60);
        lv_obj_align(status_label_, LV_ALIGN_LEFT_MID, 16, 0);
    }

    void UpdateStatusBar(bool update_all = false) override {
        OledDisplay::UpdateStatusBar(update_all);
        int level = -1;
        bool charging = false, discharging = false;
        if (!Board::GetInstance().GetBatteryLevel(level, charging, discharging)) {
            level = -1;
        }
        DisplayLockGuard lock(this);
        if (percentage_label_ == nullptr || (!update_all && level == shown_level_)) {
            return;
        }
        char text[16];
        if (level < 0) {
            lv_label_set_text(battery_label_, "");
            battery_icon_ = nullptr;
            snprintf(text, sizeof(text), "--%%");
        } else {
            snprintf(text, sizeof(text), "%d%%", level);
        }
        lv_label_set_text(percentage_label_, text);
        shown_level_ = level;
    }

private:
    lv_obj_t* percentage_label_ = nullptr;
    int shown_level_ = -2;
};
