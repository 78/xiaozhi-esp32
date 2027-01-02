// SPDX-License-Identifier: Apache-2.0
#include "candis_usb_console.h"

#include <esp_check.h>
#include <esp_mac.h>
#include <esp_rom_sys.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_vfs.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/stream_buffer.h>
#include <freertos/task.h>
#include <hal/usb_utmi_ll.h>
#include <tinyusb.h>
#include <tinyusb_cdc_acm.h>
#include <tinyusb_default_config.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <mutex>

namespace {
constexpr char kTag[] = "CandisUsb";
constexpr char kPath[] = "/dev/candis-cdc";
constexpr auto kPort = TINYUSB_CDC_ACM_0;
constexpr uint32_t kService = 1;
constexpr uint32_t kRestart = 2;
constexpr uint32_t kDownload = 4;
constexpr uint32_t kNewSession = 8;

// Both esptool reset strategies hold one opposing phase and swap to the
// other. Commit the request only when the host subsequently releases both.
class LineSequence {
public:
    uint32_t Observe(bool dtr, bool rts, int64_t now) {
        unsigned line = (dtr ? 1U : 0U) | (rts ? 2U : 0U);
        if (line == last_) {
            return 0;
        }
        const auto previous = last_;
        last_ = line;
        if (line == 0) {
            auto held = now - phase_time_;
            bool download = swapped_ && held <= 500000;
            bool restart = app_pulse_ && previous == 2 && held >= 40000 && held <= 500000;
            *this = {};
            return download ? kDownload : (restart ? kRestart : 0);
        }
        app_pulse_ = previous == 0 && line == 2;
        if (line == 3) {
            swapped_ = false;
        } else {
            auto held = now - phase_time_;
            swapped_ = phase_ && line != phase_ && held >= 40000 && held <= 1500000;
            phase_ = line;
            phase_time_ = now;
        }
        return 0;
    }

private:
    unsigned last_{};
    unsigned phase_{};
    int64_t phase_time_{};
    bool swapped_{};
    bool app_pulse_{};
};

char language_id[] = {0x09, 0x04};
char serial_number[13]{};
const char* strings[] = {language_id, "Espressif Systems", "Candis", serial_number,
                         "Candis CDC Console"};
LineSequence sequence;
bool dtr_asserted;
std::atomic<uint32_t> console_opens{0};
int64_t started_at;
TaskHandle_t worker;
StreamBufferHandle_t output;
std::mutex output_mutex;
QueueHandle_t input;
std::mutex io_mutex;
bool running;

void OnDeviceEvent(tinyusb_event_t* event, void*) {
    if (event->id == TINYUSB_EVENT_ATTACHED || event->id == TINYUSB_EVENT_DETACHED) {
        sequence = {};
        dtr_asserted = false;
        xTaskNotify(worker, kNewSession, eSetBits);
    }
}

void OnLineState(int, cdcacm_event_t* event) {
    auto& state = event->line_state_changed_data;
    if (state.dtr && !dtr_asserted) {
        ++console_opens;
    }
    dtr_asserted = state.dtr;
    const int64_t now = esp_timer_get_time();
    auto action = sequence.Observe(state.dtr, state.rts, now);
    // Some terminals pulse RTS when opening a newly enumerated port.
    if (action == kRestart && now - started_at < 1500000) {
        action = 0;
    }
    xTaskNotify(worker, action | kService, eSetBits);
}

void OnLineCoding(int, cdcacm_event_t* event) {
    auto* coding = event->line_coding_changed_data.p_line_coding;
    if (coding && coding->bit_rate == 1200) {
        xTaskNotify(worker, kDownload, eSetBits);
    }
}

void OnRx(int, cdcacm_event_t*) { xTaskNotify(worker, kService, eSetBits); }

// Stdio may be called by TinyUSB itself. Keep it independent of the PHY,
// including during detach. Full output buffers drop new logs without blocking.
ssize_t Write(void*, int, const void* bytes, size_t length) {
    std::lock_guard guard(output_mutex);
    if (length && xStreamBufferSend(output, bytes, length, 0)) {
        xTaskNotify(worker, kService, eSetBits);
    }
    return length;
}

ssize_t Read(void*, int, void* bytes, size_t length) {
    size_t n = 0;
    auto* dst = static_cast<uint8_t*>(bytes);
    while (n < length && xQueueReceive(input, dst + n, 0) == pdTRUE) {
        ++n;
    }
    if (n || !length) {
        if (n) {
            xTaskNotify(worker, kService, eSetBits);
        }
        return n;
    }
    errno = EAGAIN;
    return -1;
}

esp_err_t RegisterStreams() {
    static const esp_vfs_fs_ops_t ops = {
        .write_p = Write,
        .read_p = Read,
        .open_p = [](void*, const char*, int, int) { return 0; },
        .close_p = [](void*, int) { return 0; },
        .fstat_p =
            [](void*, int, struct stat* st) {
                *st = {};
                st->st_mode = S_IFCHR;
                return 0;
            },
    };
    return esp_vfs_register_fs(kPath, &ops, ESP_VFS_FLAG_STATIC | ESP_VFS_FLAG_CONTEXT_PTR,
                               nullptr);
}

// Consume only the probe line. Forward mismatches, including their held prefix,
// to stdin and wait for a newline before recognizing another probe.
class PingLine {
public:
    size_t HeldBytes() const { return passthrough_ ? 0 : matched_; }

