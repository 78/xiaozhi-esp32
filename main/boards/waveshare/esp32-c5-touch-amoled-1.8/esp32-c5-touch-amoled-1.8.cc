#include "display/lcd_display.h"
#include "esp_lcd_co5300.h"
#include "wifi_board.h"

#include "application.h"
#include "axp2101.h"
#include "button.h"
#include "codecs/es8311_audio_codec.h"
#include "config.h"
#include "mcp_server.h"
#include "power_save_timer.h"

#include <driver/i2c_master.h>
#include <driver/spi_master.h>
#include <esp_io_expander_tca9554.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_lcd_touch_cst816s.h>
#include <esp_log.h>
#include <esp_lvgl_port.h>
#include <lvgl.h>

#define TAG "WaveshareEsp32c5TouchAMOLED1inch8"

class Pmic : public Axp2101 {
public:
    Pmic(i2c_master_bus_handle_t i2c_bus, uint8_t addr) : Axp2101(i2c_bus, addr) {
        // Keep existing DC/LDO power rails untouched for ESP32-C5 board power.
        WriteReg(0x22, 0b110);  // Enable PWRON > OFFLEVEL power-off source
        WriteReg(0x27, 0x10);   // Hold 4s to power off

        // Disable TS-pin NTC measurement so charging is not blocked.
        uint8_t ts = ReadReg(0x50);
        WriteReg(0x50, (ts & 0xF0) | 0x10);

        // Enable battery detection and ADC channels (temp, vsys, vbus, vbat).
        WriteReg(0x68, 0x01);
        WriteReg(0x30, ReadReg(0x30) | 0x1D);
    }

    bool IsBatteryPresent() { return (ReadReg(0x00) & 0x08) != 0; }
};

class ExpanderEs8311AudioCodec : public Es8311AudioCodec {
private:
    esp_io_expander_handle_t io_expander_ = nullptr;
    uint32_t pa_pin_ = 0;

public:
    ExpanderEs8311AudioCodec(void* i2c_master_handle, i2c_port_t i2c_port, int input_sample_rate,
                             int output_sample_rate, gpio_num_t mclk, gpio_num_t bclk,
                             gpio_num_t ws, gpio_num_t dout, gpio_num_t din,
                             esp_io_expander_handle_t io_expander, uint32_t pa_pin,
                             uint8_t es8311_addr)
        : Es8311AudioCodec(i2c_master_handle, i2c_port, input_sample_rate, output_sample_rate, mclk,
                           bclk, ws, dout, din, GPIO_NUM_NC, es8311_addr, false),
          io_expander_(io_expander),
          pa_pin_(pa_pin) {
        output_volume_ = 80;
    }

    void EnableOutput(bool enable) override {
        Es8311AudioCodec::EnableOutput(enable);
        if (io_expander_ != nullptr) {
            esp_err_t ret = esp_io_expander_set_level(io_expander_, pa_pin_, enable ? 1 : 0);
            if (ret != ESP_OK) {
                ESP_LOGE(TAG, "Failed to %s PA: %s", enable ? "enable" : "disable",
                         esp_err_to_name(ret));
            }
        }
    }
};

#define LCD_OPCODE_WRITE_CMD (0x02ULL)

static const co5300_lcd_init_cmd_t vendor_specific_init[] = {
    {0x11, nullptr, 0, 120},         {0xFE, (uint8_t[]){0x00}, 1, 0},
    {0xC4, (uint8_t[]){0x80}, 1, 0}, {0x36, (uint8_t[]){0x00}, 1, 0},
    {0x3A, (uint8_t[]){0x55}, 1, 0}, {0x53, (uint8_t[]){0x20}, 1, 0},
    {0x63, (uint8_t[]){0xFF}, 1, 0}, {0x29, nullptr, 0, 10},
    {0x51, (uint8_t[]){0xFF}, 1, 0}, {0x35, (uint8_t[]){0x00}, 1, 0},
};

class CustomLcdDisplay : public SpiLcdDisplay {
public:
    static void RounderEventCb(lv_event_t* e) {
        lv_area_t* area = static_cast<lv_area_t*>(lv_event_get_param(e));
        area->x1 &= ~1;
        area->y1 &= ~1;
        area->x2 |= 1;
        area->y2 |= 1;
    }

    CustomLcdDisplay(esp_lcd_panel_io_handle_t io_handle, esp_lcd_panel_handle_t panel_handle,
                     int width, int height, int offset_x, int offset_y, bool mirror_x,
                     bool mirror_y, bool swap_xy)
        : SpiLcdDisplay(io_handle, panel_handle, width, height, offset_x, offset_y, mirror_x,
                        mirror_y, swap_xy) {}

