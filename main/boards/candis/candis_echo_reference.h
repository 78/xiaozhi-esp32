#pragma once

#include <cstdint>

// Both signals are captured on the same LRCK edge. A negative reference
// offset is realized causally by delaying the microphone before both resamplers.
class CandisEchoReference {
public:
    static constexpr int kRate = 48000;
    static constexpr int kBlock = 480;
    bool Playing(const int16_t (&reference)[kBlock], bool capture_restart);
    int Align(int16_t (&mic)[kBlock], int16_t (&reference)[kBlock], int offset_frames);

private:
    static constexpr int kMaxDelay = kRate / 10;
    int tail_blocks_ = 0;
    int offset_ = 0;
    int position_ = 0;
    int16_t history_[kMaxDelay]{};
};
