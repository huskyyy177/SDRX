# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the public offline measurement CLI. Set SDRX_TEST_EXE to the built host."""
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
import wave


@unittest.skipUnless(os.environ.get("SDRX_TEST_EXE"), "set SDRX_TEST_EXE to run the built host")
class TestAudioBatch(unittest.TestCase):
    def test_native_channel_sweep_and_failure_reporting(self):
        rate = 96000
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            pcm = bytearray()
            for harmonic in (.005, .02):
                for i in range(rate):
                    t = math.tau * i / rate
                    value = math.sin(1234*t) + harmonic*math.sin(2468*t)
                    pcm.extend(struct.pack("<hh", 0, round(16000 * value)))
            with wave.open(str(base / "stereo.wav"), "wb") as f:
                f.setparams((2, 2, rate, 0, "NONE", "PCM"))
                f.writeframes(pcm)
            plan = {"measurements": [
                {"file": "stereo.wav", "channel": 2, "tone_hz": 1234, "fft": 16384,
                 "limits": {"thd_percent": [None, 1.]},
                 "steps": [{"start_s": 0}, {"start_s": 1}]},
                {"file": "stereo.wav", "tone_hz": 1234, "channel": 1},
                {"file": "stereo.wav", "tone_hz": 1234, "channel": 3},
                {"file": "stereo.wav", "tone_hz": 1234, "start_s": 1.5, "seconds": 1},
            ]}
            plan_path = base / "sweep.json"
            output = base / "result.json"
            plan_path.write_text(json.dumps(plan), encoding="utf-8")
            run = subprocess.run([os.environ["SDRX_TEST_EXE"], "--audio-bench", plan_path, output],
                                 timeout=30, check=False)
            self.assertEqual(run.returncode, 1)
            report = json.loads(output.read_text(encoding="utf-8"))
            self.assertEqual(report["failed"], 4)
            a, b, silent, invalid, truncated = report["measurements"]
            self.assertTrue(a["passed"])
            self.assertEqual(a["rate"], rate)
            self.assertAlmostEqual(a["median"]["thd_percent"], .5, delta=.002)
            self.assertAlmostEqual(b["median"]["thd_percent"], 2., delta=.002)
            self.assertIn("thd_percent out of range", b["failures"])
            self.assertEqual(silent["locked_windows"], 0)
            self.assertIn("channel", invalid["error"])
            self.assertIn("interval", truncated["error"])


if __name__ == "__main__":
    unittest.main()
