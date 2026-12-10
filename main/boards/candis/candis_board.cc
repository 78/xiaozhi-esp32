#include "application.h"
#include "button.h"
#include "candis_audio_codec.h"
#include "candis_battery.h"
#include "candis_display.h"
#include "candis_dock.h"
#include "candis_power_key.h"
#include "candis_touch.h"
#include "candis_usb_console.h"
#include "config.h"
#include "led/gpio_led.h"
#include "power_save_timer.h"
#include "wifi_board.h"

#include <esp_app_desc.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_log.h>
#include <esp_psram.h>
#include <bsp/esp-bsp.h>

#define TAG "CandisBoard"

class CandisBoard : public WifiBoard {
private:
    CandisDisplay* display_ = nullptr;
    CandisBacklight* backlight_ = nullptr;
    CandisTouch touch_;
    CandisBattery battery_;
    CandisDock dock_;
    CandisPowerKey power_key_;
    Button boot_button_;
    PowerSaveTimer* power_save_timer_ = nullptr;

    void InitializeConsole() {
        // Brought up first so the remaining bring-up logs reach the host: the
        // core board has no other console.
        if (InitializeUsbConsole() != ESP_OK) {
            ESP_LOGE(TAG, "USB CDC console unavailable; continuing without logs");
        }
    }

    // Any user activity resets the idle countdown and restores the screen.
    void WakeUp() {
        if (power_save_timer_ != nullptr) {
            power_save_timer_->WakeUp();
        }
    }

    // BOOT and a short PWRON press are the same action: provisioning while the device is
    // still starting, and the conversation state afterwards.
    void OnPrimaryAction() {
        WakeUp();
        auto& app = Application::GetInstance();
        if (app.GetDeviceState() == kDeviceStateStarting) {
            EnterWifiConfigMode();
            return;
        }
        app.ToggleChatState();
    }

    void InitializeButtons() {
        boot_button_.OnClick([this]() { OnPrimaryAction(); });
        // A click only reaches provisioning while the device is still starting, so the long
        // press is the way back into it once the device runs.
        boot_button_.OnLongPress([this]() {
            ESP_LOGI(TAG, "BOOT long press: entering Wi-Fi configuration");
            WakeUp();
            EnterWifiConfigMode();
        });
    }

    void InitializePowerSave() {
        // The CPU frequency stays -1: with a limit the timer would also configure light
        // sleep, and this board has no verified light-sleep path. Dimming alone keeps the
        // wake word running, so a dimmed board still answers.
        power_save_timer_ =
            new PowerSaveTimer(-1, POWER_SAVE_DIM_SECONDS, POWER_SAVE_SHUTDOWN_SECONDS);
        power_save_timer_->OnEnterSleepMode([this]() {
            if (backlight_ != nullptr) {
                // Not permanent: the saved brightness is restored on the way out.
                backlight_->SetBrightness(POWER_SAVE_DIM_BRIGHTNESS);
            }
        });
        power_save_timer_->OnExitSleepMode([this]() {
            if (backlight_ != nullptr) {
                backlight_->RestoreBrightness();
            }
        });
        power_save_timer_->OnShutdownRequest([this]() { Shutdown(); });
    }

    void InitializePowerKey() {
        // A press wakes the screen, a short press is the primary action, and a hold to the
        // PMU's long-press level switches the board off. The six-second hold still reaches
        // the PMU without firmware.
        power_key_.OnPress([this]() { WakeUp(); });
        power_key_.OnShortPress([this]() { OnPrimaryAction(); });
        power_key_.OnLongPress([this]() {
            ESP_LOGI(TAG, "PWRON long press");
            power_key_.RequestPowerOff();
        });
        if (power_key_.Start() != ESP_OK) {
            ESP_LOGW(TAG, "PWRON key is unavailable");
        }
    }

    void Shutdown() {
        // Re-read the PMU at the deadline. The polling task may have last seen a different supply.
        if (CandisBattery::IsOnBatteryPower()) {
            if (power_key_.RequestPowerOff() == ESP_OK) {
                return;
            }
        }
        power_save_timer_->WakeUp();
    }

