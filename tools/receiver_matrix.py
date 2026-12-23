#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run short, muted Qt render measurements on the same synthetic IQ file."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile
import numpy as np


def fixture(path):
    rng = np.random.default_rng(735)
    with path.open("xb") as f:
        for _ in range(60):
            t = np.arange(204800) / 2048000
            z = 9000 * np.exp(1j * (2 * np.pi * 25000 * t + 1.4 * np.sin(2 * np.pi * 1000 * t)))
            x = np.column_stack((z.real, z.imag)) + rng.normal(0, 240, (t.size, 2))
            x.astype("<i2").tofile(f)


def run(exe, directory, iq, windows, vfos, fft, threads, gpu):
    directory.mkdir()
    if fft == 4194304:
        bands = [dict(start=99000000 + i * 200, end=99000200 + i * 200, name=f"Bench {i}",
                      mode="NFM", bandwidth=12500, step=12500) for i in range(10000)]
        (directory / "bands.json").write_text(json.dumps(
            dict(format="SDRX band plan", version=1, bands=bands), separators=(",", ":")), encoding="utf8")
    env = dict(os.environ, SDRX_BENCH_WINDOWS=str(windows), SDRX_BENCH_VFOS=str(vfos),
               SDRX_BENCH_FFT=str(fft), SDRX_FFT_THREADS=str(threads), SDRX_BENCH_GPU=str(int(gpu)),
               SDRX_BENCH_INPUT=str(iq), QSG_RHI_BACKEND="d3d11")
    with (directory / "console.log").open("wb") as log:
        p = subprocess.run([str(exe), "--smoke-test", str(directory), "--measure-receivers"],
                           cwd=exe.parent, env=env, timeout=28, stdout=log, stderr=log,
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    result = directory / "measurement.json"
    if p.returncode or not result.is_file():
        if result.is_file():
            print(result.read_text())
        for file in directory.rglob("*.log"):
            print(file.name, file.read_text(encoding="utf8", errors="replace")[-1200:])
        raise RuntimeError(f"measurement exit {p.returncode}, {windows} RX / {vfos} VFO / {fft} FFT")
    data = json.loads(result.read_text())
    data.update(requested_threads=threads, requested_gpu=gpu)
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--case", choices=["matrix", "threads", "stress", "quick", "all"], default="all")
    args = parser.parse_args()
    cases = []
    if args.case in ("matrix", "all"):
        cases.extend((rx, v, 131072, 8, False) for rx in (1, 2, 4) for v in (1, 4, 16))
    if args.case in ("threads", "all"):
        cases.extend((1, 4, 262144, t, False) for t in (1, 2, 4, 8))
        cases.append((1, 4, 262144, 8, True))
    if args.case in ("stress", "all"):
        cases.append((1, 16, 4194304, 8, False))
    if args.case == "quick":
        cases.append((1, 1, 131072, 8, False))
    root = args.output.resolve().parent
    root.mkdir(parents=True, exist_ok=True)
    if args.output.exists():
        parser.error("choose a new output filename")
    with tempfile.TemporaryDirectory(dir=root) as d:
        iq = Path(d) / "input.ci16"
        fixture(iq)
        results = []
        for i, case in enumerate(cases):
            row = run(args.exe.resolve(), Path(d) / str(i), iq, *case)
            results.append(row)
            print(case, "peak MiB", round(row["private_peak_mib"], 1),
                  "p99 ms", [r["p99_ms"] for r in row["receivers"]], flush=True)
    with args.output.open("x", encoding="utf8") as report:
        json.dump(results, report, indent=2)
        report.write("\n")


if __name__ == "__main__":
    main()
