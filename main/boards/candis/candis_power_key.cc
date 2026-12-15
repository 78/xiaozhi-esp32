#include "candis_power_key.h"

#include <driver/i2c_master.h>
#include <esp_check.h>
#include <esp_log.h>
#include <bsp/candis.h>

#include <cinttypes>
#include <utility>

namespace {
constexpr char kTag[] = "CandisPowerKey";
constexpr uint32_t kEdge = 1;
// Another interrupt source can hold GPIO0 low across several key presses.
constexpr TickType_t kHeldPoll = pdMS_TO_TICKS(50) + 1;
// The two edges and the long press. The short-press flag arrives on both edges, which is
// what made a time window necessary before the edges were used.
constexpr uint32_t kKeyEvents =
    TG28_ESP_IRQ_PWRON_RISING | TG28_ESP_IRQ_PWRON_FALLING | TG28_ESP_IRQ_PWRON_LONG;

uint32_t KeyEvents(const tg28_esp_irq_t& irq) {
    static_assert((kKeyEvents & ~0xff00U) == 0);
    return (uint32_t(irq.bank[1]) << 8) & kKeyEvents;
}
}  // namespace

CandisPowerKey::CandisPowerKey(gpio_num_t irq_pin) : irq_pin_(irq_pin) {}

CandisPowerKey::~CandisPowerKey() {
    if (task_ != nullptr) {
        gpio_isr_handler_remove(irq_pin_);
        running_.store(false, std::memory_order_release);
        vTaskDelete(task_);
        task_ = nullptr;
    }
    std::lock_guard<std::mutex> lock(pmu_mutex_);
    if (pmu_.device != nullptr) {
        tg28_esp_close(&pmu_);
    }
}

bool CandisPowerKey::EnsurePmuLocked() {
    if (pmu_.device != nullptr) {
        return true;
    }
    // The BSP owns the bus and keeps it alive for the application lifetime, so the handle
    // is borrowed rather than installed. CandisBattery reads the fuel gauge through its own
    // context on the same bus; the driver serialises the transfers, and neither context
    // writes a register the other one also writes.
    i2c_master_bus_handle_t bus = nullptr;
    if (i2c_master_get_bus_handle(BSP_I2C_NUM, &bus) != ESP_OK || bus == nullptr) {
        return false;
    }
    const tg28_esp_config_t config = TG28_ESP_CONFIG_DEFAULT();
    return tg28_esp_open(&pmu_, bus, &config) == ESP_OK;
}

esp_err_t CandisPowerKey::Start() {
    if (task_ != nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    {
        std::lock_guard<std::mutex> lock(pmu_mutex_);
        if (!EnsurePmuLocked()) {
            ESP_LOGW(kTag, "PMU unavailable; the power key stays disabled");
            return ESP_ERR_INVALID_STATE;
        }
        ESP_RETURN_ON_ERROR(tg28_esp_update_irq_events(&pmu_, kKeyEvents, true), kTag,
                            "enable the key interrupts");
        tg28_esp_irq_t enabled{};
        if (tg28_esp_read_irq_enable(&pmu_, &enabled) == ESP_OK) {
            const uint32_t mask = KeyEvents(enabled);
            if (mask != kKeyEvents) {
                ESP_LOGE(kTag, "PMU key interrupts read back 0x%06" PRIx32, mask);
                return ESP_ERR_INVALID_RESPONSE;
            }
            ESP_LOGI(kTag, "PMU interrupt enables read back 0x%06" PRIx32, mask);
        }
        // A key held across power-on belongs to the boot that just completed.
        uint32_t startup_events = 0;
        discard_startup_events_ = TakeKeyEventsLocked(startup_events) != ESP_OK;
        tg28_esp_power_key_t timing{};
        if (tg28_esp_read_power_key(&pmu_, &timing) == ESP_OK) {
            // Read only: the board's OTP timing is the verified one and is left alone.
            ESP_LOGI(kTag, "PWRON timing: on %u ms, long press %u ms, off %u ms", timing.on_ms,
                     timing.irq_ms, timing.off_ms);
        }
    }

    // The line is pulled up on the board and driven low by the PMU or the RTC.
    const gpio_config_t line = {
        .pin_bit_mask = BIT64(irq_pin_),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&line), kTag, "configure the PMU interrupt line");
    // The touch driver may already own the service.
    const esp_err_t service = gpio_install_isr_service(0);
    if (service != ESP_OK && service != ESP_ERR_INVALID_STATE) {
        return service;
    }

    running_.store(true, std::memory_order_release);
    if (xTaskCreate(TaskEntry, "candis_pwrkey", 3072, this, 5, &task_) != pdPASS) {
        running_.store(false, std::memory_order_release);
        task_ = nullptr;
        return ESP_ERR_NO_MEM;
    }
    const esp_err_t err = gpio_isr_handler_add(irq_pin_, IrqHandler, this);
    if (err != ESP_OK) {
        running_.store(false, std::memory_order_release);
        vTaskDelete(task_);
        task_ = nullptr;
        return err;
    }
    // A line that is already low at installation has no new falling edge to deliver.
    xTaskNotify(task_, kEdge, eSetBits);
    ESP_LOGI(kTag, "Armed: a press wakes, a short press is a click, a hold raises the long press");
    return ESP_OK;
}

