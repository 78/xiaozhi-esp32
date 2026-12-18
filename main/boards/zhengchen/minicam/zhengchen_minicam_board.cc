#include "wifi_board.h"
#include "audio/codecs/es8388_audio_codec.h"
#include "display/lcd_display.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "esp32_camera.h"
#include "assets/lang_config.h"
#include "led/single_led.h"
#include "zhengchen_minicam_lcd_display.h"
#include "mcp_server.h"

#include <esp_log.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_lcd_panel_ops.h>
#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <driver/spi_common.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>
#include <string>

#define TAG "ZhengchenMinicam"

void InitializeMCPController();

class ZhengchenMinicamBoard : public WifiBoard {
private:
    i2c_master_bus_handle_t i2c_bus_ = nullptr;
    Button boot_button_;
    Display* display_ = nullptr;
    ZhengchenMinicamLcdDisplay* minicam_display_ = nullptr;
    Esp32Camera* camera_ = nullptr;
    adc_oneshot_unit_handle_t adc_handle_ = nullptr;
    adc_cali_handle_t adc_cali_handle_ = nullptr;
    TaskHandle_t adc_task_handle_ = nullptr;
    TaskHandle_t volume_key_task_handle_ = nullptr;
    SemaphoreHandle_t adc_mutex_ = nullptr;
    static constexpr size_t kBatteryAverageWindowSize = 8;
    int battery_samples_mv_[kBatteryAverageWindowSize] = {0};
    int battery_ref_samples_mv_[kBatteryAverageWindowSize] = {0};
    size_t battery_sample_count_ = 0;
    size_t battery_sample_index_ = 0;
    int battery_percent_ = 100;
    bool is_charging_ = false;
    int last_reported_battery_percent_ = -1;
    bool last_reported_is_charging_ = false;
    enum class AdcVolumeKeyState : uint8_t {
        None,
        VolumeDown,
        VolumeUp,
    };
    AdcVolumeKeyState volume_key_state_ = AdcVolumeKeyState::None;
    AdcVolumeKeyState volume_key_candidate_state_ = AdcVolumeKeyState::None;
    uint8_t volume_key_stable_count_ = 0;

    void InitializeStateOutput() {
        gpio_config_t io_conf = {};
        io_conf.pin_bit_mask = (1ULL << STATE_OUTPUT_GPIO);
        io_conf.mode = GPIO_MODE_OUTPUT;
        io_conf.pull_up_en = GPIO_PULLUP_DISABLE;
        io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
        io_conf.intr_type = GPIO_INTR_DISABLE;
        ESP_ERROR_CHECK(gpio_config(&io_conf));
        gpio_set_level(STATE_OUTPUT_GPIO, 1);
    }

