#include "candis_dock.h"

#include "config.h"

#include <esp_log.h>
#include <esp_timer.h>
#include <bsp/candis_power.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#define TAG "CandisDock"

namespace {
constexpr uint32_t kTaskStackBytes = 4096;
constexpr UBaseType_t kTaskPriority = 2;
// A failing bus says nothing about the connector, so its errors are rate limited
// instead of filling the console with one line per poll.
constexpr int64_t kFaultLogIntervalUs = 2'000'000;

}  // namespace

const char* CandisDock::Describe(Presence presence) {
    switch (presence) {
        case Presence::kAbsent:
            return "absent";
        case Presence::kUnidentified:
            return "unidentified";
        case Presence::kIdentified:
            return "identified";
    }
    return "unknown";
}

esp_err_t CandisDock::Start() {
    if (running_.exchange(true, std::memory_order_acq_rel)) {
        return ESP_ERR_INVALID_STATE;
    }

    exited_.store(false, std::memory_order_release);

    if (xTaskCreate(TaskEntry, "candis_dock", kTaskStackBytes, this, kTaskPriority, nullptr) !=
        pdPASS) {
        running_.store(false, std::memory_order_release);
        exited_.store(true, std::memory_order_release);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void CandisDock::Stop() {
    if (!running_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    // The monitor closes the session and releases the rail on its way out.
    while (!exited_.load(std::memory_order_acquire)) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

bool CandisDock::identity(candis_baseboard_info_t* out) const {
    if (out == nullptr || presence_.load(std::memory_order_acquire) != Presence::kIdentified) {
        return false;
    }
    std::lock_guard<std::mutex> lock(state_mutex_);
    *out = identity_;
    return true;
}

bool CandisDock::seat_present(int index) const {
    if (index < 0 || index > 1) {
        return false;
    }
    return seat_[index].load(std::memory_order_acquire);
}

void CandisDock::TaskEntry(void* arg) { static_cast<CandisDock*>(arg)->Run(); }

void CandisDock::Run() {
    // The monitor owns its rail lease. Retry startup after contention with HMI or audio.
    while (running_.load(std::memory_order_acquire)) {
        esp_err_t err = candis_expansion_power_unclaim(&lease_);
        if (err == ESP_OK) {
            err = candis_expansion_power_claim(true, &lease_);
        }
        if (err == ESP_OK) {
            break;
        }
        NoteFault(err);
        vTaskDelay(pdMS_TO_TICKS(DOCK_POLL_FAULT_MS));
    }
    while (running_.load(std::memory_order_acquire)) {
        Round();

        const bool faulted = faults_.load(std::memory_order_relaxed) >= DOCK_FAULTS_BEFORE_BACKOFF;
        const bool present = presence_.load(std::memory_order_acquire) == Presence::kIdentified;
        const TickType_t period = pdMS_TO_TICKS(faulted   ? DOCK_POLL_FAULT_MS
                                                : present ? DOCK_POLL_PRESENT_MS
                                                          : DOCK_POLL_IDLE_MS);
        vTaskDelay(period);
    }

    while (!CloseSession()) {
        vTaskDelay(pdMS_TO_TICKS(DOCK_POLL_FAULT_MS));
    }
    while (lease_ && candis_expansion_power_unclaim(&lease_) != ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(DOCK_POLL_FAULT_MS));
    }
    presence_.store(Presence::kAbsent, std::memory_order_release);
    exited_.store(true, std::memory_order_release);
    vTaskDelete(nullptr);
}

void CandisDock::Round() {
    if (release_pending_ && !CloseSession()) {
        return;
    }
    if (session_open_) {
        uint8_t probe[DOCK_PRESENCE_READ_BYTES];
        if (candis_dock_read_eeprom(probe, sizeof(probe)) == ESP_OK) {
            faults_.store(0, std::memory_order_relaxed);
            PollSeats();
            return;
        }

        // A Dock that is pulled off stops answering at once, while contacts that
        // are still scraping may answer every other probe.
        if (!ConfirmDetach()) {
            return;
        }
        if (!CloseSession()) {
            return;
        }

        // Only the connector may change what is announced, so ask it again now
        // that the session no longer holds the bus.
        candis_capability_state_t state = CANDIS_CAPABILITY_NOT_PRESENT;
        candis_baseboard_info_t detected = {};
        if (!PollState(&state, &detected)) {
            return;
        }
        if (state == CANDIS_CAPABILITY_PRESENT) {
            // The bus glitched rather than the Dock leaving.
            OpenSession(detected);
            return;
        }
        Announce(
            state == CANDIS_CAPABILITY_UNSUPPORTED ? Presence::kUnidentified : Presence::kAbsent,
            nullptr);
        return;
    }

    candis_capability_state_t state = CANDIS_CAPABILITY_NOT_PRESENT;
    candis_baseboard_info_t detected = {};
    if (!PollState(&state, &detected)) {
        return;
    }

    const Presence current = presence_.load(std::memory_order_acquire);
    switch (state) {
        case CANDIS_CAPABILITY_PRESENT:
            if (ConfirmState(state, DOCK_ATTACH_ANSWERS)) {
                OpenSession(detected);
            }
            break;
        case CANDIS_CAPABILITY_UNSUPPORTED:
            // A blank descriptor is read again on every attach, so a Dock that is
            // programmed later is picked up without a restart.
            if (current != Presence::kUnidentified && ConfirmState(state, DOCK_ATTACH_ANSWERS)) {
                Announce(Presence::kUnidentified, nullptr);
            }
            break;
        case CANDIS_CAPABILITY_NOT_PRESENT:
            if (current != Presence::kAbsent && ConfirmState(state, DOCK_DETACH_ANSWERS)) {
                Announce(Presence::kAbsent, nullptr);
            }
            break;
        default:
            // Another client owns the Dock session; leave the announced state alone.
            break;
    }
}

bool CandisDock::PollState(candis_capability_state_t* state, candis_baseboard_info_t* identity) {
    const esp_err_t err = candis_dock_get_state(state, identity);
    if (err == ESP_OK) {
        faults_.store(0, std::memory_order_relaxed);
        return true;
    }
    // The bus or the controller failed, or another client holds the session: this
    // round says nothing about the connector.
    NoteFault(err);
    return false;
}

bool CandisDock::ConfirmState(candis_capability_state_t expected, unsigned count) {
    for (unsigned answer = 1; answer < count; ++answer) {
        vTaskDelay(pdMS_TO_TICKS(DOCK_SETTLE_DELAY_MS));
        candis_capability_state_t state = CANDIS_CAPABILITY_NOT_PRESENT;
        candis_baseboard_info_t detected = {};
        if (!PollState(&state, &detected) || state != expected) {
            return false;
        }
    }
    return true;
}

bool CandisDock::ConfirmDetach() {
    uint8_t probe[DOCK_PRESENCE_READ_BYTES];
    for (unsigned answer = 1; answer < DOCK_DETACH_ANSWERS; ++answer) {
        vTaskDelay(pdMS_TO_TICKS(DOCK_SETTLE_DELAY_MS));
        if (candis_dock_read_eeprom(probe, sizeof(probe)) == ESP_OK) {
            return false;
        }
    }
    return true;
}

void CandisDock::OpenSession(const candis_baseboard_info_t& identity) {
    candis_baseboard_info_t opened = identity;
    // The rail is already on through this board's lease, so the Dock component
    // must not manage it.
    const esp_err_t err = candis_dock_open(false, &opened);
    if (err != ESP_OK) {
        release_pending_ = true;
        NoteFault(err);
        return;
    }

    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        identity_ = opened;
        session_open_ = true;
    }
    faults_.store(0, std::memory_order_relaxed);
    Announce(Presence::kIdentified, &opened);
    PollSeats();
}

bool CandisDock::CloseSession() {
    if (!session_open_ && !release_pending_) {
        return true;
    }
    const esp_err_t err = candis_dock_close();
    if (err != ESP_OK) {
        release_pending_ = true;
        NoteFault(err);
        return false;
    }
    release_pending_ = false;
    std::lock_guard<std::mutex> lock(state_mutex_);
    session_open_ = false;
    identity_ = {};
    seat_[0].store(false, std::memory_order_release);
    seat_[1].store(false, std::memory_order_release);
    return true;
}

void CandisDock::PollSeats() {
    candis_baseboard_info_t identity;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        identity = identity_;
    }

    candis_dock_module_scan_t scan = {};
    if (candis_dock_probe_modules(&identity, &scan) != ESP_OK) {
        // A seat probe that does not finish says nothing about the seats.
        return;
    }

    const bool observed[2] = {scan.address_51, scan.address_52};
    bool attaching = false;
    bool changed = false;
    for (int seat = 0; seat < 2; ++seat) {
        const bool before = seat_[seat].load(std::memory_order_acquire);
        if (observed[seat] != before) {
            changed = true;
            attaching = attaching || observed[seat];
        }
    }
    if (!changed || !ConfirmSeats(scan, attaching ? DOCK_ATTACH_ANSWERS : DOCK_DETACH_ANSWERS)) {
        return;
    }

    for (int seat = 0; seat < 2; ++seat) {
        const bool before = seat_[seat].load(std::memory_order_acquire);
        if (before == observed[seat]) {
            continue;
        }
        seat_[seat].store(observed[seat], std::memory_order_release);
        ESP_LOGI(TAG, "Dock module address 0x%02x %s", seat == 0 ? 0x51 : 0x52,
                 observed[seat] ? "responding" : "no longer responding");
    }
}

bool CandisDock::ConfirmSeats(const candis_dock_module_scan_t& expected, unsigned count) {
    candis_baseboard_info_t identity;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        identity = identity_;
    }

    for (unsigned answer = 1; answer < count; ++answer) {
        vTaskDelay(pdMS_TO_TICKS(DOCK_SETTLE_DELAY_MS));
        candis_dock_module_scan_t scan = {};
        if (candis_dock_probe_modules(&identity, &scan) != ESP_OK ||
            scan.address_51 != expected.address_51 || scan.address_52 != expected.address_52) {
            return false;
        }
    }
    return true;
}

