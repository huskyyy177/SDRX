"""Measure an RTL-SDR's integer PPM correction against a known, unmodulated RF carrier."""
import argparse
import ctypes as C
from ctypes.util import find_library
from datetime import datetime
import json
import math
import os
from pathlib import Path
import sys

import numpy as np


RATE = 2_048_000
FFT_SIZE = 131_072
SEGMENTS = 8
OFFSETS = (187_500, -236_000)


class MeasurementError(Exception):
    pass


def measure_line(iq, rate, lo, reference_hz):
    """Estimate one isolated, stable carrier from eight independent Hann spectra."""
    step = rate / FFT_SIZE
    radius = min(80_000, max(2_000, reference_hz * 250e-6))
    expected_if = reference_hz - lo
    bins = np.arange(math.ceil((expected_if-radius)/step), math.floor((expected_if+radius)/step)+1)
    frames = iq.reshape(SEGMENTS, FFT_SIZE)
    spec = np.fft.fft(frames * np.hanning(FFT_SIZE), axis=1)
    power = np.abs(spec[:, bins % FFT_SIZE])**2
    avg = power.mean(axis=0)
    i = int(avg.argmax())
    if i < 3 or i >= len(bins)-3:
        raise MeasurementError('Peak on the edge of the reference search window')
    floor = max(float(np.median(avg)), 1e-30)
    others = np.abs(bins-bins[i]) > 3
    peak = float(avg[i])
    snr_db = 10*math.log10(max(peak, 1e-30)/floor)
    margin_db = 10*math.log10(max(peak, 1e-30)/max(float(avg[others].max()), 1e-30))
    if snr_db < 16 or margin_db < 6:
        raise MeasurementError(f'No isolated carrier: peak/floor {snr_db:.1f} dB, peak/competitor {margin_db:.1f} dB')
    peaks = np.argmax(power, axis=1)
    if np.any(np.abs(peaks-i) > 1):
        raise MeasurementError('Dominant carrier changes between capture segments')
    rows = np.arange(len(peaks))
    left, middle, right = [np.log(np.maximum(power[rows, peaks+k], 1e-30)) for k in (-1, 0, 1)]
    frac = np.clip(0.5*(left-right)/(left+right-2*middle), -0.5, 0.5)
    frequencies = lo+(bins[peaks]+frac)*step
    spread = float(np.ptp(frequencies))
    if not np.all(np.isfinite(frequencies)) or spread > max(step, reference_hz*0.1e-6):
        raise MeasurementError('Reference frequency varies across capture segments')
    return dict(peak_hz=float(np.median(frequencies)), spread_hz=spread, peak_floor_db=snr_db,
                peak_competitor_db=margin_db)


def calibrate(reference_hz, initial, set_ppm, measure_at_lo, report):
    """Measure the actual driver response. Accept only a repeatable correction at both LO settings."""
    resolution = RATE / FFT_SIZE
    shift = max(12, math.ceil(6*resolution/(reference_hz*1e-6)))
    trial = initial + shift if initial + shift <= 200 else initial - shift
    if not -200 <= trial <= 200:
        raise MeasurementError('Reference too low for the available PPM sweep')

    def acquire(stage, ppm):
        set_ppm(ppm)
        row = dict(stage=stage, ppm=ppm, measurements=[])
        report['stages'].append(row)
        for offset in OFFSETS:
            lo = reference_hz-offset
            entry = {'lo_hz': lo}
            row['measurements'].append(entry)
            entry.update(measure_at_lo(lo))
        errors = np.array([m['peak_hz']-reference_hz for m in row['measurements']])
        if abs(errors[0]-errors[1]) > max(resolution, reference_hz*0.3e-6):
            raise MeasurementError('Retuning the LO changes the apparent RF carrier frequency')
        return errors

    before = acquire('initial', initial)
    shifted = acquire('trial', trial)
    slopes = (shifted-before)/(trial-initial)
    report['response_hz_per_ppm'] = slopes.tolist()
    expected = reference_hz*1e-6
    if (slopes[0]*slopes[1] <= 0 or np.any(abs(abs(slopes)/expected-1) > 0.30) or
            abs(slopes[0]-slopes[1]) > 0.15*expected):
        raise MeasurementError('Peak does not track the measured tuning correction at both LOs')
    estimated = int(round(initial-before.mean()/slopes.mean()))
    if not -200 <= estimated <= 200:
        raise MeasurementError('Inferred correction outside -200 to +200 ppm')
    final = acquire('verification', estimated)
    tolerance = 0.5*abs(slopes.mean()) + max(2.0, resolution*0.16)
    if np.max(abs(final)) > tolerance or (np.max(abs(before)) > tolerance and np.max(abs(final)) >= np.max(abs(before))):
        raise MeasurementError('Verification residual exceeds measurement and integer-PPM resolution')
    report.update(verified_ppm=estimated, residual_hz=final.tolist(), tolerance_hz=float(tolerance))


