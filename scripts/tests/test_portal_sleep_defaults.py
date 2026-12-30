"""The portal checkbox and the runtime must share the deep-sleep default.

A fresh device stores no "deep_sleep" value, so both sides fall back to their
compile-time default. When those disagree, the web UI shows a state the
runtime is not in and saving the form silently flips the behavior.
"""
import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
PORTAL_SOURCE = ROOT / "main/boards/common/portal_settings.cc"
DEEP_SLEEP_SOURCE = ROOT / "main/boards/common/deep_sleep_power.cc"


def function(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def without_includes(source):
    return "\n".join(line for line in source.splitlines()
                     if not line.startswith(("#include", "#pragma once")))


@unittest.skipUnless(shutil.which("c++"), "requires a host C++ compiler")
class PortalSleepDefaultsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.binary = str(pathlib.Path(cls.tmp.name) / "portal-sleep-defaults-test")
        source = r'''
#include <cassert>
#include <cstdint>
#include <map>
#include <string>
#include <variant>
#include <vector>

using Value = std::variant<std::nullptr_t, std::string, int32_t, bool, std::vector<std::string>>;
using Values = std::map<std::string, Value>;

// No stored values: every read falls back to the caller's default, which is
// exactly the fresh-device state under test.
struct Settings {
    Settings(const char*, bool) {}
    bool GetBool(const char*, bool fallback) { return fallback; }
    int32_t GetInt(const char*, int32_t fallback) { return fallback; }
};
'''
        portal = PORTAL_SOURCE.read_text()
        deep = DEEP_SLEEP_SOURCE.read_text()
        source += without_includes(function(portal, "Value ReadMinutes(Settings& settings, const char* key)"))
        source += "\n"
        source += without_includes(function(portal, "Values LoadSleep()"))
        source += "\n"
        source += without_includes(function(deep, "bool IsDeepSleepPowerOffEnabled()"))
        source += r'''
int main() {
    const bool runtime_default = IsDeepSleepPowerOffEnabled();
    const bool portal_default = std::get<bool>(LoadSleep().at("deep"));
    // Power off must still deep sleep by default: #2511 shipped that behavior
    // and an update may not silently stop it.
    assert(runtime_default);
    // The checkbox must open in the state the runtime is in.
    assert(portal_default == runtime_default);
    return 0;
}
'''
        subprocess.run(["c++", "-std=c++20", "-x", "c++", "-",
                        "-o", cls.binary], input=source, text=True, check=True)

    def test_portal_checkbox_matches_the_runtime_default(self):
        subprocess.run([self.binary], check=True)