    void InitializeI2c() {
        i2c_master_bus_config_t i2c_bus_cfg = {
            .i2c_port = ES8388_I2C_PORT,
            .sda_io_num = AUDIO_CODEC_I2C_SDA_PIN,
            .scl_io_num = AUDIO_CODEC_I2C_SCL_PIN,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .intr_priority = 0,
            .trans_queue_depth = 0,
            .flags = {
                .enable_internal_pullup = 1,
            },
        };
        ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_cfg, &i2c_bus_));
    }

    void UpdateStateOutput() {
        const auto state = Application::GetInstance().GetDeviceState();
        const int level = (state == kDeviceStateListening || state == kDeviceStateSpeaking) ? 0 : 1;
        gpio_set_level(STATE_OUTPUT_GPIO, level);
    }

    ZhengchenMinicamLcdDisplay* GetMinicamDisplay() {
        return minicam_display_;
    }

    void ToggleSettingsMenu() {
        auto* minicam_display = GetMinicamDisplay();
        if (minicam_display == nullptr) {
            return;
        }
        if (minicam_display->IsSettingsMenuVisible()) {
            minicam_display->HideSettingsMenu();
            minicam_display->ShowNotification("关闭设置");
        } else {
            minicam_display->ShowSettingsMenu();
            minicam_display->ShowNotification("设置菜单");
        }
    }

    void AdjustVolume(int delta) {
        auto* codec = GetAudioCodec();
        if (codec == nullptr) {
            return;
        }

        int volume = codec->output_volume() + delta;
        if (volume < 0) {
            volume = 0;
        }
        if (volume > 100) {
            volume = 100;
        }

        codec->SetOutputVolume(volume);
        GetDisplay()->ShowNotification(std::to_string(volume / 10));
    }

    void ToggleAec() {
        auto& app = Application::GetInstance();
        app.SetAecMode(app.GetAecMode() == kAecOff ? kAecOnDeviceSide : kAecOff);
    }

    void ToggleOrientation() {
        auto* minicam_display = GetMinicamDisplay();
        if (minicam_display == nullptr) {
            return;
        }
        minicam_display->ToggleOrientation();
        minicam_display->ShowNotification(minicam_display->IsLandscape() ? "横屏" : "竖屏");
    }

    void HandleAdcVolumeKey(int voltage_mv) {
        AdcVolumeKeyState new_state = AdcVolumeKeyState::None;
        if (voltage_mv >= VOLUME_DOWN_KEY_MIN_MV && voltage_mv <= VOLUME_DOWN_KEY_MAX_MV) {
            new_state = AdcVolumeKeyState::VolumeDown;
        } else if (voltage_mv >= VOLUME_UP_KEY_MIN_MV && voltage_mv <= VOLUME_UP_KEY_MAX_MV) {
            new_state = AdcVolumeKeyState::VolumeUp;
        }

        if (new_state != volume_key_candidate_state_) {
            volume_key_candidate_state_ = new_state;
            volume_key_stable_count_ = 1;
            return;
        }

        if (volume_key_stable_count_ < 3) {
            ++volume_key_stable_count_;
            return;
        }

        if (new_state == volume_key_state_) {
            return;
        }

        auto* minicam_display = GetMinicamDisplay();
        switch (new_state) {
        case AdcVolumeKeyState::VolumeDown:
            if (minicam_display != nullptr && minicam_display->IsSettingsMenuVisible()) {
                minicam_display->SelectNextMenuItem();
            } else {
                AdjustVolume(-10);
            }
            break;
        case AdcVolumeKeyState::VolumeUp:
            if (minicam_display != nullptr && minicam_display->IsSettingsMenuVisible()) {
                minicam_display->SelectPreviousMenuItem();
            } else {
                AdjustVolume(10);
            }
            break;
        case AdcVolumeKeyState::None:
            break;
        }

        volume_key_state_ = new_state;
    }

    void UpdateBatteryState(int battery_raw, int battery_voltage, int ref_raw, int ref_voltage) {
        battery_samples_mv_[battery_sample_index_] = battery_voltage;
        battery_ref_samples_mv_[battery_sample_index_] = ref_voltage;
        battery_sample_index_ = (battery_sample_index_ + 1) % kBatteryAverageWindowSize;
        if (battery_sample_count_ < kBatteryAverageWindowSize) {
            ++battery_sample_count_;
        }

        int battery_voltage_sum = 0;
        int ref_voltage_sum = 0;
        for (size_t i = 0; i < battery_sample_count_; ++i) {
            battery_voltage_sum += battery_samples_mv_[i];
            ref_voltage_sum += battery_ref_samples_mv_[i];
        }
        battery_voltage = battery_voltage_sum / static_cast<int>(battery_sample_count_);
        ref_voltage = ref_voltage_sum / static_cast<int>(battery_sample_count_);

        is_charging_ = ref_raw > 2300;

        float battery_voltage_v = 0.0f;
        if (is_charging_) {
            battery_voltage_v = static_cast<float>(battery_voltage) * 2.0f / 1000.0f;
        } else {
            if (ref_voltage <= 0) {
                return;
            }
            battery_voltage_v = static_cast<float>(battery_voltage) * static_cast<float>(BATTERY_REF_VOLTAGE_MV) * 2.0f /
                (static_cast<float>(ref_voltage) * 1000.0f);
        }

        int percent = static_cast<int>(((battery_voltage_v - 3.4f) * 100.0f / 0.8f) + 0.5f);
        if (percent < 0) {
            percent = 0;
        }
        if (percent > 100) {
            percent = 100;
        }
        battery_percent_ = percent;

        if (display_ != nullptr && (battery_percent_ != last_reported_battery_percent_ ||
                                    is_charging_ != last_reported_is_charging_)) {
            last_reported_battery_percent_ = battery_percent_;
            last_reported_is_charging_ = is_charging_;
            Application::GetInstance().Schedule([this]() {
                if (display_ != nullptr) {
                    display_->UpdateStatusBar(true);
                }
            });
        }
    }

    static void adc_read_task(void* arg) {
        auto* self = static_cast<ZhengchenMinicamBoard*>(arg);
        int battery_raw = 0;
        int battery_voltage = 0;
        int ref_raw = 0;
        int ref_voltage = 0;

        while (true) {
            self->UpdateStateOutput();
            bool battery_ok = false;
            bool ref_ok = false;
            if (xSemaphoreTake(self->adc_mutex_, portMAX_DELAY) == pdTRUE) {
                battery_ok = adc_oneshot_read(self->adc_handle_, BATTERY_ADC_CHANNEL, &battery_raw) == ESP_OK;
                ref_ok = adc_oneshot_read(self->adc_handle_, BATTERY_REF_ADC_CHANNEL, &ref_raw) == ESP_OK;
                xSemaphoreGive(self->adc_mutex_);
            }

            if (self->adc_cali_handle_ != nullptr && battery_ok && ref_ok) {
                if (adc_cali_raw_to_voltage(self->adc_cali_handle_, battery_raw, &battery_voltage) == ESP_OK &&
                    adc_cali_raw_to_voltage(self->adc_cali_handle_, ref_raw, &ref_voltage) == ESP_OK) {
                    self->UpdateBatteryState(battery_raw, battery_voltage, ref_raw, ref_voltage);
                }
            }
            vTaskDelay(pdMS_TO_TICKS(30));
        }
    }

    static void volume_key_task(void* arg) {
        auto* self = static_cast<ZhengchenMinicamBoard*>(arg);
        int volume_key_raw = 0;
        int volume_key_voltage = 0;

        while (true) {
            bool read_ok = false;
            if (xSemaphoreTake(self->adc_mutex_, portMAX_DELAY) == pdTRUE) {
                read_ok = adc_oneshot_read(self->adc_handle_, VOLUME_KEY_ADC_CHANNEL, &volume_key_raw) == ESP_OK;
                xSemaphoreGive(self->adc_mutex_);
            }

            if (self->adc_cali_handle_ != nullptr && read_ok &&
                adc_cali_raw_to_voltage(self->adc_cali_handle_, volume_key_raw, &volume_key_voltage) == ESP_OK) {
                self->HandleAdcVolumeKey(volume_key_voltage);
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }

    void InitializeADC() {
        adc_oneshot_unit_init_cfg_t init_config = {
            .unit_id = ADC_UNIT_1,
            .ulp_mode = ADC_ULP_MODE_DISABLE,
        };
        ESP_ERROR_CHECK(adc_oneshot_new_unit(&init_config, &adc_handle_));

        adc_oneshot_chan_cfg_t config = {
            .atten = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_DEFAULT,
        };
        ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_handle_, BATTERY_ADC_CHANNEL, &config));
        ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_handle_, BATTERY_REF_ADC_CHANNEL, &config));
        ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_handle_, VOLUME_KEY_ADC_CHANNEL, &config));

        adc_cali_curve_fitting_config_t cali_config = {
            .unit_id = ADC_UNIT_1,
            .atten = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_DEFAULT,
        };
        if (adc_cali_create_scheme_curve_fitting(&cali_config, &adc_cali_handle_) != ESP_OK) {
            ESP_LOGW(TAG, "ADC curve fitting calibration not available");
            adc_cali_handle_ = nullptr;
        }

        adc_mutex_ = xSemaphoreCreateMutex();
        assert(adc_mutex_ != nullptr);

        xTaskCreate(adc_read_task, "adc_read", 4096, this, 5, &adc_task_handle_);
        xTaskCreatePinnedToCore(volume_key_task, "volume_key", 4096, this, 6, &volume_key_task_handle_, 1);
        ESP_LOGI(TAG, "ADC monitoring started (battery IO3/IO4, volume key IO9)");
    }

    void InitializeSpi() {
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = DISPLAY_MOSI_PIN;
        buscfg.miso_io_num = GPIO_NUM_NC;
        buscfg.sclk_io_num = DISPLAY_SCLK_PIN;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &buscfg, SPI_DMA_CH_AUTO));
    }

    void InitializeSt7789Display() {
        esp_lcd_panel_io_handle_t panel_io = nullptr;
        esp_lcd_panel_handle_t panel = nullptr;

        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = DISPLAY_CS_PIN;
        io_config.dc_gpio_num = DISPLAY_DC_PIN;
        io_config.spi_mode = DISPLAY_SPI_MODE;
        io_config.pclk_hz = 40 * 1000 * 1000;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;
        if (esp_lcd_new_panel_io_spi(SPI3_HOST, &io_config, &panel_io) != ESP_OK) {
            ESP_LOGE(TAG, "Failed to create panel IO, falling back to NoDisplay");
            display_ = new NoDisplay();
            return;
        }

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = DISPLAY_RST_PIN;
        panel_config.rgb_ele_order = DISPLAY_RGB_ORDER;
        panel_config.bits_per_pixel = 16;
        if (esp_lcd_new_panel_st7789(panel_io, &panel_config, &panel) != ESP_OK) {
            ESP_LOGE(TAG, "Failed to create ST7789 panel, falling back to NoDisplay");
            display_ = new NoDisplay();
            return;
        }

        ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
        ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
        esp_lcd_panel_invert_color(panel, DISPLAY_INVERT_COLOR);
        esp_lcd_panel_swap_xy(panel, DISPLAY_SWAP_XY);
        esp_lcd_panel_mirror(panel, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y);
        esp_lcd_panel_disp_on_off(panel, true);

        minicam_display_ = new ZhengchenMinicamLcdDisplay(panel_io, panel, DISPLAY_WIDTH, DISPLAY_HEIGHT,
                                                          DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y, DISPLAY_MIRROR_X,
                                                          DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY);
        display_ = minicam_display_;
    }

    void InitializeButtons() {
        boot_button_.OnClick([this]() {
            auto* minicam_display = GetMinicamDisplay();
            if (minicam_display != nullptr && minicam_display->IsSettingsMenuVisible()) {
                minicam_display->ActivateSelectedMenuItem();
                return;
            }

            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting) {
                EnterWifiConfigMode();
                return;
            }
            app.ToggleChatState();
        });

        boot_button_.OnLongPress([this]() {
            EnterWifiConfigMode();
        });

        boot_button_.OnDoubleClick([this]() {
            ToggleSettingsMenu();
        });
    }

    void InitializeCamera() {
        ESP_LOGI(TAG, "Waiting for camera power stabilization...");
        vTaskDelay(pdMS_TO_TICKS(2000));

        camera_config_t config = {};
        config.ledc_channel = LEDC_CHANNEL_2;
        config.ledc_timer = LEDC_TIMER_2;
        config.pin_d0 = CAMERA_PIN_D0;
        config.pin_d1 = CAMERA_PIN_D1;
        config.pin_d2 = CAMERA_PIN_D2;
        config.pin_d3 = CAMERA_PIN_D3;
        config.pin_d4 = CAMERA_PIN_D4;
        config.pin_d5 = CAMERA_PIN_D5;
        config.pin_d6 = CAMERA_PIN_D6;
        config.pin_d7 = CAMERA_PIN_D7;
        config.pin_xclk = CAMERA_PIN_XCLK;
        config.pin_pclk = CAMERA_PIN_PCLK;
        config.pin_vsync = CAMERA_PIN_VSYNC;
        config.pin_href = CAMERA_PIN_HREF;
        config.pin_sccb_sda = -1;
        config.pin_sccb_scl = -1;
        config.sccb_i2c_port = ES8388_I2C_PORT;
        config.pin_pwdn = CAMERA_PIN_PWDN;
        config.pin_reset = CAMERA_PIN_RESET;
        config.xclk_freq_hz = XCLK_FREQ_HZ;
        config.pixel_format = PIXFORMAT_RGB565;
        config.frame_size = FRAMESIZE_VGA;
        config.jpeg_quality = 12;
        config.fb_count = 2;
        config.fb_location = CAMERA_FB_IN_PSRAM;
        config.grab_mode = CAMERA_GRAB_LATEST;

        camera_ = new Esp32Camera(config);

        sensor_t* sensor = esp_camera_sensor_get();
        if (sensor != nullptr) {
            ESP_LOGI(TAG, "Camera initialized: PID=0x%04x, VER=0x%02x", sensor->id.PID, sensor->id.VER);
        } else {
            ESP_LOGE(TAG, "Camera initialization failed - sensor not detected");
        }
    }