    bool Push(uint8_t byte) {
        constexpr char command[] = "ping\r";
        if (!passthrough_) {
            if (byte == '\n' && (matched_ == 4 || matched_ == 5)) {
                matched_ = 0;
                return true;
            }
            if (matched_ < sizeof(command) - 1 && byte == command[matched_]) {
                ++matched_;
                return false;
            }
            for (size_t i = 0; i < matched_; ++i) {
                xQueueSend(input, &command[i], 0);
            }
            matched_ = 0;
        }
        xQueueSend(input, &byte, 0);
        passthrough_ = byte != '\n';
        return false;
    }

private:
    size_t matched_{};
    bool passthrough_{};
};

void StopUsb() {
    std::lock_guard guard(io_mutex);
    if (!running) {
        return;
    }
    running = false;
    tinyusb_driver_uninstall();
    tinyusb_cdcacm_deinit(kPort);
    usb_utmi_ll_reset_register();
    usb_utmi_ll_enable_bus_clock(false);
    vTaskDelay(pdMS_TO_TICKS(20) + 1);
}

void Service(void*) {
    PingLine parser;
    unsigned replies = 0;
    bool at_line_start = true;
    TickType_t wait = portMAX_DELAY;
    for (;;) {
        uint32_t flags = 0;
        xTaskNotifyWait(0, UINT32_MAX, &flags, wait);
        wait = portMAX_DELAY;
        if (flags & kNewSession) {
            parser = {};
            replies = 0;
            at_line_start = true;
            xQueueReset(input);
        }
        std::unique_lock guard(io_mutex);
        if (!running) {
            continue;
        }
        if (flags & (kRestart | kDownload)) {
            guard.unlock();
            // Complete the control transfer in the TinyUSB task before detaching.
            vTaskDelay(pdMS_TO_TICKS(50) + 1);
            if (flags & kDownload) {
                StopUsb();
                LP_SYS.sys_ctrl.force_download_boot = 1;
                esp_rom_software_reset_system();
                abort();
            }
            esp_restart();
        }

        if (!tud_ready()) {
            continue;
        }

        // Backpressure additional input until all replies from this batch fit.
        size_t space = uxQueueSpacesAvailable(input);
        size_t capacity = space > parser.HeldBytes() ? space - parser.HeldBytes() : 0;
        if (!replies && capacity) {
            uint8_t bytes[64];
            size_t count = 0;
            tinyusb_cdcacm_read(kPort, bytes, std::min(sizeof(bytes), capacity), &count);
            for (size_t i = 0; i < count; ++i) {
                replies += parser.Push(bytes[i]);
            }
        }

        // Reply even if the host leaves both modem lines idle. A probe must
        // not need the reset/download handshake. Keep each reply on its own line.
        constexpr char response[] = "\npong\n";
        size_t room = tud_cdc_n_write_available(kPort);
        while (replies) {
            auto* reply = response + (at_line_start ? 1 : 0);
            size_t size = at_line_start ? sizeof(response) - 2 : sizeof(response) - 1;
            if (room < size || tinyusb_cdcacm_write_queue(
                                   kPort, reinterpret_cast<const uint8_t*>(reply), size) != size) {
                break;
            }
            at_line_start = true;
            --replies;
            room -= size;
        }
        const bool log_reader = tud_cdc_n_connected(kPort);
        size_t length = 0;
        if (log_reader && room && !replies) {
            uint8_t bytes[256];
            length = xStreamBufferReceive(output, bytes, std::min(sizeof(bytes), room), 0);
            if (length) {
                size_t sent = tinyusb_cdcacm_write_queue(kPort, bytes, length);
                if (sent) {
                    at_line_start = bytes[sent - 1] == '\n';
                }
            }
        }
        tud_cdc_n_write_flush(kPort);
        if (length || (!room && log_reader && xStreamBufferBytesAvailable(output)) || replies ||
            (capacity && tud_cdc_n_available(kPort))) {
            wait = pdMS_TO_TICKS(5) + 1;
        }
    }
}
esp_err_t InstallDevice() {
    started_at = esp_timer_get_time();
    sequence = {};
    tinyusb_config_t usb = TINYUSB_DEFAULT_CONFIG(OnDeviceEvent);
    usb.descriptor.string = strings;
    usb.descriptor.string_count = sizeof(strings) / sizeof(strings[0]);
    const tinyusb_config_cdcacm_t cdc = {
        .cdc_port = kPort,
        .callback_rx = OnRx,
        .callback_rx_wanted_char = nullptr,
        .callback_line_state_changed = OnLineState,
        .callback_line_coding_changed = OnLineCoding,
    };
    ESP_RETURN_ON_ERROR(tinyusb_cdcacm_init(&cdc), kTag, "initialize CDC ACM");
    auto err = tinyusb_driver_install(&usb);
    if (err != ESP_OK) {
        tinyusb_cdcacm_deinit(kPort);
    }
    return err;
}

esp_err_t Initialize() {
    uint8_t mac[6];
    ESP_RETURN_ON_ERROR(esp_read_mac(mac, ESP_MAC_EFUSE_FACTORY), kTag, "read USB identity");
    snprintf(serial_number, sizeof(serial_number), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1],
             mac[2], mac[3], mac[4], mac[5]);

