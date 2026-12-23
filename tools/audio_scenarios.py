#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Reproduce short WFM reference, impairment and live filter-switch comparisons."""
import argparse
import json
import tempfile
from pathlib import Path

import numpy as np
from receiver_ab import compare, db

RATE = 480000
GROUPS = 24
PI = 0x52ab


def data_signal(t):
    # Independent 0A group generator. One PI, alternating station name segments.
    bits = []
    for n in range(GROUPS):
        j = n % 4
        ps = int.from_bytes(b"SDRX FM "[j * 2:j * 2 + 2], "big")
        for value, offset in zip([PI, 0x500 + j, 0xe0e0, ps], [0xfc, 0x198, 0x168, 0x1b4]):
            whole = value << 10
            rem = whole
            for bit in range(25, 9, -1):
                if rem & (1 << bit):
                    rem ^= 0x5b9 << (bit - 10)
            bits.extend((whole | (rem ^ offset)) >> k & 1 for k in range(25, -1, -1))
    sign = np.cumsum(bits) % 2 * 2 - 1
    chips = np.zeros(len(bits) * 16)
    chips[::16], chips[8::16] = sign, -sign
    x = np.arange(-64, 65, dtype=float) / 8
    filt = np.ones_like(x)
    valid = np.abs(x) != .25
    filt[valid] = 4 * np.cos(2 * np.pi * x[valid]) / (np.pi * (1 - 16 * x[valid] ** 2))
    y = np.convolve(chips, filt)
    return np.interp(t * 19000, np.arange(len(y)), y, right=0) * np.cos(2 * np.pi * 57000 * t + .215)


def capture():
    t = np.arange(round(2.2 * RATE)) / RATE
    angle = 2 * np.pi * t
    left = .25 * np.sin(1000 * angle)
    right = .25 * np.sin(2000 * angle)
    pilot = 19000 * angle + .37
    mpx = ((left + right) / 2 + (left - right) / 2 * np.sin(2 * pilot)
           + .1 * np.sin(pilot) + .035 * data_signal(t))
    clean = np.exp(2j * np.pi * 75000 * np.cumsum(mpx) / RATE)
    g = np.random.default_rng(410)
    noise = g.normal(size=len(t)) + 1j * g.normal(size=len(t))
    echo = np.zeros_like(clean)
    echo[5:] = clean[:-5] * np.exp(.7j)
    adjacent = np.exp(1j * (190000 * angle + 7 * np.sin(3100 * angle)))
    yield "clean", .6 * clean
    yield "weak", .08 * clean + .014 * noise
    yield "multipath", .5 * clean + .22 * echo
    yield "adjacent", .25 * clean + .65 * adjacent
    yield "switch", .6 * clean


def score(samples, channel):
    x = samples[:, channel].astype(float)
    x -= np.mean(x)
    t = np.arange(len(x)) * (2 * np.pi / 48000)
    freq = [1000, 2000, 19000]
    basis = np.array([term(f * t) for f in freq for term in (np.cos, np.sin)]).T
    fit = np.linalg.lstsq(basis, x, rcond=None)[0]
    p = (fit.reshape(-1, 2) ** 2).sum(axis=1) / 2
    pair = slice(2 * channel, 2 * channel + 2)
    residual = x - basis[:, pair] @ fit[pair]
    return dict(sinad_db=db(x @ x / (residual @ residual)), separation_db=db(p[channel] / p[1-channel]),
                pilot_dbc=db(p[2] / p[channel]))


def run(replay):
    rows = []
    with tempfile.TemporaryDirectory() as d:
        base = Path(d)
        source = base / "sample.cf32"
        for name, samples in capture():
            samples.astype("<c8").tofile(source)
            output = base / name
            for row in compare(replay, source, output, RATE, 0, form="cf32", exercise=name == "switch"):
                audio = np.fromfile(output / (row["feature"] + ".lr"), "<f4").reshape(-1, 2)[24000:]
                if not np.all(np.isfinite(audio)) or len(audio) < 80000:
                    raise ValueError("truncated or non-finite audio")
                blocks = audio[:len(audio) // 480 * 480].reshape(-1, 480, 2)
                silence = int(np.sum(np.max(np.abs(blocks), axis=(1, 2)) < 1e-6))
                active = np.flatnonzero(np.max(np.abs(audio), axis=1) >= 1e-6)
                longest = int(np.diff(np.r_[-1, active, len(audio)]).max() - 1)
                valid = row["rds_groups"] if row["first_pi"] == PI else 0
                row.update(case=name, stereo=[score(audio, 0), score(audio, 1)],
                           silent_10ms=silence, longest_silent_frames=longest, rds_fraction=valid / GROUPS)
                rows.append(row)
                if name in ("clean", "switch") and (silence or longest >= 48 or row["empty_audio_blocks"]):
                    raise ValueError("unexpected discontinuity")
                if name == "clean" and (valid < GROUPS * .8 or min(x["separation_db"] for x in row["stereo"]) < 15):
                    raise ValueError(f"clean reference failed {row}")
    return dict(sample_rate=RATE, width_hz=180000, deviation_hz=75000, deemphasis_us=50,
                group_count=GROUPS, agc=False, seconds=2.2, warmup=0.5, results=rows)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("replay", type=Path)
    parser.add_argument("report", type=Path)
    args = parser.parse_args()
    report = run(args.replay.resolve())
    with args.report.open("x", encoding="utf8") as out:
        json.dump(report, out, indent=2, allow_nan=False)
        out.write("\n")
