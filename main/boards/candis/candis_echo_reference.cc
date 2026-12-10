#include "candis_echo_reference.h"

#include <algorithm>
#include <cstdlib>
#include <iterator>

bool CandisEchoReference::Playing(const int16_t (&reference)[kBlock], bool capture_restart) {
    if (capture_restart) {
        offset_ = 0;
        position_ = 0;
        tail_blocks_ = 0;
    }
    if (std::any_of(std::begin(reference), std::end(reference),
                    [](int16_t v) { return v < -12 || v > 12; })) {
        tail_blocks_ = 12;
        return true;
    }
    if (!tail_blocks_)
        return false;
    --tail_blocks_;
    return true;
}

int CandisEchoReference::Align(int16_t (&mic)[kBlock], int16_t (&reference)[kBlock],
                               int offset_frames) {
    const int offset = std::clamp(offset_frames, -kMaxDelay, kMaxDelay);
    const int delay = std::abs(offset);
    if (offset_ != offset) {
        std::fill_n(history_, delay, 0);
        offset_ = offset;
        position_ = 0;
    }
    if (!delay)
        return 0;
    int16_t* samples = offset < 0 ? mic : reference;
    for (int i = 0; i < kBlock; ++i) {
        std::swap(samples[i], history_[position_]);
        if (++position_ == delay)
            position_ = 0;
    }
    return offset;
}
