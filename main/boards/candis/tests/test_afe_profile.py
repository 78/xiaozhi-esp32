"""Exercise the linked Candis AFE adapter with both language models."""

from pathlib import Path
import subprocess
import tempfile
import unittest


BOARD = Path(__file__).resolve().parents[1]


class AfeProfileTests(unittest.TestCase):
    def test_calibrated_model_in_either_slot(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "esp_log.h").write_text("#define ESP_LOGW(...) ((void)0)\n")
            (root / "esp_afe_sr_models.h").write_text("""
#pragma once
enum { AFE_TYPE_FD = 1, AFE_MODE_LOW_COST = 2 };
using aec_nlp_level_t = int;
struct afe_config_t {
    int afe_type, afe_mode, aec_nlp_level;
    bool wakenet_init;
    const char *wakenet_model_name, *wakenet_model_name_2;
};
struct esp_afe_sr_data_t {};
struct esp_afe_sr_iface_t {
    esp_afe_sr_data_t* (*create_from_config)(afe_config_t*);
    int (*enable_wakenet)(esp_afe_sr_data_t*);
    int (*set_wakenet_threshold)(esp_afe_sr_data_t*, int, float);
};
""")
            exe = root / "afe"
            subprocess.run([
                "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(root), "-I", str(BOARD),
                str(BOARD / "candis_afe_profile.cc"), str(BOARD / "tests/afe_profile_host.cc"),
                "-o", str(exe),
            ], check=True)
            subprocess.run([exe], check=True)
