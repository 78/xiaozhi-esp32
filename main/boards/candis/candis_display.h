#pragma once

#include "backlight.h"
#include "display/lcd_display.h"

// Keep the port locked through both native UI base destructors.
class CandisDisplayTeardown {
protected:
    void BeginTeardown();
    ~CandisDisplayTeardown();

private:
    bool locked_ = false;
};

class CandisDisplay : private CandisDisplayTeardown, public LcdDisplay {
public:
    CandisDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel, int width,
                  int height);
    ~CandisDisplay() override;
    lv_display_t* lv_display() const { return display_; }
    void SetupUI() override;
    void UpdateStatusBar(bool update_all = false) override;

private:
    static void FlushCallback(lv_display_t* display, const lv_area_t* area, uint8_t* pixels);
    static void ServicePanel(lv_timer_t* timer);
    static void HomeTouchEvent(lv_event_t* event);
    void Present();

    uint16_t* frame_ = nullptr;
    uint16_t* packed_ = nullptr;
    lv_area_t dirty_{};
    bool pending_ = false;
    bool panel_on_ = false;
    int brightness_ = -1;
    lv_timer_t* service_ = nullptr;
    lv_point_t press_origin_{};
    bool tap_candidate_ = false;
};

class CandisBacklight : public Backlight {
protected:
    void SetBrightnessImpl(uint8_t brightness) override;
};
