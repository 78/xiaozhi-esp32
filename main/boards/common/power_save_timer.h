#pragma once

#include <functional>

#include <driver/gpio.h>
#include <esp_pm.h>
#include <esp_timer.h>

class PowerSaveTimer {
public:
    PowerSaveTimer(int cpu_max_freq, int seconds_to_sleep = 20, int seconds_to_shutdown = -1);
    ~PowerSaveTimer();

    // A disabled-to-enabled transition starts a fresh idle cycle. Re-enabling an
    // already enabled timer leaves the current countdown and request unchanged.
    void SetEnabled(bool enabled);
    // Set before enabling the timer. Called on the esp_timer task; must not block.
    // An inhibited tick wakes an already sleeping board and resets its idle cycle.
    void SetSleepInhibitCallback(std::function<bool()> callback);
    void OnEnterSleepMode(std::function<void()> callback);
    void OnExitSleepMode(std::function<void()> callback);
    // Called at most once per idle cycle, on the esp_timer task. WakeUp(), a
    // disabled-to-enabled transition, or activity resetting the countdown
    // exits sleep mode and rearms the request. A callback that declines a
    // request must own any retry or explicitly start a new idle cycle;
    // returning does not retry.
    void OnShutdownRequest(std::function<void()> callback);
    // Opt-in power-off stage: after the shutdown request callback, try to enter
    // real deep sleep woken by `wake_button` (typically the BOOT button) when
    // the web config enables "deep_sleep". Off by default — boards that never
    // call this keep their own shutdown behavior.
    void SetDeepSleepOnShutdown(gpio_num_t wake_button);
    // Reset the idle countdown and shutdown request, and exit sleep mode if active.
    void WakeUp();

private:
    void PowerSaveCheck();
    void ApplySettings();
    void ExitSleepMode();

    esp_timer_handle_t power_save_timer_ = nullptr;
    bool enabled_ = false;
    bool in_sleep_mode_ = false;
    bool is_wake_word_running_ = false;
    bool shutdown_requested_ = false;
    int ticks_ = 0;
    int cpu_max_freq_;
    int default_seconds_to_sleep_;
    int default_seconds_to_shutdown_;
    int seconds_to_sleep_;
    int seconds_to_shutdown_;
    gpio_num_t deep_sleep_wake_button_ = GPIO_NUM_NC;

    std::function<void()> on_enter_sleep_mode_;
    std::function<bool()> sleep_inhibit_callback_;
    std::function<void()> on_exit_sleep_mode_;
    std::function<void()> on_shutdown_request_;
};
