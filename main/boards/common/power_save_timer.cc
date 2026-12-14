#include "power_save_timer.h"
#include "application.h"
#include "board.h"
#include "display.h"
#include "settings.h"

#include <esp_log.h>

#define TAG "PowerSaveTimer"

PowerSaveTimer::PowerSaveTimer(int cpu_max_freq, int seconds_to_sleep, int seconds_to_shutdown)
    : cpu_max_freq_(cpu_max_freq),
      default_seconds_to_sleep_(seconds_to_sleep),
      default_seconds_to_shutdown_(seconds_to_shutdown),
      seconds_to_sleep_(seconds_to_sleep),
      seconds_to_shutdown_(seconds_to_shutdown) {
    esp_timer_create_args_t timer_args = {
        .callback =
            [](void* arg) {
                auto self = static_cast<PowerSaveTimer*>(arg);
                self->PowerSaveCheck();
            },
        .arg = this,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "power_save_timer",
        .skip_unhandled_events = true,
    };
    ESP_ERROR_CHECK(esp_timer_create(&timer_args, &power_save_timer_));
}

PowerSaveTimer::~PowerSaveTimer() {
    esp_timer_stop(power_save_timer_);
    esp_timer_delete(power_save_timer_);
}

void PowerSaveTimer::SetEnabled(bool enabled) {
    if (enabled && !enabled_) {
        ticks_ = 0;
        shutdown_requested_ = false;
        enabled_ = enabled;
        // With sleep_mode off this leaves both steps disabled (-1), but the
        // timer still runs so enabling it later in the web config applies
        // without a reboot.
        ApplySettings();
        ESP_ERROR_CHECK(esp_timer_start_periodic(power_save_timer_, 1000000));
        ESP_LOGI(TAG, "Power save timer enabled (sleep=%d s, shutdown=%d s)", seconds_to_sleep_,
                 seconds_to_shutdown_);
    } else if (!enabled && enabled_) {
        ESP_ERROR_CHECK(esp_timer_stop(power_save_timer_));
        enabled_ = enabled;
        WakeUp();
        ESP_LOGI(TAG, "Power save timer disabled");
    }
}

// Re-read the sleep timer values from settings. NVS keys (minutes) win over the
// board's constructor defaults; 0 disables that step; when sleep_mode is off
// both steps are disabled. Numeric changes keep the current idle countdown.
void PowerSaveTimer::ApplySettings() {
    Settings settings("wifi", false);
    const bool sleep_enabled = settings.GetBool("sleep_mode", true);
    int eff_sleep = -1;
    int eff_shutdown = -1;
    int eff_clock = -1;
    if (sleep_enabled) {
        auto seconds_from_minutes = [](int minutes, int fallback) {
            // Match the portal's contract and validate before multiplying.
            if (minutes < 0 || minutes > 1440) {
                return fallback;
            }
            return minutes == 0 ? -1 : minutes * 60;
        };
        // NVS keys are limited to 15 characters.
        eff_sleep =
            seconds_from_minutes(settings.GetInt("sleep_dim_min", -1), default_seconds_to_sleep_);
        eff_shutdown = seconds_from_minutes(settings.GetInt("sleep_off_min", -1),
                                            default_seconds_to_shutdown_);
        // Unset means "no clock stage" - the clock is opt-in, so the fallback is -1.
        eff_clock = seconds_from_minutes(settings.GetInt("clock_min", -1), -1);
    }
    if (eff_sleep != seconds_to_sleep_ || eff_shutdown != seconds_to_shutdown_ ||
        eff_clock != seconds_to_clock_) {
        ESP_LOGI(TAG, "Sleep timers updated: sleep=%d s, clock=%d s, shutdown=%d s", eff_sleep,
                 eff_clock, eff_shutdown);
        seconds_to_sleep_ = eff_sleep;
        seconds_to_shutdown_ = eff_shutdown;
        seconds_to_clock_ = eff_clock;
    }
    if (seconds_to_clock_ == -1) {
        ExitClockMode();
    }
    if (!sleep_enabled) {
        WakeUp();
    } else if (seconds_to_sleep_ == -1) {
        // Disabling dimming restores the screen without delaying an active shutdown deadline.
        ExitSleepMode();
    }
}

void PowerSaveTimer::OnEnterSleepMode(std::function<void()> callback) {
    on_enter_sleep_mode_ = callback;
}

void PowerSaveTimer::OnExitSleepMode(std::function<void()> callback) {
    on_exit_sleep_mode_ = callback;
}

