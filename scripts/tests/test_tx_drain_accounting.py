"""TX DMA drain accounting must follow the speaker output, not idle silence.

Review points from #2459: the on_sent counter drifts ahead while the TX channel
keeps transmitting silence between plays, subclasses without tracking must not
stall playback notifications, and the ISR counter must stay wrap-safe.
"""

import os
import shlex
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]


def definition(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


PRELUDE = r'''
#include <atomic>
#include <cassert>
#include <cstdint>

#define IRAM_ATTR

class NoAudioCodec {
public:
    std::atomic<uint32_t> tx_buffers_sent_{0};
    std::atomic<uint32_t> tx_target_buffers_{0};
    uint32_t tx_dma_desc_num_ = 0;

    void OnTxBufferSent();
    void RecordTxWrite();
    bool IsOutputDrained() const;
};

'''

SCENARIOS = r'''
int main() {
    NoAudioCodec codec;
    codec.tx_dma_desc_num_ = 6;

    // A write queues one round of DMA buffers: drained only after they leave.
    codec.RecordTxWrite();
    assert(!codec.IsOutputDrained());
    for (int i = 0; i < 6; ++i) codec.OnTxBufferSent();
    assert(codec.IsOutputDrained());

    // Idle silence keeps firing on_sent and drifts the counter ahead; the next
    // write must re-arm the target so recording waits for its own playback.
    for (int i = 0; i < 20; ++i) codec.OnTxBufferSent();
    assert(codec.IsOutputDrained());
    codec.RecordTxWrite();
    assert(!codec.IsOutputDrained());
    codec.OnTxBufferSent();
    assert(!codec.IsOutputDrained());
    for (int i = 0; i < 5; ++i) codec.OnTxBufferSent();
    assert(codec.IsOutputDrained());

    // A subclass without TX tracking must report drained immediately (its
    // playback notifications must not wait for the output power timeout).
    NoAudioCodec untracked;
    assert(untracked.IsOutputDrained());
    untracked.RecordTxWrite();
    assert(untracked.IsOutputDrained());

    // Wrap-safe across the counter overflow.
    NoAudioCodec wrap;
    wrap.tx_dma_desc_num_ = 2;
    wrap.tx_buffers_sent_.store(0xFFFFFFFEu);
    wrap.RecordTxWrite();
    assert(!wrap.IsOutputDrained());
    wrap.OnTxBufferSent();
    wrap.OnTxBufferSent();
    assert(wrap.IsOutputDrained());
    return 0;
}
'''


class TxDrainAccountingTests(unittest.TestCase):
    def compile_and_run(self, driver):
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        if not compiler or shutil.which(compiler[0]) is None:
            self.skipTest("requires a host C++23 compiler")
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            source = path / "tx_drain.cc"
            source.write_text(driver, encoding="utf-8")
            executable = path / "tx_drain"
            compiled = subprocess.run(
                compiler + ["-std=c++23", str(source), "-o", str(executable)],
                capture_output=True, text=True,
            )
            self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
            result = subprocess.run([str(executable)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_drain_follows_the_written_playback_not_idle_silence(self):
        codec = (ROOT / "main/audio/codecs/no_audio_codec.cc").read_text()
        methods = "\n".join(
            definition(codec, signature)
            for signature in (
                "void IRAM_ATTR NoAudioCodec::OnTxBufferSent()",
                "void NoAudioCodec::RecordTxWrite()",
                "bool NoAudioCodec::IsOutputDrained() const",
            )
        )
        self.compile_and_run(PRELUDE + methods + SCENARIOS)


if __name__ == "__main__":
    unittest.main()
