#!/usr/bin/env python3
"""Write the known-text, receive-only RTTY fixture for the native decoder."""
import argparse
from array import array
import math
from pathlib import Path
import struct
import sys
import zlib


def generate(path: Path) -> None:
    rate = 48000
    baud = 45.45
    # International Telegraph Alphabet No. 2, letters shift. One start, five
    # data bits (LSB first) and two stop bits per character. Mark is +85 Hz.
    letters = {"S": 5, "D": 9, "R": 10, "X": 29, " ": 4, "T": 16, "E": 1}
    symbols = [1] * 12
    for code in [31] + [letters[c] for c in "SDRX TEST "]:
        symbols += [0] + [(code >> bit) & 1 for bit in range(5)] + [1, 1]
    symbols += [1] * 8
    iq = array("h")
    phase = 0.0
    for number, mark in enumerate(symbols):
        first = round(number * rate / baud)
        end = round((number + 1) * rate / baud)
        step = math.tau * (85 if mark else -85) / rate
        for _ in range(first, end):
            iq.extend((round(10500 * math.cos(phase)), round(10500 * math.sin(phase))))
            phase += step
    if sys.byteorder != "little":
        iq.byteswap()
    header = struct.pack("<IQQII", rate, 100000000, 1720000000000, 16, 0)
    with path.open("wb") as f:
        f.write(header + struct.pack("<I", zlib.crc32(header)))
        iq.tofile(f)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("output", nargs="?", type=Path, default=Path(__file__).resolve().parents[1] / "demo" / "rtty_sdrx.sdriq")
    generate(cli.parse_args().output)
