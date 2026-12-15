#ifndef _BOARD_CONFIG_H_
#define _BOARD_CONFIG_H_

#include <driver/gpio.h>

// Candis: ESP32-S31 with an AM214Q480480LK2 module (ST7801N QSPI AMOLED
// plus CST9220 touch), an ES8389 codec driving two NS4150B amplifiers from two
// ZTS6216 microphones, a TG28-ESP PMIC and an RX8130CE RTC.
//
// The Candis BSP owns the panel (QSPI bus, reset, TE, ALDO1 rail and the RGB565
// byte swap), the shared I2C bus, the TG28 rails and the ES8389 session. This
// board directory only adapts those to the XiaoZhi interfaces; README.md lists
// the ownership table and the parameters that still need hardware evidence.

// 480x480 QSPI AMOLED. The panel is mounted rotated by 180 degrees, which the
// BSP handles in MADCTL; XiaoZhi renders in the native orientation.
#define DISPLAY_WIDTH 480
#define DISPLAY_HEIGHT 480

// CST9220 interrupt line, active low. Reports are consumed only while it is
// asserted; see candis_touch.cc for why polling unconditionally is wrong.
#define TOUCH_INT_PIN GPIO_NUM_1

// 48 kHz, 64 BCLK per LRCK, MCLK = 256 * fs. Each 32-bit wire slot
// contains a 16-bit ADC and a 16-bit DAC sample. The AFE consumes M/R at 16 kHz.
#define AUDIO_INPUT_SAMPLE_RATE 16000
#define AUDIO_OUTPUT_SAMPLE_RATE 48000
#define AUDIO_INPUT_CHANNELS 2
#define AUDIO_OUTPUT_CHANNELS 2

// Timeout for one audio block, in milliseconds.
#define AUDIO_BLOCK_TIMEOUT_MS 120

// Board controls. BOOT is also the ROM download strap. The blue status LED is
// active low.
#define BOOT_BUTTON_GPIO GPIO_NUM_61
#define BUILTIN_LED_GPIO GPIO_NUM_37

// Battery and supply polling period, in milliseconds.
#define BATTERY_POLL_INTERVAL_MS 2000

// PWRON belongs to the TG28 PMU and reaches the SoC only through the open-drain interrupt
// line it shares with the RX8130CE RTC. There is no 32.768 kHz crystal on the board, so
// this pin is an interrupt input and nothing else.
#define PMU_INT_PIN GPIO_NUM_0

// Idle power saving, in seconds. The provisioning portal's sleep_mode, sleep_dim_min and
// sleep_off_min settings override both steps; these are the values used when the portal
// has not set them. Dimming keeps the wake word running, so a dimmed board still answers.
#define POWER_SAVE_DIM_SECONDS 60
#define POWER_SAVE_SHUTDOWN_SECONDS 600
#define POWER_SAVE_DIM_BRIGHTNESS 1

// How many polls may try to apply the board's 200 mA charge profile to a battery that was
// attached after startup. Each attempt samples the charger three times, so the retries stop
// instead of stalling the battery task for half a second on every poll.
#define CHARGE_PROFILE_ATTEMPTS 5

// Dock hot-plug monitor. The BSP owns the expansion bus (I2C1 on GPIO58/59), the
// descriptor EEPROM at 0x50 and the DC1SW rail; the board keeps the rail on and
// polls. An attach needs two equal answers and a detach three, DOCK_SETTLE_DELAY_MS
// apart, so a connector that is still scraping does not flap. A round whose
// transfer did not finish says nothing about the connector and backs the poll off
// after DOCK_FAULTS_BEFORE_BACKOFF of them in a row.
#define DOCK_POLL_IDLE_MS 250
#define DOCK_POLL_PRESENT_MS 500
#define DOCK_POLL_FAULT_MS 2000
#define DOCK_SETTLE_DELAY_MS 30
#define DOCK_ATTACH_ANSWERS 2
#define DOCK_DETACH_ANSWERS 3
#define DOCK_FAULTS_BEFORE_BACKOFF 3
// Bytes read from the descriptor EEPROM to prove the Dock is still there. The
// BSP allows up to 256; a short read keeps the presence check cheap.
#define DOCK_PRESENCE_READ_BYTES 8

#endif  // _BOARD_CONFIG_H_