class RtlDevice:
    def __init__(self, path):
        self.dll = C.CDLL(str(path))
        self.dev = C.c_void_p()
        self.serial = ''

    def call(self, operation, *args):
        status = getattr(self.dll, 'rtlsdr_'+operation)(self.dev, *args)
        if status != 0:
            raise MeasurementError(f'librtlsdr {operation} returned {status}')

    def open(self, index):
        status = self.dll.rtlsdr_open(C.byref(self.dev), index)
        if status or not self.dev:
            raise MeasurementError(f'Could not open RTL-SDR index {index} (status {status})')
        strings = [C.create_string_buffer(256) for _ in range(3)]
        if self.dll.rtlsdr_get_usb_strings(self.dev, *strings) == 0:
            self.serial = strings[-1].value.decode('utf-8', errors='replace')

    def set_ppm(self, ppm):
        if self.dll.rtlsdr_get_freq_correction(self.dev) != ppm:
            self.call('set_freq_correction', ppm)
        if self.dll.rtlsdr_get_freq_correction(self.dev) != ppm:
            raise MeasurementError('Driver correction readback differs from request')

    def read(self, samples):
        raw = np.empty(samples*2, dtype=np.uint8)
        received = C.c_int()
        self.call('read_sync', raw.ctypes.data_as(C.c_void_p), raw.nbytes, C.byref(received))
        if received.value != raw.nbytes:
            raise MeasurementError(f'Short USB read {received.value}/{raw.nbytes}')
        return raw

    def measure(self, lo, reference):
        self.call('set_center_freq', lo)
        self.call('reset_buffer')
        self.read(262_144)
        raw = self.read(SEGMENTS*FFT_SIZE)
        if np.mean((raw == 0) | (raw == 255)) > 0.001:
            raise MeasurementError('ADC clipping; reduce input level or tuner gain')
        iq = ((raw.astype(np.float32)-127.5)/128).view(np.complex64)
        return measure_line(iq, RATE, lo, reference)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--reference-hz', required=True, type=int, help='Known RF frequency of the applied carrier')
    p.add_argument('--device', type=int, default=0, help='librtlsdr index')
    p.add_argument('--library', type=Path, help='Path to rtlsdr.dll or librtlsdr shared library')
    p.add_argument('--direct', type=int, choices=(0, 1, 2), default=0, help='0 tuner, 1 I-ADC, 2 Q-ADC')
    p.add_argument('--gain-db', type=float, default=10, help='Requested manual gain, rounded to the closest tuner step')
    p.add_argument('--output', type=Path, help='Write the same JSON report to this file')
    args = p.parse_args()
    reference = args.reference_hz
    if not (max(OFFSETS) < reference < 2_000_000_000) or args.device < 0 or not math.isfinite(args.gain_db):
        p.error('Choose a supported reference frequency, finite gain and nonnegative device index')
    base = Path(__file__).resolve().parents[1]
    local_dll = base/'rtlsdr.dll'
    if not local_dll.is_file():
        local_dll = base/'build/bin/Release/rtlsdr.dll'
    library = args.library.resolve() if args.library else (local_dll if os.name == 'nt' else find_library('rtlsdr'))
    report = dict(reference_hz=reference, time=datetime.now().astimezone().isoformat(), direct=args.direct, stages=[])
    try:
        if not library:
            raise MeasurementError('Could not locate librtlsdr; use --library')
        dll_path = os.add_dll_directory(str(Path(library).parent)) if os.name == 'nt' else None
        try:
            radio = RtlDevice(library)
            radio.open(args.device)
            try:
                initial = radio.dll.rtlsdr_get_freq_correction(radio.dev)
                report.update(serial=radio.serial, initial_ppm=initial, sample_rate=RATE)
                try:
                    radio.call('set_sample_rate', RATE)
                    report['sample_rate'] = radio.dll.rtlsdr_get_sample_rate(radio.dev)
                    if report['sample_rate'] != RATE:
                        raise MeasurementError('Driver sample rate differs from requested capture rate')
                    if args.direct:
                        radio.call('set_direct_sampling', args.direct)
                    else:
                        radio.call('set_tuner_gain_mode', 1)
                        count = radio.dll.rtlsdr_get_tuner_gains(radio.dev, None)
                        if count <= 0:
                            raise MeasurementError('Cannot read tuner gain steps')
                        gains = (C.c_int*count)()
                        if radio.dll.rtlsdr_get_tuner_gains(radio.dev, gains) != count:
                            raise MeasurementError('Cannot read tuner gain steps')
                        radio.call('set_tuner_gain', min(gains, key=lambda g: abs(g-10*args.gain_db)))
                        report['gain_db'] = radio.dll.rtlsdr_get_tuner_gain(radio.dev)/10
                    if radio.dll.rtlsdr_get_direct_sampling(radio.dev) != args.direct:
                        raise MeasurementError('Driver sampling mode differs from the requested input')
                    calibrate(reference, initial, radio.set_ppm, lambda lo: radio.measure(lo, reference), report)
                finally:
                    radio.set_ppm(initial)
            finally:
                radio.call('close')
        finally:
            if dll_path is not None:
                dll_path.close()
    except (MeasurementError, OSError) as exc:
        report.pop('verified_ppm', None)
        report['error'] = str(exc)
    result = json.dumps(report, indent=2, allow_nan=False)
    if args.output:
        args.output.write_text(result+'\n', encoding='utf-8')
    print(result)
    return int('error' in report)


if __name__ == '__main__':
    sys.exit(main())
