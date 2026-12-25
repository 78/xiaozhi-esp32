#include "application.h"
#include "assets/lang_config.h"
#include "button.h"
#include "codecs/no_audio_codec.h"
#include "config.h"
#include "display/lcd_display.h"
#include "settings.h"
#include "wifi_board.h"

#include <driver/i2c_master.h>
#include <driver/spi_common.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_lcd_touch_ft5x06.h>
#include <esp_log.h>
#include <esp_lvgl_port.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs_flash.h>

#include <algorithm>

#define TAG "AttakyCoreBoard"

// Expander registers. The register of port 1 follows the one of port 0.
#define EXPANDER_REG_INPUT 0x00
#define EXPANDER_REG_OUTPUT 0x02
#define EXPANDER_REG_DIRECTION 0x04
#define EXPANDER_REG_GPIO_MODE 0x12
#define I2C_TIMEOUT_MS 50
#define KEY_POLL_INTERVAL_MS 20
#define KEY_RETRY_INTERVAL_MS 1000
#define TOUCH_RESET_MS 10
#define TOUCH_BOOT_MS 300
#define VOLUME_STEP 10
#define BRIGHTNESS_STEP 10
#define MIN_BRIGHTNESS 10

class CoreBacklight : public PwmBacklight {
public:
    using PwmBacklight::PwmBacklight;

    // SetBrightness() skips a value equal to the current brightness, even if a fade away from it
    // has just started. Drop that fade before restoring the brightness.
    void CancelFade() { target_brightness_ = brightness_; }
};

class AttakyCoreBoard : public WifiBoard {
private:
    Button boot_button_;
    LcdDisplay* display_ = nullptr;
    esp_lcd_panel_handle_t panel_ = nullptr;
    esp_timer_handle_t brightness_timer_ = nullptr;
    i2c_master_bus_handle_t i2c_bus_ = nullptr;
    i2c_master_dev_handle_t key_expander_ = nullptr;

