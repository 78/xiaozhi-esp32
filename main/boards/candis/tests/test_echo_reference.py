"""Check aligned hardware reference, playback headroom and microphone polarity."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


BOARD = Path(__file__).resolve().parents[1]


@unittest.skipUnless(shutil.which("c++"), "requires a host C++ compiler")
class EchoReferenceTests(unittest.TestCase):
    def test_hardware_delay_and_microphones(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "echo-reference"
            subprocess.run([
                "c++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror", "-pthread",
                "-I", str(BOARD), str(BOARD / "candis_echo_reference.cc"), str(BOARD / "candis_microphones.cc"),
                str(BOARD / "tests/echo_reference_host.cc"), "-o", str(exe),
            ], check=True)
            subprocess.run([str(exe)], check=True)