    void InitializeDock() {
        // Optional: the Dock monitor keeps DC1SW on and watches the expansion
        // connector. It needs the PMIC on the shared bus, and it must not delay
        // the panel, so it starts its own task and the board moves on.
        if (dock_.Start() != ESP_OK) {
            ESP_LOGW(TAG, "Dock hot-plug monitoring is unavailable");
        }
    }

    void InitializeDisplay() {
        esp_lcd_panel_handle_t panel = nullptr;
        esp_lcd_panel_io_handle_t panel_io = nullptr;
        // The BSP raises ALDO1, resets the panel, applies the power-on sequence
        // and starts TE; it hands back a panel that only implements
        // init/del/draw_bitmap/disp_on_off and expects native-endian RGB565.
        const esp_err_t err = bsp_display_new(nullptr, &panel, &panel_io);
        if (err != ESP_OK) {
            // A board without a panel still runs the conversation path, so this
            // stays non-fatal and the board falls back to no display.
            ESP_LOGE(TAG, "Panel bring-up failed: %s; continuing without a display",
                     esp_err_to_name(err));
            return;
        }

        backlight_ = new CandisBacklight();
        backlight_->RestoreBrightness();

        display_ = new CandisDisplay(panel_io, panel, DISPLAY_WIDTH, DISPLAY_HEIGHT);
    }

    void InitializeTouch() {
        if (display_ == nullptr || display_->lv_display() == nullptr) {
            return;
        }
        // Touch is optional: the board stays usable without it.
        touch_.OnActivity([this]() { WakeUp(); });
        touch_.Initialize(display_->lv_display());
    }

public:
    CandisBoard() : power_key_(PMU_INT_PIN), boot_button_(BOOT_BUTTON_GPIO) {
        InitializeConsole();
        const auto* desc = esp_app_get_description();
        ESP_LOGI(TAG, "%s, ELF %02x%02x%02x%02x, PSRAM %u KiB", desc->version,
                 desc->app_elf_sha256[0], desc->app_elf_sha256[1], desc->app_elf_sha256[2],
                 desc->app_elf_sha256[3], unsigned(esp_psram_get_size() / 1024));
        InitializeButtons();
        if (const esp_err_t err = bsp_i2c_init(); err != ESP_OK) {
            ESP_LOGE(TAG, "Shared I2C startup failed: %s", esp_err_to_name(err));
            return;
        }
        InitializeDisplay();
        InitializeTouch();
        // The key task and the idle timer both need the shared bus and the backlight, so they
        // come after the panel; the timer is created first because the key reports activity
        // to it.
        InitializePowerSave();
        InitializePowerKey();
        InitializeDock();
        battery_.Start([this](bool on_battery) {
            Application::GetInstance().Schedule(
                [this, on_battery]() { power_save_timer_->SetEnabled(on_battery); });
        });
    }

    AudioCodec* GetAudioCodec() override {
        static CandisAudioCodec audio_codec;
        return &audio_codec;
    }

    Display* GetDisplay() override {
        return display_ != nullptr && display_->lv_display() != nullptr ? display_
                                                                        : Board::GetDisplay();
    }

    Backlight* GetBacklight() override { return backlight_; }

    Led* GetLed() override {
        // The blue status LED is active low.
        static GpioLed led(BUILTIN_LED_GPIO, 1);
        return &led;
    }

    bool GetBatteryLevel(int& level, bool& charging, bool& discharging) override {
        return battery_.GetLevel(level, charging, discharging);
    }

    void SetPowerSaveLevel(PowerSaveLevel level) override {
        // The application leaves the low-power level when a conversation starts, which is
        // also the moment a dimmed screen has to come back.
        if (level != PowerSaveLevel::LOW_POWER) {
            WakeUp();
        }
        WifiBoard::SetPowerSaveLevel(level);
    }
};

DECLARE_BOARD(CandisBoard);
