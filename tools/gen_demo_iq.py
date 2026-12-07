#!/usr/bin/env python3
"""Generate a deterministic NFM IQ WAV used by the demo and golden tests."""

import argparse
import math
import random
import struct
import wave


def generate(path: str, seconds: float = 5.0, rate: int = 240000) -> None:
    rng = random.Random(0x5EED)
    total = int(seconds * rate)
    frames = bytearray()

    carrier_phase = 0.0
    secondary_phase = 0.0
    two_pi = 2.0 * math.pi
    tone = 1000.0
    deviation = 2500.0
    offset = 25000.0

    for index in range(total):
        t = index / rate
        message = math.sin(two_pi * tone * t)
        carrier_phase += two_pi * (offset + deviation * message) / rate
        secondary_phase += two_pi * (-70000.0) / rate
        third_phase = two_pi * 95000.0 * t

        noise_i = rng.uniform(-1.0, 1.0) * 0.0015
        noise_q = rng.uniform(-1.0, 1.0) * 0.0015

        i = (0.35 * math.cos(carrier_phase)
             + 0.055 * math.cos(secondary_phase)
             + 0.025 * math.cos(third_phase) + noise_i)
        q = (0.35 * math.sin(carrier_phase)
             + 0.055 * math.sin(secondary_phase)
             + 0.025 * math.sin(third_phase) + noise_q)

        i = max(-1.0, min(1.0, i))
        q = max(-1.0, min(1.0, q))
        frames += struct.pack("<hh", int(round(i * 32767.0)), int(round(q * 32767.0)))

    with wave.open(path, "wb") as output:
        output.setnchannels(2)
        output.setsampwidth(2)
        output.setframerate(rate)
        output.writeframes(frames)

    print(f"wrote {path}: {seconds:.1f}s, {rate} Sa/s, {total} complex samples")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("output", nargs="?", default="demo/demo_nfm_240k.wav")
    parser.add_argument("--seconds", type=float, default=5.0)
    parser.add_argument("--rate", type=int, default=240000)
    args = parser.parse_args()
    generate(args.output, args.seconds, args.rate)