    virtual void SetupUI() override {
        SpiLcdDisplay::SetupUI();

        DisplayLockGuard lock(this);
        lv_obj_set_style_pad_left(status_bar_, LV_HOR_RES * 0.1, 0);
        lv_obj_set_style_pad_right(status_bar_, LV_HOR_RES * 0.1, 0);
        lv_display_add_event_cb(display_, RounderEventCb, LV_EVENT_INVALIDATE_AREA, nullptr);
    }
};

class CustomBacklight : public Backlight {
public:
    CustomBacklight(esp_lcd_panel_io_handle_t panel_io) : Backlight(), panel_io_(panel_io) {}

protected:
    esp_lcd_panel_io_handle_t panel_io_;

    virtual void SetBrightnessImpl(uint8_t brightness) override {
        auto display = Board::GetInstance().GetDisplay();
        DisplayLockGuard lock(display);
        uint8_t data[1] = {static_cast<uint8_t>((255 * brightness) / 100)};
        int lcd_cmd = 0x51;
        lcd_cmd &= 0xff;
        lcd_cmd <<= 8;
        lcd_cmd |= LCD_OPCODE_WRITE_CMD << 24;
        esp_lcd_panel_io_tx_param(panel_io_, lcd_cmd, &data, sizeof(data));
    }
};

class WaveshareEsp32c5TouchAMOLED1inch8 : public WifiBoard {
private:
    i2c_master_bus_handle_t codec_i2c_bus_ = nullptr;
    Pmic* pmic_ = nullptr;
    Button boot_button_;
    CustomLcdDisplay* display_ = nullptr;
    CustomBacklight* backlight_ = nullptr;
    esp_io_expander_handle_t io_expander_ = nullptr;
    PowerSaveTimer* power_save_timer_ = nullptr;

    void InitializePowerSaveTimer() {
        power_save_timer_ = new PowerSaveTimer(-1, 60, 300);
        power_save_timer_->OnEnterSleepMode([this]() {
            GetDisplay()->SetPowerSaveMode(true);
            GetBacklight()->SetBrightness(20);
        });
        power_save_timer_->OnExitSleepMode([this]() {
            GetDisplay()->SetPowerSaveMode(false);
            GetBacklight()->RestoreBrightness();
        });
        power_save_timer_->OnShutdownRequest([this]() {
            if (pmic_ != nullptr) {
                pmic_->PowerOff();
            }
        });
        power_save_timer_->SetEnabled(false);
    }

