#include <driver/i2c_master.h>
#include <driver/spi_common.h>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_lcd_panel_io.h>
#include <esp_log.h>

#include "../esp32-s3-rlcd-4.2/custom_lcd_display.h"
#include "application.h"
#include "button.h"
#include "codecs/box_audio_codec.h"
#include "config.h"
#include "esp_lcd_touch_cst836u.h"
#include "esp_lvgl_port.h"
#include "lvgl.h"
#include "mcp_server.h"
#include "wifi_board.h"

namespace {
constexpr char kTag[] = "WaveshareS3TouchRlcd42b";
}

class WaveshareS3TouchRlcd42b : public WifiBoard {
private:
    i2c_master_bus_handle_t i2c_bus_ = nullptr;
    Button boot_button_;
    CustomLcdDisplay* display_ = nullptr;

    void InitializeI2c() {
        i2c_master_bus_config_t config = {};
        config.i2c_port = ESP32_I2C_HOST;
        config.sda_io_num = AUDIO_CODEC_I2C_SDA_PIN;
        config.scl_io_num = AUDIO_CODEC_I2C_SCL_PIN;
        config.clk_source = I2C_CLK_SRC_DEFAULT;
        config.glitch_ignore_cnt = 7;
        config.flags.enable_internal_pullup = true;
        ESP_ERROR_CHECK(i2c_new_master_bus(&config, &i2c_bus_));
    }

    void InitializeButtons() {
        boot_button_.OnClick([this]() {
            Application::GetInstance().Schedule([this]() {
                auto& app = Application::GetInstance();
                if (app.GetDeviceState() == kDeviceStateStarting) {
                    EnterWifiConfigMode();
                    return;
                }
                app.ToggleChatState();
            });
        });

#if CONFIG_USE_DEVICE_AEC
        boot_button_.OnDoubleClick([]() {
            Application::GetInstance().Schedule([]() {
                auto& app = Application::GetInstance();
                if (app.GetDeviceState() == kDeviceStateIdle) {
                    app.SetAecMode(app.GetAecMode() == kAecOff ? kAecOnDeviceSide : kAecOff);
                }
            });
        });
#endif
    }

    void InitializeTools() {
        McpServer::GetInstance().AddTool(
            "self.disp.network", "重新配网", PropertyList(),
            [this](const PropertyList&) -> ReturnValue {
                Application::GetInstance().Schedule([this]() { EnterWifiConfigMode(); });
                return true;
            });
    }

    void InitializeDisplay() {
        spi_display_config_t config = {};
        config.mosi = RLCD_MOSI_PIN;
        config.scl = RLCD_SCK_PIN;
        config.dc = RLCD_DC_PIN;
        config.cs = RLCD_CS_PIN;
        config.rst = RLCD_RST_PIN;
        display_ = new CustomLcdDisplay(nullptr, nullptr, RLCD_WIDTH, RLCD_HEIGHT, DISPLAY_OFFSET_X,
                                        DISPLAY_OFFSET_Y, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y,
                                        DISPLAY_SWAP_XY, config);
    }

    static void ProcessTouchCoordinates(esp_lcd_touch_handle_t touch, uint16_t* x, uint16_t* y,
                                        uint16_t* strength, uint8_t* point_count,
                                        uint8_t capacity) {
        (void)touch;
        (void)strength;
        const uint8_t count = *point_count < capacity ? *point_count : capacity;
        for (uint8_t i = 0; i < count; ++i) {
            int32_t tx = x[i];
            int32_t ty = y[i];
            // Match the factory BSP's lower-left coordinate correction.
            if (tx < 140 && ty > 200) {
                const int32_t dx = 140 - tx;
                const int32_t dy = ty - 200;
                ty += (dx * dy * 60) / (140 * 95);
            }
            if (tx >= RLCD_WIDTH) {
                tx = RLCD_WIDTH - 1;
            }
            if (ty >= RLCD_HEIGHT) {
                ty = RLCD_HEIGHT - 1;
            }
            x[i] = tx;
            y[i] = ty;
        }
    }

    void InitializeTouch() {
        esp_lcd_panel_io_i2c_config_t io_config = ESP_LCD_TOUCH_IO_I2C_CST836U_CONFIG();
        io_config.scl_speed_hz = DISPLAY_TOUCH_I2C_SPEED_HZ;
        ESP_ERROR_CHECK(i2c_master_probe(i2c_bus_, io_config.dev_addr, 15));
        esp_lcd_panel_io_handle_t touch_io = nullptr;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(i2c_bus_, &io_config, &touch_io));

