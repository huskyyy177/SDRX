# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import noise_figure as nf


class NoiseTaskTest(unittest.TestCase):
    def setUp(self):
        self.plan = dict(points=[dict(hz=95000000, gain_db=7.1)], repeats=3, width_hz=100000)
        self.rx = nf.Simulated()

    def test_relative_only_and_calibrated_curve(self):
        r = nf.measure(self.plan, self.rx)
        self.assertNotIn("nf_db", r["results"][0])
        self.assertAlmostEqual(r["results"][0]["y"], 11)
        self.plan["calibration"] = dict(enr_hz_db=[[94000000, 14], [96000000, 16]],
                                        loss_db=1, enr_u_db=.3, loss_u_db=.4, source_id="synthetic")
        r = nf.measure(self.plan, self.rx)
        self.assertFalse(r["calibrated_input"])
        self.assertEqual(r["results"][0]["effective_enr_db"], 14)
        self.assertAlmostEqual(r["results"][0]["nf_db"], 4)
        self.assertAlmostEqual(r["results"][0]["u_db"], .5)
        self.assertEqual(self.rx.setting, self.rx.original)
        self.assertFalse(self.rx.hot)
        with self.assertRaises(ValueError):
            nf.calibration_at(self.plan, 92000000)

    def test_bad_noise_and_bad_points_are_rejected(self):
        with self.assertRaises(ValueError):
            nf.summarize([(1., 1.), (2., 1.)], None)
        with self.assertRaises(ValueError):
            nf.summarize([(1., 2.), (2., float("nan"))], None)
        self.plan["points"][0]["gain_db"] = float("nan")
        with self.assertRaises(ValueError):
            nf.measure(self.plan, self.rx)
        self.assertFalse(self.rx.hot)
        self.assertEqual(self.rx.setting, self.rx.original)

    def test_signed_tuner_steps_use_normalized_total_for_sweep(self):
        import json
        from types import SimpleNamespace
        live = object.__new__(nf.LocalReceiver)
        live.initial = SimpleNamespace(device_check_json=json.dumps(
            dict(centerHz=94770000, referenceGainDb=[-9.9, -5.4, 5.8, 19.1, 19.7], tunerGainMin=-9.9)),
            bandwidth_hz=180000, sample_rate=2048000, device_gain_db=29.0, gain_stages_db={"TUNER":19.1})
        live.validate([(95000000, 0, None), (95000000, 15.7, None)], 100000)
        with self.assertRaises(ValueError):
            live.validate([(95000000, 19.1, None)], 100000)
        live.initial.gain_stages_db["IF"] = 0.0
        with self.assertRaises(ValueError):
            live.validate([(95000000, 15.7, None)], 100000)

    def test_hot_power_failure_always_restores_conditions(self):
        class Disconnect(nf.Simulated):
            def power(self, width):
                if self.hot:
                    raise IOError("readback failure")
                return super().power(width)

        rx = Disconnect()
        with self.assertRaises(IOError):
            nf.measure(self.plan, rx)
        self.assertFalse(rx.hot)
        self.assertEqual(rx.setting, rx.original)

    def test_shutdown_error_does_not_skip_receiver_restore(self):
        class FailingSource(nf.Simulated):
            def switch(self, hot):
                if self.hot and not hot:
                    raise RuntimeError("switch failed")
                super().switch(hot)

        rx = FailingSource()
        with self.assertRaisesRegex(RuntimeError, "switch failed"):
            nf.measure(self.plan, rx)
        self.assertEqual(rx.setting, rx.original)


if __name__ == "__main__":
    unittest.main()
