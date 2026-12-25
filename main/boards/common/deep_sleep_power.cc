#include "deep_sleep_power.h"

#include "settings.h"

#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <esp_err.h>
#include <esp_log.h>
#include <esp_sleep.h>
#include <sdkconfig.h>

#define TAG "DeepSleepPower"

bool IsDeepSleepPowerOffEnabled() {
    Settings settings("wifi", false);
    return settings.GetBool("deep_sleep", true);
}

bool TryPowerOffDeepSleep(gpio_num_t wake_button) {
    if (!IsDeepSleepPowerOffEnabled()) {
        return false;
    }
    // Guard the mask below: a negative or non-RTC GPIO would make the shift
    // undefined or arm a wake source that cannot fire.
    if (!GPIO_IS_VALID_GPIO(wake_button) || !rtc_gpio_is_valid_gpio(wake_button)) {
        ESP_LOGE(TAG, "invalid wake button (%d), not sleeping", wake_button);
        return false;
    }

#if SOC_PM_SUPPORT_EXT1_WAKEUP
    // The wake button is the only wake-capable control: without a wake source
    // the device could only come back on a power cycle. The RTC pulls stay
    // powered in deep sleep, unlike the IO_MUX ones (same as #2511).
    rtc_gpio_pullup_en(wake_button);
    rtc_gpio_pulldown_dis(wake_button);
#if CONFIG_IDF_TARGET_ESP32
    // Classic ESP32 only offers ALL_LOW; with one wake button it is the same
    // condition as ANY_LOW on the newer chips.
    esp_err_t err = esp_sleep_enable_ext1_wakeup(1ULL << wake_button, ESP_EXT1_WAKEUP_ALL_LOW);
#else
    esp_err_t err = esp_sleep_enable_ext1_wakeup(1ULL << wake_button, ESP_EXT1_WAKEUP_ANY_LOW);
#endif
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "GPIO wakeup failed (%s), not sleeping", esp_err_to_name(err));
        return false;
    }

    // Never returns.
    esp_deep_sleep_start();
    return true;
#else
    // No ext1 wake on this chip: refuse the sleep instead of powering off into
    // a device that can only come back on a power cycle.
    ESP_LOGE(TAG, "ext1 wake is not supported on this target, not sleeping");
    return false;
#endif
}
