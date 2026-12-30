#pragma once

#include "lcd_display.h"

class St7306Display : public LcdDisplay {
private:
    uint8_t* rgb565_buffer_ = nullptr;
    uint8_t* native_buffer_ = nullptr;

    void InitializePanel();
    static void Flush(lv_display_t* display, const lv_area_t* area, uint8_t* pixels);
    static bool FlushDone(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t* event,
                          void* context);

public:
    St7306Display();
    void SetupUI() override;
    void SetTheme(Theme* theme) override;
};
