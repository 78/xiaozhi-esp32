#ifndef VOICE_COMMAND_H
#define VOICE_COMMAND_H

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct VoiceCommandSpec {
    std::string name;
    std::string pronunciation;
    std::vector<uint16_t> tokens;
    float sensitivity_offset = 0.0f;
    float threshold = -100.0f;
    bool enabled = true;
};

struct VoiceCommand {
    // Unique command identifier (also logged when triggered, e.g. "sit_down" or "坐下").
    std::string name;

    // Space-separated toneless Mandarin pinyin (e.g. "zuo xia") and/or uppercase English
    // ARPAbet phonemes (e.g. "S IH T D AW N"), parsed by xz_wake_parse_pronunciation().
    std::string pronunciation;

    // Optional direct Uni448 token IDs; takes precedence over `pronunciation` when non-empty.
    std::vector<uint16_t> tokens;

    // Per-command sensitivity offset added to the threshold:
    //   0.0f  = default auto-calibrated threshold
    //  <0.0f  = more sensitive (easier to trigger, e.g. -0.3f)
    //  >0.0f  = stricter (fewer false triggers, e.g. +0.3f)
    float sensitivity_offset = 0.0f;

    // Optional explicit decoder threshold override. Leave <= -90.0f for auto-calibration.
    float threshold = -100.0f;

    // Whether this command is enabled while the device is idle.
    bool enabled = true;

    // Executed on the main task via Application::Schedule() when recognized in idle state.
    std::function<void()> callback;

    VoiceCommandSpec ToSpec() const {
        return {name, pronunciation, tokens, sensitivity_offset, threshold, enabled};
    }
};

#endif