        esp_lcd_touch_config_t config = {};
        config.x_max = RLCD_WIDTH;
        config.y_max = RLCD_HEIGHT;
        config.rst_gpio_num = DISPLAY_TOUCH_RST_PIN;
        config.int_gpio_num = DISPLAY_TOUCH_INT_PIN;
        config.process_coordinates = ProcessTouchCoordinates;
        esp_lcd_touch_handle_t touch = nullptr;
        const esp_err_t result = esp_lcd_touch_new_i2c_cst836u(touch_io, &config, &touch);
        if (result != ESP_OK) {
            esp_lcd_panel_io_del(touch_io);
            ESP_ERROR_CHECK(result);
        }

        ESP_ERROR_CHECK(lvgl_port_lock(0) ? ESP_OK : ESP_ERR_TIMEOUT);
        lvgl_port_touch_cfg_t port_config = {};
        port_config.disp = lv_display_get_default();
        port_config.handle = touch;
        lv_indev_t* input = lvgl_port_add_touch(&port_config);
        lvgl_port_unlock();
        ESP_ERROR_CHECK(input != nullptr ? ESP_OK : ESP_ERR_NO_MEM);
        ESP_LOGI(kTag, "CST836U touch initialized at 0x15 (polling mode)");
    }

    uint16_t BatteryGetVoltage() {
        static bool initialized = false;
        static adc_oneshot_unit_handle_t adc_handle;
        static adc_cali_handle_t cali_handle = nullptr;
        if (!initialized) {
            adc_oneshot_unit_init_cfg_t config = {};
            config.unit_id = ADC_UNIT_1;
            adc_oneshot_new_unit(&config, &adc_handle);

            adc_oneshot_chan_cfg_t channel_config = {};
            channel_config.atten = ADC_ATTEN_DB_12;
            channel_config.bitwidth = ADC_BITWIDTH_12;
            adc_oneshot_config_channel(adc_handle, ADC_CHANNEL_3, &channel_config);

            adc_cali_curve_fitting_config_t calibration = {};
            calibration.unit_id = ADC_UNIT_1;
            calibration.atten = ADC_ATTEN_DB_12;
            calibration.bitwidth = ADC_BITWIDTH_12;
            if (adc_cali_create_scheme_curve_fitting(&calibration, &cali_handle) == ESP_OK) {
                initialized = true;
            }
        }
        if (initialized) {
            int raw_value = 0;
            int voltage = 0;
            adc_oneshot_read(adc_handle, ADC_CHANNEL_3, &raw_value);
            adc_cali_raw_to_voltage(cali_handle, raw_value, &voltage);
            return static_cast<uint16_t>(voltage * 3);
        }
        return 0;
    }

    uint8_t BatteryGetPercent() {
        int voltage = 0;
        for (uint8_t i = 0; i < 10; ++i) {
            voltage += BatteryGetVoltage();
        }
        voltage /= 10;
        int percent = (-voltage * voltage + 9016 * voltage - 19189000) / 10000;
        percent = percent > 100 ? 100 : percent < 0 ? 0 : percent;
        return static_cast<uint8_t>(percent);
    }

public:
    WaveshareS3TouchRlcd42b() : boot_button_(BOOT_BUTTON_GPIO) {
        InitializeI2c();
        InitializeButtons();
        InitializeTools();
        InitializeDisplay();
        InitializeTouch();
    }

    AudioCodec* GetAudioCodec() override {
        static BoxAudioCodec codec(i2c_bus_, AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
                                   AUDIO_I2S_GPIO_MCLK, AUDIO_I2S_GPIO_BCLK, AUDIO_I2S_GPIO_WS,
                                   AUDIO_I2S_GPIO_DOUT, AUDIO_I2S_GPIO_DIN, AUDIO_CODEC_PA_PIN,
                                   AUDIO_CODEC_ES8311_ADDR, AUDIO_CODEC_ES7210_ADDR,
                                   AUDIO_INPUT_REFERENCE);
        return &codec;
    }

    Display* GetDisplay() override { return display_; }

    bool GetBatteryLevel(int& level, bool& charging, bool& discharging) override {
        charging = false;
        discharging = true;
        level = BatteryGetPercent();
        return true;
    }
};

DECLARE_BOARD(WaveshareS3TouchRlcd42b);
