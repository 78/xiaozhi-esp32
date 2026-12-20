#include "st7306_display.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_lvgl_port.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "config.h"
#include "st7306_rgb565.h"

namespace {
constexpr char kTag[] = "St7306Display";
constexpr size_t kRgb565Stride = RLCD_WIDTH * sizeof(uint16_t);
constexpr size_t kRgb565Bytes = kRgb565Stride * RLCD_HEIGHT;

struct InitCommand {
    uint8_t command;
    uint8_t data[10];
    size_t length;
    uint16_t delay_ms;
};

// Match the factory ST7306 initialization, including HPM and inversion off.
// Adapted from OSPTEK esp32s3-st7306-spi-demo, Initial_ST7306(), blob
// fee3aaa5ddf063f58dcd3f5ffe8ce42d6bded6e5, via the Waveshare factory driver.
constexpr InitCommand kInitCommands[] = {
    {0xD6, {0x17, 0x02}, 2, 0},
    {0xD1, {0x01}, 1, 0},
    {0xC0, {0x12, 0x0A}, 2, 0},
    {0xC1, {0x73, 0x3E, 0x3C, 0x3C}, 4, 0},
    {0xC2, {0x00, 0x21, 0x23, 0x23}, 4, 0},
    {0xC4, {0x32, 0x5C, 0x5A, 0x5A}, 4, 0},
    {0xC5, {0x32, 0x35, 0x37, 0x37}, 4, 0},
    {0xD8, {0xA6, 0xE9}, 2, 0},
    {0xB2, {0x12}, 1, 0},
    {0xB3, {0xE5, 0xF6, 0x17, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x71}, 10, 0},
    {0xB4, {0x05, 0x46, 0x77, 0x77, 0x77, 0x77, 0x76, 0x45}, 8, 0},
    {0x62, {0x32, 0x03, 0x1F}, 3, 0},
    {0xB7, {0x13}, 1, 0},
    {0xB0, {0x64}, 1, 0},
    {0x11, {}, 0, 120},
    {0xC9, {0x00}, 1, 0},
    {0x36, {0x48}, 1, 0},
    {0x3A, {0x11}, 1, 0},
    {0xB9, {0x20}, 1, 0},
    {0xB8, {0x29}, 1, 0},
    {0x2A, {0x05, 0x36}, 2, 0},
    {0x2B, {0x00, 0xC7}, 2, 0},
    {0x35, {0x00}, 1, 0},
    {0xD0, {0xFF}, 1, 0},
    {0x38, {}, 0, 0},
    {0x29, {}, 0, 0},
    {0x20, {}, 0, 0},
    {0xBB, {0x4F}, 1, 0},
};
}  // namespace

