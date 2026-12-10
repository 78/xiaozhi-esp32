#pragma once

// Candis voice profile. Delays use milliseconds, percentages use whole numbers.
namespace CandisVoiceDefaults {
inline constexpr int kWakeThresholdPercent = 55;  // 0 uses the WakeNet model default.
inline constexpr int kNlpLevel = 0;
inline constexpr int kTargetFloorRms = 900;
inline constexpr int kMaxMicGain = 12;
inline constexpr int kMicrophone = 0;  // 0: fused, 1: MIC1, 2: MIC2.
inline constexpr int kIdleDenoise = 1;
inline constexpr int kAutomaticDelay = 1;
inline constexpr int kDelayMs = 1;
inline constexpr int kLeadMs = 3;
inline constexpr int kReferencePercent = 150;
inline constexpr int kPlaybackPercent = 75;
}  // namespace CandisVoiceDefaults