esp_err_t CandisPowerKey::RequestPowerOff() {
    std::lock_guard<std::mutex> lock(pmu_mutex_);
    if (!EnsurePmuLocked()) {
        return ESP_ERR_INVALID_STATE;
    }
    // The component refuses power commands until the caller opts in.
    pmu_.allow_protection_changes = true;
    const esp_err_t err = tg28_esp_request_power(&pmu_, TG28_ESP_POWER_OFF);
    ESP_LOGI(kTag, "PMU power-off request: %s", esp_err_to_name(err));
    return err;
}

void CandisPowerKey::IrqHandler(void* arg) {
    auto* self = static_cast<CandisPowerKey*>(arg);
    BaseType_t woken = pdFALSE;
    if (self->task_ != nullptr) {
        xTaskNotifyFromISR(self->task_, kEdge, eSetBits, &woken);
    }
    portYIELD_FROM_ISR(woken);
}

void CandisPowerKey::TaskEntry(void* arg) { static_cast<CandisPowerKey*>(arg)->Run(); }

void CandisPowerKey::Run() {
    TickType_t wait = portMAX_DELAY;
    for (;;) {
        uint32_t bits = 0;
        xTaskNotifyWait(0, UINT32_MAX, &bits, wait);
        if (!running_.load(std::memory_order_acquire)) {
            break;
        }
        uint32_t events = 0;
        {
            std::lock_guard<std::mutex> lock(pmu_mutex_);
            if (TakeKeyEventsLocked(events) != ESP_OK) {
                // A failed transfer may already have reached the PMU and released GPIO0.
                wait = kHeldPoll;
                continue;
            }
        }
        if (!discard_startup_events_ && events) {
            Dispatch(events);
        }
        discard_startup_events_ = false;
        wait = gpio_get_level(irq_pin_) == 0 ? kHeldPoll : portMAX_DELAY;
    }
    vTaskDelete(nullptr);
}

esp_err_t CandisPowerKey::TakeKeyEventsLocked(uint32_t& events) {
    events = 0;
    tg28_esp_irq_t irq{};
    esp_err_t err = tg28_esp_read_irq(&pmu_, &irq);
    if (err != ESP_OK) {
        return err;
    }
    const uint32_t latched = KeyEvents(irq);
    if (latched) {
        pending_key_events_ |= latched;
        err = tg28_esp_ack_events(&pmu_, latched);
        if (err != ESP_OK) {
            return err;
        }
    }
    events = std::exchange(pending_key_events_, 0U);
    return ESP_OK;
}

void CandisPowerKey::Dispatch(uint32_t key) {
    if (key & TG28_ESP_IRQ_PWRON_FALLING) {
        pressed_ = true;
        long_fired_ = false;
        if (on_press_) {
            on_press_();
        }
    }
    // A long press that was already down before the key was watched has no press edge, and
    // must not switch the board off on its own.
    if ((key & TG28_ESP_IRQ_PWRON_LONG) && pressed_ && !long_fired_) {
        long_fired_ = true;
        if (on_long_press_) {
            on_long_press_();
        }
    }
    if (key & TG28_ESP_IRQ_PWRON_RISING) {
        const bool short_press = pressed_ && !long_fired_;
        pressed_ = false;
        long_fired_ = false;
        if (short_press && on_short_press_) {
            on_short_press_();
        }
    }
}
