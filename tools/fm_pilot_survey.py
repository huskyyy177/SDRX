"""Receive-only RTL-SDR survey of FM stereo pilots. No audio or IQ files are written."""
import argparse
from ctypes import c_int
from datetime import datetime, timezone
import json
import os
from pathlib import Path

import numpy as np

from rtl_carrier_calibration import RtlDevice, MeasurementError

RATE = 2_400_000
N = 768_000
IF_RATE = RATE // 10
# Frequency limits follow src/app/BandPlan.h. Each dial frequency is assigned
# to one LO only. Keep the full measured 180 kHz channel inside the band.
CENTERS = list(range(88_750_000, 106_750_001, 1_800_000))
DIALS = range(87_700_000, 107_800_001, 100_000)


def measure(spectrum, offset):
    """DDC by extracting an FFT slice, with a 75–95 kHz cosine transition."""
    size = N // 10
    bins = np.arange(-size // 2, size // 2)
    selection = (bins + round(offset * N / RATE)) % N
    taper = np.clip((np.abs(bins) * RATE / N - 75000) / 20000, 0, 1)
    channel = spectrum[selection] * (.5 + .5 * np.cos(np.pi * taper))
    baseband = np.fft.ifft(np.fft.ifftshift(channel)) / 10
    rf_db = 10 * np.log10(max(1e-30, float(np.mean(np.abs(baseband)**2))))
    # Instantaneous deviation. Trim both edges of the FFT slice, then require
    # the 19 kHz line to persist in both 150 ms halves of this observation.
    part = int(.15 * IF_RATE)
    x = baseband[(size - 2*part)//2-1:(size + 2*part)//2]
    deviation = np.angle(x[1:] * np.conj(x[:-1])) * (IF_RATE / (2*np.pi))
    hann = np.hanning(part)
    p = np.abs(np.fft.rfft(deviation.reshape(2, part) * hann, axis=1)) * (2 / hann.sum())
    hz = np.fft.rfftfreq(part, 1/IF_RATE)
    mask = (np.abs(hz-19000) >= 100) & (np.abs(hz-19000) <= 900)
    target = np.flatnonzero(np.abs(hz-19000) <= 14)
    peak = target[np.argmax(p[:, target].mean(axis=0))]
    snr = 20*np.log10(np.maximum(p[:, peak], 1e-9)/np.maximum(np.median(p[:, mask], axis=1),1e-9))
    amplitude = float(p[:, peak].mean())
    return dict(rf_dbfs=round(float(rf_db), 2), pilot_hz=round(float(hz[peak]), 2),
                pilot_min_margin_db=round(float(snr.min()), 2), deviation_peak_hz=round(amplitude, 1),
                candidate=bool(snr.min() >= 15 and 1500 < amplitude < 12500))


def survey(device):
    if device.dll.rtlsdr_get_tuner_type(device.dev) != 3:
        raise MeasurementError('Expected an FC0013 tuner')
    device.call('set_sample_rate', RATE)
    if device.dll.rtlsdr_get_sample_rate(device.dev) != RATE:
        raise MeasurementError('Unexpected RTL sample rate')
    device.call('set_tuner_gain_mode', 1)
    n = device.dll.rtlsdr_get_tuner_gains(device.dev, None)
    if not 0 < n <= 256:
        raise MeasurementError('Invalid tuner gain table')
    gains = (c_int * n)()
    if device.dll.rtlsdr_get_tuner_gains(device.dev, gains) != n:
        raise MeasurementError('Cannot read tuner gain table')
    device.call('set_tuner_gain', max(gains))
    result = dict(utc=datetime.now(timezone.utc).isoformat(), tuner='FC0013', rate=RATE,
                  tuner_gain_db=device.dll.rtlsdr_get_tuner_gain(device.dev)/10, centers_hz=CENTERS,
                  first_dial_hz=DIALS[0], last_dial_hz=DIALS[-1], dial_step_hz=DIALS.step,
                  integration_ms=300, recording=False, audio_output=False)
    rows = []
    clips = 0
    for lo in CENTERS:
        device.call('set_center_freq', lo)
        device.call('reset_buffer')
        device.read(262144)
        raw = device.read(N)
        clips += int(np.count_nonzero((raw == 0) | (raw == 255)))
        iq = ((raw.astype(np.float32) - 127.5)/128).view(np.complex64)
        spectrum = np.fft.fft(iq-iq.mean())
        for dial in DIALS:
            if min(CENTERS, key=lambda f: abs(dial-f)) == lo:
                rows.append(dict(dial_hz=dial, **measure(spectrum, dial-lo)))
    rows.sort(key=lambda r: r['pilot_min_margin_db'], reverse=True)
    result.update(evaluated=len(rows), clipped_components=clips, candidates=[r for r in rows if r['candidate']],
                  highest_margins=rows[:5], strongest_channel=max(rows, key=lambda r: r['rf_dbfs']))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--library', required=True, type=Path)
    parser.add_argument('--device', type=int, default=0)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    lib = args.library.resolve(strict=True)
    with args.output.open('x', encoding='utf-8') as log:
        dll_path = os.add_dll_directory(str(lib.parent)) if os.name=='nt' else None
        try:
            device = RtlDevice(lib)
            device.open(args.device)
            try:
                result = survey(device)
            finally:
                device.call('close')
        finally:
            if dll_path:
                dll_path.close()
        json.dump(result, log, indent=2, allow_nan=False)
        log.write('\n')


if __name__ == '__main__':
    main()
