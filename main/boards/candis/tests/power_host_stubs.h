#pragma once

#include <cstdint>

using esp_err_t = int;
constexpr int ESP_OK = 0, ESP_FAIL = -1, ESP_ERR_INVALID_STATE = 1, ESP_ERR_INVALID_RESPONSE = 2,
              ESP_ERR_NO_MEM = 3;
inline const char* esp_err_to_name(int) { return "status"; }
template <typename... Args>
void PowerTestLog(Args&&...) {}
#define ESP_LOGI PowerTestLog
#define ESP_LOGE PowerTestLog
#define ESP_LOGW PowerTestLog
#define ESP_RETURN_ON_ERROR(expr, tag, message) \
    do {                                        \
        if (auto err = (expr); err != ESP_OK)   \
            return err;                         \
    } while (0)

using i2c_master_bus_handle_t = void*;
using i2c_master_dev_handle_t = void*;
constexpr int BSP_I2C_NUM = 0;
int i2c_master_get_bus_handle(int port, i2c_master_bus_handle_t* bus);

using gpio_num_t = int;
struct gpio_config_t {
    uint64_t pin_bit_mask;
    int mode, pull_up_en, pull_down_en, intr_type;
};
constexpr int GPIO_MODE_INPUT = 1, GPIO_PULLUP_DISABLE = 0, GPIO_PULLDOWN_DISABLE = 0,
              GPIO_INTR_NEGEDGE = 2;
#define BIT64(pin) (uint64_t{1} << (pin))
inline int gpio_config(const gpio_config_t*) { return ESP_OK; }
inline int gpio_install_isr_service(int) { return ESP_OK; }
inline int gpio_isr_handler_add(int, void (*)(void*), void*) { return ESP_OK; }
inline void gpio_isr_handler_remove(int) {}
int gpio_get_level(int pin);

using BaseType_t = int;
using TickType_t = uint32_t;
using TaskHandle_t = void*;
constexpr int pdPASS = 1, pdFALSE = 0, eSetBits = 1;
constexpr TickType_t portMAX_DELAY = UINT32_MAX;
#define pdMS_TO_TICKS(ms) (ms)
#define portYIELD_FROM_ISR(woken) ((void)(woken))
int xTaskCreate(void (*entry)(void*), const char*, int, void* arg, int, TaskHandle_t* task);
void xTaskNotifyWait(uint32_t, uint32_t, uint32_t*, TickType_t);
void vTaskDelay(TickType_t);
inline void vTaskDelete(TaskHandle_t) {}
inline void xTaskNotify(TaskHandle_t, uint32_t, int) {}
inline void xTaskNotifyFromISR(TaskHandle_t, uint32_t, int, BaseType_t*) {}
