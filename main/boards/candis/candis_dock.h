#ifndef CANDIS_DOCK_H
#define CANDIS_DOCK_H

#include <esp_err.h>

#include <atomic>
#include <mutex>

#include <bsp/candis_baseboard.h>
#include <bsp/candis_dock.h>
#include <bsp/candis_power.h>

// Watches the expansion connector for a Candis Dock and its two module seats.
//
// The BSP owns the expansion bus (I2C1 on GPIO58/59), the descriptor EEPROM at
// 0x50 and the DC1SW rail. This class keeps that rail on for the whole session so
// a Dock attached while the board runs is powered as soon as the connectors
// meet, polls for a Dock, opens a BSP session while one is identified and reports
// what it finds. It never touches the display, the audio session or the
// conversation path, so a Dock may come and go at any time.
//
// Answers are settled the way the verified Candis firmware settles them: an
// attach needs two equal answers DOCK_SETTLE_DELAY_MS apart, a detach three, and
// a round whose transfer did not finish says nothing about the connector and
// only backs the poll off.
class CandisDock {
public:
    enum class Presence {
        // Nobody answers at the descriptor address.
        kAbsent,
        // Something answers, but its descriptor is blank or names another board.
        kUnidentified,
        // A Dock with a valid descriptor; a BSP session is open.
        kIdentified,
    };

    // Claims the DC1SW rail and starts the monitor. A failure only disables Dock
    // support: the board keeps running without it.
    esp_err_t Start();
    // Stops the monitor, closes the BSP session and releases the rail.
    void Stop();

    Presence presence() const { return presence_.load(std::memory_order_acquire); }
    // A copy of the last valid descriptor; false unless a Dock is identified.
    bool identity(candis_baseboard_info_t* out) const;
    // Index 0 reports an ACK at 0x51, index 1 at 0x52 on the shared bus.
    // Physical slot and module identity cannot be inferred from an ACK.
    bool seat_present(int index) const;

    static const char* Describe(Presence presence);

private:
    static void TaskEntry(void* arg);
    void Run();
    void Round();

    // One poll of the connector while no session is open. False means the round
    // produced no answer, so the announced state must not change.
    bool PollState(candis_capability_state_t* state, candis_baseboard_info_t* identity);
    // Repeats the poll until DOCK_ATTACH_ANSWERS or DOCK_DETACH_ANSWERS equal
    // answers are seen; `count` counts the answer already seen.
    bool ConfirmState(candis_capability_state_t expected, unsigned count);
    bool ConfirmDetach();

    void OpenSession(const candis_baseboard_info_t& identity);
    bool CloseSession();
    void PollSeats();
    bool ConfirmSeats(const candis_dock_module_scan_t& expected, unsigned count);
    void Announce(Presence presence, const candis_baseboard_info_t* identity);
    void NoteFault(esp_err_t err);

    candis_expansion_power_handle_t lease_ = nullptr;
    std::atomic<Presence> presence_{Presence::kAbsent};
    std::atomic<bool> seat_[2]{{false}, {false}};
    std::atomic<bool> running_{false};
    std::atomic<bool> exited_{false};
    std::atomic<unsigned> faults_{0};

    mutable std::mutex state_mutex_;
    candis_baseboard_info_t identity_{};
    bool session_open_ = false;
    bool release_pending_ = false;
    int64_t last_fault_log_us_ = 0;
};

#endif  // CANDIS_DOCK_H