    void InitializeCodecI2c() {
        i2c_master_bus_config_t i2c_bus_cfg = {
            .i2c_port = I2C_NUM_0,
            .sda_io_num = AUDIO_CODEC_I2C_SDA_PIN,
            .scl_io_num = AUDIO_CODEC_I2C_SCL_PIN,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .intr_priority = 0,
            .trans_queue_depth = 0,
            .flags =
                {
                    .enable_internal_pullup = 1,
                },
        };
        ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_cfg, &codec_i2c_bus_));
    }

    void InitializeTca9554() {
        // Required for LCD reset, SD deselection on the shared bus and PA mute.
        ESP_ERROR_CHECK(
            esp_io_expander_new_i2c_tca9554(codec_i2c_bus_, TCA9554_I2C_ADDRESS, &io_expander_));
        uint32_t out_pins = DISPLAY_TOUCH_RST_PIN | DISPLAY_PIN_NUM_LCD_RST | SDCARD_PIN_NUM_CS |
                            AUDIO_CODEC_PA_PIN;
        ESP_ERROR_CHECK(esp_io_expander_set_dir(io_expander_, out_pins, IO_EXPANDER_OUTPUT));
        // Keep SD_CS high on the shared SPI2 bus and PA muted initially.
        ESP_ERROR_CHECK(
            esp_io_expander_set_level(io_expander_, SDCARD_PIN_NUM_CS | DISPLAY_TOUCH_RST_PIN, 1));
        ESP_ERROR_CHECK(esp_io_expander_set_level(io_expander_, AUDIO_CODEC_PA_PIN, 0));
        // Pulse LCD reset.
        ESP_ERROR_CHECK(esp_io_expander_set_level(io_expander_, DISPLAY_PIN_NUM_LCD_RST, 0));
        vTaskDelay(pdMS_TO_TICKS(20));
        ESP_ERROR_CHECK(esp_io_expander_set_level(io_expander_, DISPLAY_PIN_NUM_LCD_RST, 1));
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    void InitializeAxp2101() {
        if (i2c_master_probe(codec_i2c_bus_, AXP2101_I2C_ADDRESS, 100) != ESP_OK) {
            ESP_LOGW(TAG, "AXP2101 not detected at 0x%02X", AXP2101_I2C_ADDRESS);
            return;
        }
        ESP_LOGI(TAG, "Init AXP2101");
        pmic_ = new Pmic(codec_i2c_bus_, AXP2101_I2C_ADDRESS);
    }

    void InitializeSpi() {
        spi_bus_config_t buscfg = {};
        buscfg.sclk_io_num = DISPLAY_PIN_NUM_LCD_PCLK;
        buscfg.data0_io_num = DISPLAY_PIN_NUM_LCD_DATA0;
        buscfg.data1_io_num = DISPLAY_PIN_NUM_LCD_DATA1;
        buscfg.data2_io_num = DISPLAY_PIN_NUM_LCD_DATA2;
        buscfg.data3_io_num = DISPLAY_PIN_NUM_LCD_DATA3;
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        buscfg.flags = SPICOMMON_BUSFLAG_QUAD;
        ESP_ERROR_CHECK(spi_bus_initialize(DISPLAY_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO));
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

    void InitializeDisplay() {
        esp_lcd_panel_io_handle_t panel_io = nullptr;
        esp_lcd_panel_handle_t panel = nullptr;

        ESP_LOGD(TAG, "Install panel IO");
        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = DISPLAY_PIN_NUM_LCD_CS;
        io_config.dc_gpio_num = GPIO_NUM_NC;
        io_config.spi_mode = 0;
        io_config.pclk_hz = 40 * 1000 * 1000;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 32;
        io_config.lcd_param_bits = 8;
        io_config.flags.quad_mode = true;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(DISPLAY_SPI_HOST, &io_config, &panel_io));

        ESP_LOGD(TAG, "Install CO5300 LCD driver");
        const co5300_vendor_config_t vendor_config = {
            .init_cmds = vendor_specific_init,
            .init_cmds_size = sizeof(vendor_specific_init) / sizeof(co5300_lcd_init_cmd_t),
            .flags =
                {
                    .use_qspi_interface = 1,
                },
        };

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = GPIO_NUM_NC;
        panel_config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
        panel_config.bits_per_pixel = 16;
        panel_config.vendor_config = (void*)&vendor_config;
        ESP_ERROR_CHECK(esp_lcd_new_panel_co5300(panel_io, &panel_config, &panel));
        ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
        vTaskDelay(pdMS_TO_TICKS(120));
        ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
        ESP_ERROR_CHECK(esp_lcd_panel_set_gap(panel, DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y));
        ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, false));
        ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y));
        ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));

        display_ = new CustomLcdDisplay(panel_io, panel, DISPLAY_WIDTH, DISPLAY_HEIGHT, 0, 0,
                                        DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY);
        backlight_ = new CustomBacklight(panel_io);
        backlight_->RestoreBrightness();
    }

    void InitializeTouch() {
        auto* display = lv_display_get_default();
        if (display == nullptr) {
            ESP_LOGW(TAG, "No LVGL display, skipping touch");
            return;
        }
        esp_err_t ret = esp_io_expander_set_level(io_expander_, DISPLAY_TOUCH_RST_PIN, 0);
        if (ret == ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(20));
            ret = esp_io_expander_set_level(io_expander_, DISPLAY_TOUCH_RST_PIN, 1);
        }
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "Touch reset failed: %s", esp_err_to_name(ret));
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(80));

        if (i2c_master_probe(codec_i2c_bus_, ESP_LCD_TOUCH_IO_I2C_CST816S_ADDRESS, 100) != ESP_OK) {
            ESP_LOGW(TAG, "CST816S touch controller not detected at 0x%02X",
                     ESP_LCD_TOUCH_IO_I2C_CST816S_ADDRESS);
            return;
        }

        esp_lcd_panel_io_handle_t tp_io_handle = nullptr;
        esp_lcd_panel_io_i2c_config_t tp_io_config = {};
        tp_io_config.dev_addr = ESP_LCD_TOUCH_IO_I2C_CST816S_ADDRESS;
        tp_io_config.scl_speed_hz = 400 * 1000;
        tp_io_config.control_phase_bytes = 1;
        tp_io_config.dc_bit_offset = 0;
        tp_io_config.lcd_cmd_bits = 8;
        tp_io_config.lcd_param_bits = 0;
        tp_io_config.flags.disable_control_phase = 1;
        ret = esp_lcd_new_panel_io_i2c(codec_i2c_bus_, &tp_io_config, &tp_io_handle);
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "Touch I2C setup failed: %s", esp_err_to_name(ret));
            return;
        }

        esp_lcd_touch_handle_t tp = nullptr;
        esp_lcd_touch_config_t tp_cfg = {
            .x_max = DISPLAY_WIDTH,
            .y_max = DISPLAY_HEIGHT,
            .rst_gpio_num = GPIO_NUM_NC,
            .int_gpio_num = DISPLAY_TOUCH_INT_PIN,
            .levels =
                {
                    .reset = 0,
                    .interrupt = 0,
                },
            .flags =
                {
                    .swap_xy = 0,
                    .mirror_x = 0,
                    .mirror_y = 0,
                },
        };
        ESP_LOGI(TAG, "Initialize touch controller");
        ret = esp_lcd_touch_new_i2c_cst816s(tp_io_handle, &tp_cfg, &tp);
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "CST816S setup failed: %s", esp_err_to_name(ret));
            ESP_ERROR_CHECK_WITHOUT_ABORT(esp_lcd_panel_io_del(tp_io_handle));
            return;
        }
        const lvgl_port_touch_cfg_t touch_cfg = {
            .disp = display,
            .handle = tp,
        };
        if (lvgl_port_add_touch(&touch_cfg) == nullptr) {
            ESP_LOGW(TAG, "LVGL touch registration failed");
            ESP_ERROR_CHECK_WITHOUT_ABORT(esp_lcd_touch_del(tp));
            ESP_ERROR_CHECK_WITHOUT_ABORT(esp_lcd_panel_io_del(tp_io_handle));
            return;
        }
        ESP_LOGI(TAG, "Touch panel initialized successfully");
    }

    void InitializeTools() {
        auto& mcp_server = McpServer::GetInstance();
        mcp_server.AddTool("self.system.reconfigure_wifi",
                           "End this conversation and enter WiFi configuration mode.\n"
                           "**CAUTION** You must ask the user to confirm this action.",
                           PropertyList(), [this](const PropertyList& properties) {
                               EnterWifiConfigMode();
                               return true;
                           });
    }