St7306Display::St7306Display() : LcdDisplay(nullptr, nullptr, RLCD_WIDTH, RLCD_HEIGHT) {
    spi_bus_config_t bus = {};
    bus.sclk_io_num = RLCD_SCK_PIN;
    bus.mosi_io_num = RLCD_MOSI_PIN;
    bus.miso_io_num = GPIO_NUM_NC;
    bus.quadwp_io_num = GPIO_NUM_NC;
    bus.quadhd_io_num = GPIO_NUM_NC;
    bus.max_transfer_sz = ST7306_RGB565_FRAME_BYTES;
    ESP_ERROR_CHECK(spi_bus_initialize(ESP32_LCD_HOST, &bus, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_spi_config_t io = {};
    io.cs_gpio_num = RLCD_CS_PIN;
    io.dc_gpio_num = RLCD_DC_PIN;
    io.spi_mode = 0;
    io.pclk_hz = 40 * 1000 * 1000;
    io.trans_queue_depth = 10;
    io.lcd_cmd_bits = 8;
    io.lcd_param_bits = 8;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(static_cast<esp_lcd_spi_bus_handle_t>(ESP32_LCD_HOST),
                                             &io, &panel_io_));
    InitializePanel();

    rgb565_buffer_ =
        static_cast<uint8_t*>(heap_caps_malloc(kRgb565Bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    native_buffer_ = static_cast<uint8_t*>(
        heap_caps_malloc(ST7306_RGB565_FRAME_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
    ESP_ERROR_CHECK(rgb565_buffer_ && native_buffer_ ? ESP_OK : ESP_ERR_NO_MEM);

    lv_init();
    lvgl_port_cfg_t port = ESP_LVGL_PORT_INIT_CONFIG();
    port.task_priority = 2;
    port.timer_period_ms = 50;
    ESP_ERROR_CHECK(lvgl_port_init(&port));
    ESP_ERROR_CHECK(lvgl_port_lock(0) ? ESP_OK : ESP_ERR_TIMEOUT);

    display_ = lv_display_create(RLCD_WIDTH, RLCD_HEIGHT);
    ESP_ERROR_CHECK(display_ ? ESP_OK : ESP_ERR_NO_MEM);
    lv_display_set_color_format(display_, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers_with_stride(display_, rgb565_buffer_, nullptr, kRgb565Bytes,
                                       kRgb565Stride, LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_user_data(display_, this);
    lv_display_set_flush_cb(display_, Flush);
    esp_lcd_panel_io_callbacks_t callbacks = {};
    callbacks.on_color_trans_done = FlushDone;
    ESP_ERROR_CHECK(esp_lcd_panel_io_register_event_callbacks(panel_io_, &callbacks, display_));

    lvgl_port_unlock();
    ESP_LOGI(kTag, "ST7306 initialized: 400x300, black/white/red, SPI 40 MHz");
    // Application::Initialize() creates the standard UI after board initialization.
}

void St7306Display::SetupUI() {
    DisplayLockGuard lock(this);
    if (!lock) {
        return;
    }
    LcdDisplay::SetupUI();
    lv_obj_set_style_text_color(status_label_, lv_color_hex(0xFF0000), 0);
}

void St7306Display::SetTheme(Theme* theme) {
    DisplayLockGuard lock(this);
    if (!lock) {
        return;
    }
    LcdDisplay::SetTheme(theme);
    // Keep the status accent when assets reload or the user switches themes.
    lv_obj_set_style_text_color(status_label_, lv_color_hex(0xFF0000), 0);
}

void St7306Display::InitializePanel() {
    gpio_config_t reset = {};
    reset.pin_bit_mask = 1ULL << RLCD_RST_PIN;
    reset.mode = GPIO_MODE_OUTPUT;
    ESP_ERROR_CHECK(gpio_config(&reset));
    ESP_ERROR_CHECK(gpio_set_level(RLCD_RST_PIN, 1));
    vTaskDelay(pdMS_TO_TICKS(10));
    ESP_ERROR_CHECK(gpio_set_level(RLCD_RST_PIN, 0));
    vTaskDelay(pdMS_TO_TICKS(10));
    ESP_ERROR_CHECK(gpio_set_level(RLCD_RST_PIN, 1));
    vTaskDelay(pdMS_TO_TICKS(10));

    for (const auto& command : kInitCommands) {
        ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(
            panel_io_, command.command, command.length ? command.data : nullptr, command.length));
        if (command.delay_ms) {
            vTaskDelay(pdMS_TO_TICKS(command.delay_ms));
        }
    }
}

void St7306Display::Flush(lv_display_t* display, const lv_area_t* area, uint8_t* pixels) {
    auto* self = static_cast<St7306Display*>(lv_display_get_user_data(display));
    if (area->x1 != 0 || area->y1 != 0 || area->x2 != RLCD_WIDTH - 1 ||
        area->y2 != RLCD_HEIGHT - 1 ||
        !st7306_rgb565_pack(pixels, kRgb565Bytes, kRgb565Stride, self->native_buffer_,
                            ST7306_RGB565_FRAME_BYTES, false)) {
        ESP_LOGE(kTag, "Expected one full 400x300 RGB565 frame");
        lv_display_flush_ready(display);
        return;
    }

    // Keep display orientation aligned with the factory touch coordinates.
    st7306_mirror_native_y(self->native_buffer_);
    const uint8_t columns[] = {0x05, 0x36};
    const uint8_t rows[] = {0x00, 0xC7};
    esp_err_t result = esp_lcd_panel_io_tx_param(self->panel_io_, 0x2A, columns, sizeof(columns));
    if (result == ESP_OK) {
        result = esp_lcd_panel_io_tx_param(self->panel_io_, 0x2B, rows, sizeof(rows));
    }
    if (result == ESP_OK) {
        // A single DMA buffer remains owned by SPI until FlushDone acknowledges it.
        result = esp_lcd_panel_io_tx_color(self->panel_io_, 0x2C, self->native_buffer_,
                                           ST7306_RGB565_FRAME_BYTES);
    }
    if (result != ESP_OK) {
        ESP_LOGE(kTag, "Display flush failed: %s", esp_err_to_name(result));
        lv_display_flush_ready(display);
    }
}

bool St7306Display::FlushDone(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t* event,
                              void* context) {
    (void)io;
    (void)event;
    lv_display_flush_ready(static_cast<lv_display_t*>(context));
    return false;
}
