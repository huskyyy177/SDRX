"""Run with python tests/test_rtl_carrier_calibration.py (NumPy required)."""
from pathlib import Path
import sys
import unittest

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tools'))
import rtl_carrier_calibration as rtc


class CarrierCalibrationTest(unittest.TestCase):
    def test_driver_slope_and_integer_residual(self):
        reference = 99_000_000
        samples = np.arange(rtc.SEGMENTS*rtc.FFT_SIZE)/rtc.RATE
        rng = np.random.default_rng(42)
        noise = .02*(rng.normal(size=samples.shape)+1j*rng.normal(size=samples.shape))
        for slope in (99, -99):
            with self.subTest(slope=slope):
                values = []
                def measure(lo):
                    offset = reference-lo+(values[-1]-13.25)*slope
                    iq = .25*np.exp(2j*np.pi*offset*samples)+noise
                    return rtc.measure_line(iq, rtc.RATE, lo, reference)
                report = {'stages': []}
                rtc.calibrate(reference, -2, values.append, measure, report)
                self.assertEqual(report['verified_ppm'], 13)
                self.assertEqual(len(values), 3)
                self.assertLess(max(abs(v) for v in report['residual_hz']), 26)

    def test_noise_and_spurious_peaks(self):
        reference = 95_000_000
        rng = np.random.default_rng(8)
        size = rtc.FFT_SIZE*rtc.SEGMENTS
        noise = rng.normal(size=size)+1j*rng.normal(size=size)
        with self.assertRaises(rtc.MeasurementError):
            rtc.measure_line(noise, rtc.RATE, reference-rtc.OFFSETS[0], reference)
        for read in (lambda lo: {'peak_hz': lo+100000}, lambda lo: {'peak_hz': reference}):
            report = {'stages': []}
            with self.assertRaises(rtc.MeasurementError):
                rtc.calibrate(reference, 0, lambda v: None, read, report)
            self.assertNotIn('verified_ppm', report)


if __name__ == '__main__':
    unittest.main()
