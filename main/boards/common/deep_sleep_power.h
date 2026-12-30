#pragma once

#include <driver/gpio.h>

// Power-off deep sleep (web config key "deep_sleep", on by default so boards
// that already slept at power off keep doing it): enters real deep sleep with
// `wake_button` (typically the BOOT button, GPIO0) as the only wake source —
// the pattern merged for the lc-s3 board in PR #2511: pad pull configuration,
// ext1 wake on the button alone (ANY_LOW, or ALL_LOW on chips that only offer
// that — with one button it is the same condition), and a refusal to sleep when
// the wake source cannot be armed.

// Whether the web config wants the power-off stage to enter deep sleep. When
// false, power off only runs the board's own shutdown state (e.g. the display
// goes off) and the device stays awake.
bool IsDeepSleepPowerOffEnabled();

// Returns true when the device entered deep sleep (esp_deep_sleep_start() does
// not return). Returns false when the deep-sleep power-off is disabled in the
// web config or the wake source could not be enabled: the device stays awake.
bool TryPowerOffDeepSleep(gpio_num_t wake_button);