    // Hold off the worker until every handle and callback is published.
    std::lock_guard guard(io_mutex);
    output = xStreamBufferCreate(4096, 1);
    input = xQueueCreate(512, sizeof(uint8_t));
    esp_err_t err = ESP_ERR_NO_MEM;
    if (output && input &&
        xTaskCreate(Service, "candis_cdc", 4096, nullptr, 5, &worker) == pdPASS) {
        err = esp_register_shutdown_handler(StopUsb);
        if (err == ESP_OK) {
            err = InstallDevice();
            if (err != ESP_OK) {
                esp_unregister_shutdown_handler(StopUsb);
            }
        }
    }

    if (err != ESP_OK) {
        if (worker) {
            vTaskDelete(worker);
            worker = nullptr;
        }
        if (input) {
            vQueueDelete(input);
        }
        if (output) {
            vStreamBufferDelete(output);
        }
        return err;
    }
    // Keep download handover and the probe available even on stdio failure.
    running = true;
    xTaskNotify(worker, kService, eSetBits);
    ESP_RETURN_ON_ERROR(RegisterStreams(), kTag, "register CDC console");
    bool in_ok = freopen(kPath, "r", stdin) != nullptr;
    bool out_ok = freopen(kPath, "w", stdout) != nullptr;
    bool err_ok = freopen(kPath, "w", stderr) != nullptr;
    return in_ok && out_ok && err_ok ? ESP_OK : ESP_FAIL;
}
}  // namespace

esp_err_t InitializeUsbConsole() {
    static const esp_err_t status = Initialize();
    return status;
}

uint32_t CandisUsbConsoleOpenCount() { return console_opens.load(); }