public:
    ZhengchenMinicamBoard() : boot_button_(BOOT_BUTTON_GPIO) {
        InitializeStateOutput();
        InitializeI2c();
        InitializeADC();
        InitializeSpi();
        InitializeSt7789Display();
        if (DISPLAY_BACKLIGHT_PIN != GPIO_NUM_NC) {
            GetBacklight()->RestoreBrightness();
        }
        InitializeButtons();
        InitializeCamera();
        InitializeTools();
        InitializeMCPController();
    }

    void InitializeTools() {
        auto& mcp_server = McpServer::GetInstance();
        auto* minicam_display = GetMinicamDisplay();
        if (minicam_display != nullptr) {
            minicam_display->SetAecHandlers(
                []() -> bool { return Application::GetInstance().GetAecMode() != kAecOff; },
                [this]() { ToggleAec(); });
            minicam_display->SetOrientationHandlers(
                [minicam_display]() -> bool { return minicam_display->IsLandscape(); },
                [this]() { ToggleOrientation(); });
            minicam_display->SetReprovisionCallback([this]() { EnterWifiConfigMode(); });
        }

        mcp_server.AddTool("self.camera.capture",
            "Capture a photo with the camera and display it",
            PropertyList(),
            [this](const PropertyList&) {
                if (camera_ != nullptr && camera_->Capture()) {
                    ESP_LOGI(TAG, "Camera capture successful");
                    return true;
                }
                ESP_LOGE(TAG, "Camera capture failed");
                return false;
            });
    }

    virtual AudioCodec* GetAudioCodec() override {
        static Es8388AudioCodec audio_codec(
            i2c_bus_, ES8388_I2C_PORT, AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_GPIO_MCLK, AUDIO_I2S_GPIO_BCLK, AUDIO_I2S_GPIO_WS, AUDIO_I2S_GPIO_DOUT,
            AUDIO_I2S_GPIO_DIN, AUDIO_CODEC_PA_PIN, AUDIO_CODEC_ES8388_ADDR, AUDIO_INPUT_REFERENCE);
        return &audio_codec;
    }

    virtual Display* GetDisplay() override {
        return display_;
    }

    virtual Led* GetLed() override {
        static SingleLed led(BUILTIN_LED_GPIO);
        return &led;
    }

    virtual Backlight* GetBacklight() override {
        static PwmBacklight backlight(DISPLAY_BACKLIGHT_PIN, DISPLAY_BACKLIGHT_OUTPUT_INVERT, 25000);
        return &backlight;
    }

    virtual Camera* GetCamera() override {
        return camera_;
    }

    virtual bool GetBatteryLevel(int& level, bool& charging, bool& discharging) override {
        level = battery_percent_;
        charging = is_charging_;
        discharging = !charging;
        return true;
    }
};

DECLARE_BOARD(ZhengchenMinicamBoard);
