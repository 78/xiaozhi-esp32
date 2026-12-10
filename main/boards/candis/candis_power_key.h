#pragma once

#include <driver/gpio.h>
#include <esp_err.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <tg28_esp.h>

#include <atomic>
#include <functional>
#include <mutex>

// PWRON belongs to the TG28 PMU and has no line to the SoC. The PMU reports the key on the
// open-drain interrupt line it shares with the RX8130CE RTC: a negative edge when the key
// goes down, a positive edge when it comes back up, and a long-press event once it has been
// held for the PMU's interrupt level. Charger and RTC events share the line. While it
// stays low the worker polls the key bits, leaving other consumers' flags latched.
//
// The two edges make the timing unambiguous, which is why no guard window is needed here:
// a press released before the long-press level is a short press, a hold to the level is a
// long press, and the six-second hold that switches the PMU off by itself never reaches this
// class. The PMU's short-press flag arrives on both edges and is therefore not used.
class CandisPowerKey {
public:
    using Callback = std::function<void()>;

    explicit CandisPowerKey(gpio_num_t irq_pin);
    ~CandisPowerKey();

    // Enables the key interrupts on the PMU, arms the line and starts the worker task.
    // Set the callbacks first: they are read from that task.
    esp_err_t Start();

    // A key press, before it is known whether it will become a long press.
    void OnPress(Callback callback) { on_press_ = std::move(callback); }
    // A press that was released before the PMU's long-press level.
    void OnShortPress(Callback callback) { on_short_press_ = std::move(callback); }
    // A press that reached the long-press level.
    void OnLongPress(Callback callback) { on_long_press_ = std::move(callback); }

    // Ask the PMU to switch the board off. The rails drop during the transfer, so a
    // successful call may never return. Any task may call it.
    esp_err_t RequestPowerOff();

private:
    static void TaskEntry(void* arg);
    static void IrqHandler(void* arg);
    void Run();
    esp_err_t TakeKeyEventsLocked(uint32_t& events);
    // Runs the callbacks for one batch of flags. Never holds the PMU lock, so a callback
    // may call back into this class.
    void Dispatch(uint32_t events);
    bool EnsurePmuLocked();

    gpio_num_t irq_pin_;
    // Guards pmu_ and every register access made through it.
    std::mutex pmu_mutex_;
    tg28_esp_t pmu_{};
    TaskHandle_t task_ = nullptr;
    std::atomic<bool> running_{false};
    uint32_t pending_key_events_ = 0;
    bool discard_startup_events_ = false;
    bool pressed_ = false;
    bool long_fired_ = false;
    Callback on_press_;
    Callback on_short_press_;
    Callback on_long_press_;
};
