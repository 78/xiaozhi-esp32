"""Check the Candis 64-bit wire layout and partial-open cleanup with host driver stubs."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

BOARD = Path(__file__).resolve().parents[1]

HEADERS = {
    "bsp/candis_audio.h": """#include <cstddef>
#include <cstdint>
using esp_err_t = int;
enum {ESP_OK, ESP_ERR_INVALID_ARG, ESP_ERR_INVALID_SIZE, ESP_ERR_INVALID_STATE, ESP_ERR_INVALID_RESPONSE};
constexpr int CANDIS_AUDIO_RATE = 48000;
constexpr int CANDIS_AUDIO_PLAYBACK_BLOCK_FRAMES = 240;
int candis_audio_open(bool);
int candis_audio_close();
int candis_audio_read(int16_t*,size_t,size_t*,uint32_t);
int candis_audio_write(const int16_t*,size_t,size_t*,uint32_t);
""",
    "driver/i2s_std.h": """#include <bsp/candis_audio.h>
using i2s_chan_handle_t = int*;
struct i2s_chan_config_t { int dma_desc_num; };
struct i2s_std_slot_config_t { int bits; };
struct i2s_std_clk_config_t { int rate; };
#define I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(bits,mode) {bits}
#define I2S_STD_CLK_DEFAULT_CONFIG(rate) {rate}
constexpr int I2S_DATA_BIT_WIDTH_32BIT=32;
int i2s_channel_disable(i2s_chan_handle_t);
int i2s_channel_enable(i2s_chan_handle_t);
int i2s_channel_reconfig_std_slot(i2s_chan_handle_t,const i2s_std_slot_config_t*);
int i2s_channel_reconfig_std_clock(i2s_chan_handle_t,const i2s_std_clk_config_t*);
""",
    "es8389_codec.h": """struct es8389_codec_cfg_t {bool no_dac_ref;};
struct audio_codec_if_t {int (*get_reg)(const audio_codec_if_t*,int,int*);};
constexpr int ESP_CODEC_DEV_OK=0;
""",
    "esp_log.h": """
#define ESP_LOGI(tag,...) ((void)(tag))
#define ESP_LOGE(tag,...) ((void)(tag))
#define ESP_ERROR_CHECK_WITHOUT_ABORT(expr) ((void)(expr))
""",
}


@unittest.skipUnless(shutil.which("c++"), "requires a host C++ compiler")
class CodecPcmTests(unittest.TestCase):
    def test_codec_session_and_wire_words(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            for name, content in HEADERS.items():
                header = path / name
                header.parent.mkdir(parents=True, exist_ok=True)
                header.write_text("#pragma once\n" + content)
            binary = path / "test-pcm"
            subprocess.run([
                "c++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
                "-I", tmp, "-I", str(BOARD), str(BOARD / "candis_codec_pcm.cc"),
                str(BOARD / "tests/codec_pcm_host.cc"), "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True)