void CandisDock::Announce(Presence presence, const candis_baseboard_info_t* identity) {
    presence_.store(presence, std::memory_order_release);

    switch (presence) {
        case Presence::kIdentified: {
            if (identity == nullptr) {
                return;
            }
            ESP_LOGI(TAG, "Dock attached: %s, hardware revision 0x%04x, format 0x%04x",
                     identity->name, identity->hardware_revision, identity->format_revision);
            candis_dock_speaker_channel_t channel = CANDIS_DOCK_SPEAKER_LEFT;
            if (candis_dock_get_speaker_channel(identity, &channel) == ESP_OK) {
                // The codec writes the same signal to both PCM slots, so CN3 plays
                // the conversation whichever slot the Dock routes to it.
                ESP_LOGI(TAG, "Dock CN3 speaker carries the %s PCM slot",
                         channel == CANDIS_DOCK_SPEAKER_LEFT ? "left" : "right");
            }
            break;
        }
        case Presence::kUnidentified:
            ESP_LOGW(TAG,
                     "Something answers at the Dock descriptor address but is not a Candis Dock");
            break;
        case Presence::kAbsent:
            ESP_LOGI(TAG, "Dock detached");
            break;
    }
}

void CandisDock::NoteFault(esp_err_t err) {
    const unsigned rounds = faults_.fetch_add(1, std::memory_order_relaxed) + 1;
    const int64_t now = esp_timer_get_time();
    if (now - last_fault_log_us_ < kFaultLogIntervalUs) {
        return;
    }
    last_fault_log_us_ = now;
    ESP_LOGW(TAG, "Dock probe did not complete: %s (round %u)", esp_err_to_name(err), rounds);
}
