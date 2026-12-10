#include "candis_echo_reference.h"
#include "candis_microphones.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <random>
#include <vector>

namespace {
constexpr int B = CandisEchoReference::kBlock;
void alignment(int offset) {
    CandisEchoReference echo;
    int16_t mic[B], ref[B];
    auto sample = [](int i) { return static_cast<int16_t>(1 + i % 14000); };
    for (int run = 0; run < 2; ++run) {
        for (int block = 0; block < 22; ++block) {
            for (int i = 0; i < B; ++i) {
                mic[i] = sample(block * B + i);
                ref[i] = -mic[i];
            }
            assert(echo.Playing(ref, block == 0));
            assert(echo.Align(mic, ref, offset) == offset);
            for (int i = 0; i < B; ++i) {
                const int t = block * B + i;
                const int a = t + std::min(0, offset), b = t - std::max(0, offset);
                assert(mic[i] == (a < 0 ? 0 : sample(a)));
                assert(ref[i] == (b < 0 ? 0 : -sample(b)));
            }
        }
    }
    std::fill_n(ref, B, 0);
    for (int i = 0; i < 12; ++i)
        assert(echo.Playing(ref, false));
    assert(!echo.Playing(ref, false));
    ref[1] = 100;
    assert(echo.Playing(ref, false));
    ref[1] = 0;
    assert(!echo.Playing(ref, true));
}

void microphones(int sign, int lag) {
    CandisMicrophones processor;
    CandisMicrophones::StereoBlock input{};
    processor.Reset(input);
    std::mt19937 random(334);
    std::vector<int16_t> audio(24 * B + 32);
    for (auto& v : audio)
        v = static_cast<int16_t>(int(random() % 5001) - 2500);
    int16_t out[B]{};
    for (int block = 0; block < 20; ++block) {
        bool playing = block >= 12 && block < 16;
        int selection = block >= 16 ? 2 : 0;
        auto* pcm = input + 2 * processor.kPrefix;
        const int t = 16 + block * B;
        for (int i = 0; i < B; ++i) {
            pcm[2 * i] = audio[t + i];
            pcm[2 * i + 1] = sign * audio[t + i - lag];
        }
        processor.Mix(input, out, playing, selection, 900, 1);
        if (block < 6)
            continue;
        for (int i = 0; i < B; ++i) {
            const int want = selection == 2 ? sign * audio[t + i - lag]
                             : playing      ? audio[t + i]
                                            : audio[t + i - processor.kMaxLag];
            assert(out[i] == want);
        }
    }
    // With a settled high idle gain, the very first playback block has headroom.
    std::fill_n(input, (B + processor.kPrefix) * 2, 0);
    for (int i = 0; i < 120; ++i)
        processor.Mix(input, out, false, 1, 900, 12);
    assert(processor.gain() > 11.5f);
    std::fill_n(input, (B + processor.kPrefix) * 2, 12000);
    processor.Mix(input, out, true, 0, 900, 12);
    assert(processor.gain() == 2 && out[0] == 24000 && out[B - 1] == 24000);
}

void ambiguous_polarity() {
    CandisMicrophones processor;
    CandisMicrophones::StereoBlock input{};
    processor.Reset(input);
    std::mt19937 random(88);
    constexpr int tone[] = {0, 2121, 3000, 2121, 0, -2121, -3000, -2121};
    int16_t out[B]{};
    for (int block = 0; block < 32; ++block) {
        auto* pcm = input + 2 * processor.kPrefix;
        // The tone ties the positive and negative peaks. Then broadband audio establishes
        // the inverted pair, and a subsequent wiring reversal requires a fresh decision.
        const bool tone_only = block < 12;
        const int sign = block < 22 ? -1 : 1;
        for (int i = 0; i < B; ++i) {
            pcm[2 * i] = tone_only ? tone[i % 8] : int(random() % 6001) - 3000;
            pcm[2 * i + 1] = sign * pcm[2 * i];
        }
        processor.Mix(input, out, false, 0, 900, 1);
        for (int i = processor.kMaxLag; i < B; ++i) {
            if (tone_only || block == 22 || block == 23) {
                assert(out[i] == pcm[2 * i]);
            } else if ((block >= 15 && block < 22) || block >= 25) {
                assert(out[i] == pcm[2 * (i - processor.kMaxLag)]);
            }
        }
    }
}
}  // namespace
int main() {
    for (int shift : {-720, -144, 0, 48, 336, 4800})
        alignment(shift);
    microphones(1, 3);
    microphones(-1, -2);
    ambiguous_polarity();
}
