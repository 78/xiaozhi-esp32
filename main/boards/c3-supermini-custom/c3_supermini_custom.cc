#include "wifi_board.h"
#include "audio/codecs/no_audio_codec.h"
#include "display/oled_display.h"
#include "system_reset.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "mcp_server.h"

#include <esp_log.h>
#include <driver/i2c_master.h>
#include <driver/ledc.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include <cmath>

#define TAG "C3SuperMiniCustom"

class C3SuperMiniCustomBoard : public WifiBoard {
private:
    i2c_master_bus_handle_t i2c_bus_;
    i2c_master_dev_handle_t mpu_dev_ = nullptr;
    esp_lcd_panel_io_handle_t panel_io_ = nullptr;
    esp_lcd_panel_handle_t panel_ = nullptr;
    Display* display_ = nullptr;
    Button boot_button_;

    void InitializeI2c() {
        i2c_master_bus_config_t i2c_bus_cfg = {
            .i2c_port = I2C_NUM_0,
            .sda_io_num = DISPLAY_SDA_PIN,
            .scl_io_num = DISPLAY_SCL_PIN,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .intr_priority = 0,
            .trans_queue_depth = 0,
            .flags = { .enable_internal_pullup = 1 },
        };
        ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_cfg, &i2c_bus_));
    }

    void InitializeDisplay() {
        esp_lcd_panel_io_i2c_config_t io_config = {
            .dev_addr = 0x3C,
            .on_color_trans_done = nullptr,
            .user_ctx = nullptr,
            .control_phase_bytes = 1,
            .dc_bit_offset = 6,
            .lcd_cmd_bits = 8,
            .lcd_param_bits = 8,
            .flags = { .dc_low_on_data = 0, .disable_control_phase = 0 },
            .scl_speed_hz = 400 * 1000,
        };
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c_v2(i2c_bus_, &io_config, &panel_io_));

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = -1;
        panel_config.bits_per_pixel = 1;
        esp_lcd_panel_ssd1306_config_t ssd1306_config = { .height = DISPLAY_HEIGHT };
        panel_config.vendor_config = &ssd1306_config;

        ESP_ERROR_CHECK(esp_lcd_new_panel_ssd1306(panel_io_, &panel_config, &panel_));
        ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_));
        ESP_ERROR_CHECK(esp_lcd_panel_init(panel_));
        ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_, true));

        display_ = new OledDisplay(panel_io_, panel_, DISPLAY_WIDTH, DISPLAY_HEIGHT, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y);
    }

    void InitializePwmPeripherals() {
        // Таймер для вибромотора (1 кГц)
        ledc_timer_config_t vibro_timer = {
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .duty_resolution = LEDC_TIMER_10_BIT,
            .timer_num = LEDC_TIMER_0,
            .freq_hz = 1000,
            .clk_cfg = LEDC_AUTO_CLK
        };
        ledc_timer_config(&vibro_timer);

        ledc_channel_config_t vibro_ch = {
            .gpio_num = VIBRO_PWM_GPIO,
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .channel = LEDC_CHANNEL_0,
            .intr_type = LEDC_INTR_DISABLE,
            .timer_sel = LEDC_TIMER_0,
            .duty = 0,
            .hpoint = 0
        };
        ledc_channel_config(&vibro_ch);

        // Таймер для пассивного зуммера KY-006 (2 кГц)
        ledc_timer_config_t buzzer_timer = {
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .duty_resolution = LEDC_TIMER_10_BIT,
            .timer_num = LEDC_TIMER_1,
            .freq_hz = 2000,
            .clk_cfg = LEDC_AUTO_CLK
        };
        ledc_timer_config(&buzzer_timer);

        ledc_channel_config_t buzzer_ch = {
            .gpio_num = BUZZER_PWM_GPIO,
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .channel = LEDC_CHANNEL_1,
            .intr_type = LEDC_INTR_DISABLE,
            .timer_sel = LEDC_TIMER_1,
            .duty = 0,
            .hpoint = 0
        };
        ledc_channel_config(&buzzer_ch);
    }

    void InitializeMpu6050() {
        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = MPU6050_I2C_ADDR,
            .scl_speed_hz = 400000,
        };
        if (i2c_master_bus_add_device(i2c_bus_, &dev_cfg, &mpu_dev_) == ESP_OK) {
            // Выводим MPU6050 из спящего режима (регистр PWR_MGMT_1 = 0x6B -> 0x00)
            uint8_t wake_cmd[2] = {0x6B, 0x00};
            if (i2c_master_transmit(mpu_dev_, wake_cmd, 2, 100) == ESP_OK) {
                xTaskCreate([](void* arg) {
                    auto* self = static_cast<C3SuperMiniCustomBoard*>(arg);
                    uint8_t reg = 0x3B;
                    uint8_t data[6];
                    while (true) {
                        if (i2c_master_transmit_receive(self->mpu_dev_, &reg, 1, data, 6, 50) == ESP_OK) {
                            int16_t ax = (data[0] << 8) | data[1];
                            int16_t ay = (data[2] << 8) | data[3];
                            int16_t az = (data[4] << 8) | data[5];
                            float g = std::sqrt(ax * ax + ay * ay + az * az) / 16384.0f;
                            // Реакция на резкое встряхивание (> 2.3g)
                            if (g > 2.3f) {
                                Application::GetInstance().ToggleChatState();
                                vTaskDelay(pdMS_TO_TICKS(1000));
                            }
                        }
                        vTaskDelay(pdMS_TO_TICKS(100));
                    }
                }, "mpu_task", 2048, this, 3, nullptr);
            }
        }
    }

    void InitializeMcpTools() {
        auto& mcp = McpServer::GetInstance();
        mcp.AddTool("self.hardware.vibrate", "Включить вибромотор на заданное время (мс) и мощность (0-100%)",
            PropertyList({
                Property("duration_ms", kPropertyTypeInteger, 300, 50, 3000),
                Property("power", kPropertyTypeInteger, 80, 10, 100)
            }),
            [](const PropertyList& props) -> ReturnValue {
                int duration = props["duration_ms"].value<int>();
                int power = props["power"].value<int>();
                uint32_t duty = (power * 1023) / 100;
                ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
                ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
                vTaskDelay(pdMS_TO_TICKS(duration));
                ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
                ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
                return true;
            });

        mcp.AddTool("self.hardware.beep", "Подать звуковой сигнал зуммером с заданной частотой (Гц) и длительностью (мс)",
            PropertyList({
                Property("freq_hz", kPropertyTypeInteger, 2000, 200, 5000),
                Property("duration_ms", kPropertyTypeInteger, 200, 50, 2000)
            }),
            [](const PropertyList& props) -> ReturnValue {
                int freq = props["freq_hz"].value<int>();
                int duration = props["duration_ms"].value<int>();
                ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_1, freq);
                ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 512);
                ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
                vTaskDelay(pdMS_TO_TICKS(duration));
                ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 0);
                ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
                return true;
            });
    }

    void InitializeButtons() {
        boot_button_.OnClick([this]() {
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting) {
                EnterWifiConfigMode();
                return;
            }
            app.ToggleChatState();
        });
    }

public:
    // Второй параметр 'true' означает активный высокий уровень (HIGH) для сенсора TTP223B
    C3SuperMiniCustomBoard() : boot_button_(BOOT_BUTTON_GPIO, true) {
        InitializeI2c();
        InitializeDisplay();
        InitializePwmPeripherals();
        InitializeMpu6050();
        InitializeButtons();
        InitializeMcpTools();
    }

    virtual AudioCodec* GetAudioCodec() override {
        static NoAudioCodecSimplex audio_codec(
            AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_GPIO_BCLK, AUDIO_I2S_GPIO_WS, AUDIO_I2S_GPIO_DOUT,
            AUDIO_I2S_GPIO_BCLK, AUDIO_I2S_GPIO_WS, AUDIO_I2S_GPIO_DIN);
        return &audio_codec;
    }

    virtual Display* GetDisplay() override {
        return display_;
    }
};

DECLARE_BOARD(C3SuperMiniCustomBoard);