public:
    WaveshareEsp32c5TouchAMOLED1inch8() : boot_button_(BOOT_BUTTON_GPIO) {
        InitializePowerSaveTimer();
        InitializeCodecI2c();
        InitializeTca9554();
        InitializeAxp2101();
        InitializeSpi();
        InitializeDisplay();
        InitializeTouch();
        InitializeButtons();
        InitializeTools();
    }

    virtual AudioCodec* GetAudioCodec() override {
        static ExpanderEs8311AudioCodec audio_codec(
            codec_i2c_bus_, I2C_NUM_0, AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_GPIO_MCLK, AUDIO_I2S_GPIO_BCLK, AUDIO_I2S_GPIO_WS, AUDIO_I2S_GPIO_DOUT,
            AUDIO_I2S_GPIO_DIN, io_expander_, AUDIO_CODEC_PA_PIN, AUDIO_CODEC_ES8311_ADDR);
        return &audio_codec;
    }

    virtual Display* GetDisplay() override { return display_; }

    virtual Backlight* GetBacklight() override { return backlight_; }

    virtual bool GetBatteryLevel(int& level, bool& charging, bool& discharging) override {
        if (pmic_ == nullptr) {
            return false;
        }
        static bool last_discharging = false;
        const bool battery_present = pmic_->IsBatteryPresent();
        charging = pmic_->IsCharging();
        discharging = battery_present && pmic_->IsDischarging();
        if (discharging != last_discharging) {
            power_save_timer_->SetEnabled(discharging);
            last_discharging = discharging;
        }
        if (!battery_present) {
            return false;
        }
        int soc = pmic_->GetBatteryLevel();
        if (soc < 0 || soc > 100) {
            return false;
        }
        level = soc;
        return true;
    }

    virtual void SetPowerSaveLevel(PowerSaveLevel level) override {
        if (level != PowerSaveLevel::LOW_POWER) {
            power_save_timer_->WakeUp();
        }
        WifiBoard::SetPowerSaveLevel(level);
    }
};

DECLARE_BOARD(WaveshareEsp32c5TouchAMOLED1inch8);
