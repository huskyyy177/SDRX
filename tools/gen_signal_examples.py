#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Create two independent, periodic complex baseband examples for Signal Tools."""
from pathlib import Path
import json
import numpy as np

OUT = Path(__file__).resolve().parents[1] / "demo"
FS = 48_000
LENGTH = 3 * FS
TIME = np.arange(LENGTH) / FS


def save(name, iq, description):
    if iq.shape != (LENGTH,) or not np.max(np.abs(iq)) < 1:
        raise ValueError("Unexpected duration or an overloaded example")
    parts = np.column_stack((iq.real, iq.imag))
    np.rint(parts * 32767).astype("<i2").tofile(OUT / (name + ".sigmf-data"))
    metadata = {
        "global": {"core:datatype": "ci16_le", "core:version": "1.0.0",
                   "core:sample_rate": FS, "core:description": description},
        "captures": [{"core:sample_start": 0, "core:frequency": 95_000_000}],
        "annotations": [],
    }
    (OUT / (name + ".sigmf-meta")).write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")


def qam16(size, seed):
    rng = np.random.default_rng(seed)
    axes = (2 * rng.integers(0, 4, size=(2, size)) - 3) / np.sqrt(10)
    return axes[0] + 1j * axes[1]


def single_carrier():
    # Circular RRC pulse train. The integer number of carrier cycles and
    # symbols makes the loop boundary equivalent to any other transition.
    alpha, sps = .35, 10
    t = np.arange(-10 * sps, 10 * sps + 1) / sps
    pulse = (np.sinc((1-alpha)*t)*(1-alpha) + 4*alpha/np.pi*np.cos(np.pi*t*(1+alpha))) / (1-(4*alpha*t)**2)
    symbols = np.zeros(LENGTH, dtype=complex)
    symbols[::sps] = qam16(LENGTH // sps, 2470)
    shaped = np.convolve(np.pad(symbols, len(t)//2, mode="wrap"), pulse, mode="valid")
    save("vsa-16qam", .28 * shaped * np.exp(2j*np.pi*73*TIME),
         "Synthetic 16QAM, 4800 Bd, RRC 0.35, +73 Hz offset. Tune to the center, NFM 16 kHz IF.")


def multicarrier():
    n, cp = 256, 32
    grid = np.zeros((LENGTH // (n+cp), n), dtype=complex)
    pilots = [-24, -8, 8, 24]
    data = [k for k in range(-24, 25) if k not in pilots and k not in (0, 13)]
    grid[:, data] = qam16(len(data)*len(grid), 2471).reshape(len(grid), len(data))
    grid[:, pilots] = [1, 1, 1, -1]
    wave = np.fft.ifft(grid, axis=1) * n * .035
    iq = np.concatenate((wave[:, -cp:], wave), axis=1).ravel()
    save("ofdm-pilots", iq * np.exp(-2j*np.pi*347*TIME),
         "Synthetic 16QAM OFDM, N=256, CP=32, -347 Hz offset, pilots -24,-8,8,24:-1. Tune to the center, NFM 16 kHz IF.")


if __name__ == "__main__":
    single_carrier()
    multicarrier()