    void InitializeSpi() {
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = DISPLAY_SPI_MOSI_PIN;
        buscfg.miso_io_num = GPIO_NUM_NC;
        buscfg.sclk_io_num = DISPLAY_SPI_SCK_PIN;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &buscfg, SPI_DMA_CH_AUTO));
    }

    void InitializeDisplay() {
        esp_lcd_panel_io_handle_t panel_io = nullptr;
        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = DISPLAY_SPI_CS_PIN;
        io_config.dc_gpio_num = DISPLAY_DC_PIN;
        io_config.spi_mode = DISPLAY_SPI_MODE;
        io_config.pclk_hz = DISPLAY_SPI_SCLK_HZ;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI3_HOST, &io_config, &panel_io));

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = DISPLAY_RST_PIN;
        panel_config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
        panel_config.bits_per_pixel = 16;
        ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(panel_io, &panel_config, &panel_));

        ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_));
        ESP_ERROR_CHECK(esp_lcd_panel_init(panel_));
        ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel_, true));
        ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(panel_, DISPLAY_SWAP_XY));
        ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel_, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y));

        display_ = new SpiLcdDisplay(panel_io, panel_, DISPLAY_WIDTH, DISPLAY_HEIGHT,
                                     DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y, DISPLAY_MIRROR_X,
                                     DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY);
    }

    static void FactoryReset() {
        ESP_LOGW(TAG, "Factory reset requested");
        ESP_ERROR_CHECK(nvs_flash_erase());
        esp_restart();
    }

    static CoreBacklight& GetCoreBacklight() {
        static CoreBacklight backlight(DISPLAY_BACKLIGHT_PIN, DISPLAY_BACKLIGHT_OUTPUT_INVERT);
        return backlight;
    }

    void OnTalkButton() {
        auto& app = Application::GetInstance();
        if (app.GetDeviceState() == kDeviceStateStarting) {
            EnterWifiConfigMode();
            return;
        }
        app.ToggleChatState();
    }

    void ChangeVolume(int delta) {
        // The main task runs this after startup, when the saved volume has been loaded.
        Application::GetInstance().Schedule([this, delta]() {
            auto* codec = GetAudioCodec();
            int volume = std::clamp(codec->output_volume() + delta, 0, 100);
            codec->SetOutputVolume(volume);
            GetDisplay()->ShowNotification(Lang::Strings::VOLUME + std::to_string(volume));
        });
    }

    void ChangeBrightness(int delta) {
        Application::GetInstance().Schedule([this, delta]() {
            // The backlight fades, so step from the saved value, not from the current one.
            int saved = Settings("display").GetInt("brightness", 75);
            int brightness = std::clamp(saved + delta, MIN_BRIGHTNESS, 100);
            Settings("display", true).SetInt("brightness", brightness);
            esp_timer_start_once(brightness_timer_, 0);
            GetDisplay()->ShowNotification("Brightness: " + std::to_string(brightness));
        });
    }

    static bool WriteExpander(i2c_master_dev_handle_t expander, uint8_t reg, uint8_t value) {
        const uint8_t data[] = {reg, value};
        return i2c_master_transmit(expander, data, sizeof(data), I2C_TIMEOUT_MS) == ESP_OK;
    }

    static bool ReadExpander(i2c_master_dev_handle_t expander, uint8_t reg, uint8_t& value) {
        return i2c_master_transmit_receive(expander, &reg, 1, &value, 1, I2C_TIMEOUT_MS) == ESP_OK;
    }

    bool ConfigureKeys() {
        // The expander powers up with some key lines driven low, so make all of port 0 inputs.
        // Do not reset it here: that would drive the power key line low again.
        return WriteExpander(key_expander_, EXPANDER_REG_DIRECTION, 0xFF) &&
               WriteExpander(key_expander_, EXPANDER_REG_GPIO_MODE, 0xFF);
    }

    bool ReadKeys(uint8_t& pressed) {
        uint8_t levels;
        if (!ReadExpander(key_expander_, EXPANDER_REG_INPUT, levels)) {
            return false;
        }
        pressed = ~levels;
        return true;
    }

    // The reset line of the touch panel is an output of the key expander.
    bool ResetTouch() {
        const uint8_t output_reg = EXPANDER_REG_OUTPUT + 1;
        const uint8_t direction_reg = EXPANDER_REG_DIRECTION + 1;
        const uint8_t mode_reg = EXPANDER_REG_GPIO_MODE + 1;
        uint8_t output;
        uint8_t direction;
        uint8_t mode;
        if (!ReadExpander(key_expander_, output_reg, output) ||
            !ReadExpander(key_expander_, direction_reg, direction) ||
            !ReadExpander(key_expander_, mode_reg, mode) ||
            !WriteExpander(key_expander_, output_reg, output & ~TOUCH_RESET_MASK) ||
            !WriteExpander(key_expander_, mode_reg, mode | TOUCH_RESET_MASK) ||
            !WriteExpander(key_expander_, direction_reg, direction & ~TOUCH_RESET_MASK)) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(TOUCH_RESET_MS));
        if (!WriteExpander(key_expander_, output_reg, output | TOUCH_RESET_MASK)) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(TOUCH_BOOT_MS));
        return true;
    }

    // Everything else works without the touch panel, so a failure here is only logged.
    void InitializeTouch() {
        if (!ResetTouch()) {
            ESP_LOGE(TAG, "Failed to reset the touch panel");
            return;
        }

        esp_lcd_panel_io_handle_t touch_io = nullptr;
        esp_lcd_panel_io_i2c_config_t io_config = ESP_LCD_TOUCH_IO_I2C_FT5x06_CONFIG();
        io_config.scl_speed_hz = I2C_SPEED_HZ;
        io_config.transaction_timeout_ms = I2C_TIMEOUT_MS;
        if (esp_lcd_new_panel_io_i2c(i2c_bus_, &io_config, &touch_io) != ESP_OK) {
            ESP_LOGE(TAG, "Failed to create the touch panel IO");
            return;
        }

        esp_lcd_touch_config_t touch_config = {};
        // Limits of the panel itself, before the axes are swapped.
        touch_config.x_max = DISPLAY_HEIGHT - 1;
        touch_config.y_max = DISPLAY_WIDTH - 1;
        touch_config.rst_gpio_num = GPIO_NUM_NC;
        touch_config.int_gpio_num = GPIO_NUM_NC;
        touch_config.flags.swap_xy = TOUCH_SWAP_XY;
        touch_config.flags.mirror_x = TOUCH_MIRROR_X;
        touch_config.flags.mirror_y = TOUCH_MIRROR_Y;
        esp_lcd_touch_handle_t touch = nullptr;
        if (esp_lcd_touch_new_i2c_ft5x06(touch_io, &touch_config, &touch) != ESP_OK) {
            esp_lcd_panel_io_del(touch_io);
            return;
        }

        lvgl_port_touch_cfg_t port_config = {};
        port_config.disp = lv_display_get_default();
        port_config.handle = touch;
        if (lvgl_port_add_touch(&port_config) == nullptr) {
            esp_lcd_touch_del(touch);
            esp_lcd_panel_io_del(touch_io);
        }
    }

    void PollKeys() {
        // Start as if every key were held, so that only a new press counts.
        uint8_t stable = 0xFF;
        uint8_t previous = 0xFF;
        uint8_t current;
        while (ReadKeys(current)) {
            // A key changes state once two reads in a row agree.
            uint8_t debounced = (current & previous) | (stable & (current | previous));
            uint8_t new_presses = debounced & ~stable;
            stable = debounced;
            previous = current;

            if (new_presses & KEY_UP_MASK) {
                ChangeVolume(VOLUME_STEP);
            }
            if (new_presses & KEY_DOWN_MASK) {
                ChangeVolume(-VOLUME_STEP);
            }
            if (new_presses & KEY_SELECT_MASK) {
                OnTalkButton();
            }
            if (new_presses & KEY_LEFT_MASK) {
                ChangeBrightness(-BRIGHTNESS_STEP);
            }
            if (new_presses & KEY_RIGHT_MASK) {
                ChangeBrightness(BRIGHTNESS_STEP);
            }
            vTaskDelay(pdMS_TO_TICKS(KEY_POLL_INTERVAL_MS));
        }
    }

    void InitializeKeys() {
        i2c_master_bus_config_t bus_config = {};
        bus_config.i2c_port = I2C_NUM_0;
        bus_config.sda_io_num = KEY_EXPANDER_I2C_SDA_PIN;
        bus_config.scl_io_num = KEY_EXPANDER_I2C_SCL_PIN;
        bus_config.clk_source = I2C_CLK_SRC_DEFAULT;
        bus_config.glitch_ignore_cnt = 7;
        ESP_ERROR_CHECK(i2c_new_master_bus(&bus_config, &i2c_bus_));

        i2c_device_config_t device_config = {};
        device_config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        device_config.scl_speed_hz = I2C_SPEED_HZ;
        device_config.device_address = KEY_EXPANDER_I2C_ADDR;
        ESP_ERROR_CHECK(i2c_master_bus_add_device(i2c_bus_, &device_config, &key_expander_));

        auto task = [](void* arg) {
            auto* board = static_cast<AttakyCoreBoard*>(arg);
            bool touch_initialized = false;
            while (true) {
                if (board->ConfigureKeys()) {
                    if (!touch_initialized) {
                        touch_initialized = true;
                        board->InitializeTouch();
                    }
                    board->PollKeys();
                }
                ESP_LOGW(TAG, "Front keys not responding, retrying");
                vTaskDelay(pdMS_TO_TICKS(KEY_RETRY_INTERVAL_MS));
            }
        };
        if (xTaskCreate(task, "front_keys", 4096, this, 5, nullptr) != pdPASS) {
            ESP_LOGE(TAG, "Failed to create the front key task");
        }
    }

    // Runs on the esp_timer task, like the fades.
    void ApplyBrightness() {
        GetCoreBacklight().CancelFade();
        GetCoreBacklight().RestoreBrightness();
    }

    void CreateTimer(const char* name, esp_timer_cb_t callback, esp_timer_handle_t* timer) {
        esp_timer_create_args_t timer_args = {};
        timer_args.callback = callback;
        timer_args.arg = this;
        timer_args.name = name;
        ESP_ERROR_CHECK(esp_timer_create(&timer_args, timer));
    }

    void InitializeTimers() {
        CreateTimer(
            "brightness", [](void* arg) { static_cast<AttakyCoreBoard*>(arg)->ApplyBrightness(); },
            &brightness_timer_);
    }

    void InitializeButtons() {
        boot_button_.OnLongPress([]() {
            // A firmware download can block the main task, and a statically allocated task
            // cannot fail to start when the heap is low.
            static StaticTask_t task_buffer;
            static StackType_t task_stack[4096];
            xTaskCreateStatic([](void*) { FactoryReset(); }, "factory_reset", sizeof(task_stack),
                              nullptr, 5, task_stack, &task_buffer);
        });
    }

public:
    AttakyCoreBoard() : boot_button_(BOOT_BUTTON_GPIO, false, FACTORY_RESET_PRESS_MS) {
        InitializeSpi();
        InitializeDisplay();
        InitializeTimers();
        InitializeButtons();
        InitializeKeys();
        GetBacklight()->RestoreBrightness();
    }

    virtual AudioCodec* GetAudioCodec() override {
        static NoAudioCodecSimplex audio_codec(AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
                                               AUDIO_I2S_SPK_GPIO_BCLK, AUDIO_I2S_SPK_GPIO_LRCK,
                                               AUDIO_I2S_SPK_GPIO_DOUT, I2S_STD_SLOT_RIGHT,
                                               AUDIO_I2S_MIC_GPIO_SCK, AUDIO_I2S_MIC_GPIO_WS,
                                               AUDIO_I2S_MIC_GPIO_DIN, I2S_STD_SLOT_LEFT);
        return &audio_codec;
    }

    virtual Display* GetDisplay() override { return display_; }

    virtual Backlight* GetBacklight() override { return &GetCoreBacklight(); }
};

DECLARE_BOARD(AttakyCoreBoard);