void PowerSaveTimer::OnShutdownRequest(std::function<void()> callback) {
    on_shutdown_request_ = callback;
}

void PowerSaveTimer::PowerSaveCheck() {
    // Pick up sleep timer changes saved through the web config without a reboot.
    ApplySettings();

    if (seconds_to_sleep_ == -1 && seconds_to_shutdown_ == -1) {
        // Continue polling settings, but enabling a step must start a fresh idle cycle.
        ticks_ = 0;
        shutdown_requested_ = false;
        return;
    }

    auto& app = Application::GetInstance();
    if (!in_sleep_mode_ && !app.CanEnterSleepMode()) {
        if (ticks_ > 0) {
            ESP_LOGI(TAG, "Activity detected, power save timer reset");
        }
        ticks_ = 0;
        shutdown_requested_ = false;
        return;
    }

    ticks_++;
    if (seconds_to_sleep_ != -1 && ticks_ >= seconds_to_sleep_) {
        if (!in_sleep_mode_) {
            ESP_LOGI(TAG, "Enabling power save mode");
            in_sleep_mode_ = true;
            if (on_enter_sleep_mode_) {
                on_enter_sleep_mode_();
            }

            if (cpu_max_freq_ != -1) {
                // Disable wake word detection
                auto& audio_service = app.GetAudioService();
                is_wake_word_running_ = audio_service.IsWakeWordRunning();
                if (is_wake_word_running_) {
                    audio_service.EnableWakeWordDetection(false);
                    vTaskDelay(pdMS_TO_TICKS(100));
                }
                // Disable audio input
                auto codec = Board::GetInstance().GetAudioCodec();
                if (codec) {
                    codec->EnableInput(false);
                }

                esp_pm_config_t pm_config = {
                    .max_freq_mhz = cpu_max_freq_,
                    .min_freq_mhz = 40,
                    .light_sleep_enable = true,
                };
                esp_pm_configure(&pm_config);
            }
        }
    }
    // Latch before invoking the callback so it can rearm the request with WakeUp().
    if (seconds_to_clock_ != -1 && in_sleep_mode_ && !in_clock_mode_ &&
        ticks_ >= seconds_to_clock_) {
        ESP_LOGI(TAG, "Entering clock mode");
        EnterClockMode();
    }
    if (seconds_to_shutdown_ != -1 && ticks_ >= seconds_to_shutdown_ && on_shutdown_request_ &&
        !shutdown_requested_) {
        shutdown_requested_ = true;
        on_shutdown_request_();
    }
}

void PowerSaveTimer::OnEnterClockMode(std::function<void()> callback) {
    on_enter_clock_mode_ = callback;
}

void PowerSaveTimer::OnExitClockMode(std::function<void()> callback) {
    on_exit_clock_mode_ = callback;
}

// Boards can replace the display handling with OnEnterClockMode/OnExitClockMode;
// the default keeps the feature working without per-board edits.
void PowerSaveTimer::EnterClockMode() {
    in_clock_mode_ = true;
    if (on_enter_clock_mode_) {
        on_enter_clock_mode_();
        return;
    }
    auto display = Board::GetInstance().GetDisplay();
    if (display != nullptr) {
        display->SetClockMode(true);
    }
}

void PowerSaveTimer::ExitClockMode() {
    if (!in_clock_mode_) {
        return;
    }
    in_clock_mode_ = false;
    if (on_exit_clock_mode_) {
        on_exit_clock_mode_();
        return;
    }
    auto display = Board::GetInstance().GetDisplay();
    if (display != nullptr) {
        display->SetClockMode(false);
    }
}

void PowerSaveTimer::WakeUp() {
    ticks_ = 0;
    shutdown_requested_ = false;
    ExitSleepMode();
}

void PowerSaveTimer::ExitSleepMode() {
    if (in_sleep_mode_) {
        ESP_LOGI(TAG, "Exiting power save mode");
        in_sleep_mode_ = false;

        if (cpu_max_freq_ != -1) {
            esp_pm_config_t pm_config = {
                .max_freq_mhz = cpu_max_freq_,
                .min_freq_mhz = cpu_max_freq_,
                .light_sleep_enable = false,
            };
            esp_pm_configure(&pm_config);

            // Enable wake word detection
            auto& app = Application::GetInstance();
            auto& audio_service = app.GetAudioService();
            if (is_wake_word_running_) {
                audio_service.EnableWakeWordDetection(true);
            }
        }

        // The clock stage never outlives sleep mode.
        ExitClockMode();

        if (on_exit_sleep_mode_) {
            on_exit_sleep_mode_();
        }
    }
}
