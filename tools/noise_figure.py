#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Repeatable Y-factor measurement using a local SDRX receiver or a simulation.

Live operation requires manual gain and a user-selected, already running input.
Supply calibration only for the connected, calibrated source at 290 K. If the
plan lacks calibration, the report contains only the relative hot/cold ratio.
"""
import argparse
from contextlib import ExitStack
import json
import math
from pathlib import Path
import sys
import tempfile
import time

import numpy as np


def bounded(value, lo, hi):
    if isinstance(value, bool) or not isinstance(value, (int, float)) or not lo <= value <= hi:
        raise ValueError(f"expected a number within [{lo}, {hi}]")
    return value


def calibration_at(plan, hz):
    cal = plan.get("calibration")
    if cal is None:
        return None
    if not cal.get("source_id", "").strip():
        raise ValueError("a calibrated noise source identifier is required")
    curve = cal["enr_hz_db"]
    freq = [bounded(x, 1, 1e12) for x, _ in curve]
    enr = [bounded(y, -50, 60) for _, y in curve]
    if not freq or any(b <= a for a, b in zip(freq, freq[1:])) or not freq[0] <= hz <= freq[-1]:
        raise ValueError("ENR curve must be increasing and bracket the measurement")
    loss = bounded(cal["loss_db"], 0, 100)
    sigma = math.hypot(bounded(cal["enr_u_db"], 0, 30), bounded(cal["loss_u_db"], 0, 30))
    return float(np.interp(hz, freq, enr)) - loss, sigma


def summarize(pairs, calibration):
    cold, hot = np.asarray(pairs, dtype=np.float64).T
    if len(cold) < 2 or not np.all(np.isfinite(pairs)) or np.any(cold <= 0) or np.any(hot <= cold):
        raise ValueError("need at least two finite, positive hot/cold pairs with Y > 1")
    ratio = hot / cold
    y = hot.mean() / cold.mean()
    spread = float(np.std(10 * np.log10(ratio), ddof=1))
    answer = dict(y=float(y), y_db=10 * math.log10(y), repeatability_db=spread,
                  cold_dbfs=10 * math.log10(cold.mean()), hot_dbfs=10 * math.log10(hot.mean()))
    if calibration is not None:
        effective, uncertainty = calibration
        # dNF/d(Y_dB) = -Y/(Y-1). Calibration terms are common to repetitions.
        answer.update(effective_enr_db=effective, nf_db=effective - 10 * math.log10(y - 1),
                      u_db=math.hypot(uncertainty, spread * y / ((y - 1) * math.sqrt(len(pairs)))))
    return answer


def measure(plan, receiver):
    points = plan["points"]
    if not 1 <= len(points) <= 128:
        raise ValueError("supply 1 to 128 explicit tuning points")
    repeats = bounded(plan.get("repeats", 3), 2, 32)
    if not isinstance(repeats, int):
        raise ValueError("integer repeats required")
    settle = bounded(plan.get("settle_ms", 500), 0, 60000) / 1000
    warmup = bounded(plan.get("warmup_ms", 1000), 0, 300000) / 1000
    width = bounded(plan["width_hz"], 1, 1e8)
    conditions = []
    for point in points:
        hz = bounded(point["hz"], 1, 1e12)
        if not isinstance(hz, int):
            raise ValueError("frequency must be in integer Hz")
        gain = bounded(point["gain_db"], -120, 150)
        conditions.append((hz, gain, calibration_at(plan, hz)))
    receiver.validate(conditions, width)
    rows = []
    try:
        receiver.switch(False)
        receiver.wait(warmup)
        for hz, gain, calibration in conditions:
            receiver.configure(hz, gain)
            pairs = []
            for _ in range(repeats):
                pair = []
                for hot in (False, True):
                    receiver.switch(hot)
                    receiver.wait(settle)
                    pair.append(receiver.power(width))
                pairs.append(pair)
            receiver.switch(False)
            rows.append(dict(hz=hz, gain_db=gain, pairs_linear=pairs, **summarize(pairs, calibration)))
    finally:
        try:
            receiver.switch(False)
        finally:
            receiver.restore()
    return dict(simulation=receiver.simulated, width_hz=width, repeats=repeats,
                calibrated_input="calibration" in plan and not receiver.simulated,
                plan=plan, results=rows)


class Simulated:
    simulated = True

    def __init__(self):
        self.hot = False
        self.setting = self.original = (95000000, 0)

    def validate(self, conditions, width):
        pass

    def switch(self, hot):
        self.hot = hot

    def wait(self, seconds):
        pass

    def configure(self, hz, gain):
        self.setting = (hz, gain)

    def power(self, width):
        return 1e-12 * width * 10 ** (self.setting[1] / 10) * (11 if self.hot else 1)

    def restore(self):
        self.setting = self.original


class LocalReceiver:
    simulated = False
    wait = staticmethod(time.sleep)

    def __init__(self, stack, port, visa):
        from grpc_tools import protoc
        import grpc
        out = stack.enter_context(tempfile.TemporaryDirectory())
        proto = Path(__file__).resolve().parents[1] / "api" / "receiver.proto"
        if protoc.main(["protoc", "-I" + str(proto.parent), "--python_out=" + out,
                        "--grpc_python_out=" + out, str(proto)]):
            raise RuntimeError("cannot generate receiver bindings")
        sys.path.insert(0, out)
        stack.callback(sys.path.remove, out)
        import receiver_pb2 as pb
        from receiver_pb2_grpc import ReceiverStub
        self.pb = pb
        self.rx = ReceiverStub(stack.enter_context(grpc.insecure_channel(f"127.0.0.1:{port}")))
        self.initial = self.state()
        self.meter = None
        self.hot = None
        if visa:
            import pyvisa
            manager = pyvisa.ResourceManager()
            stack.callback(manager.close)
            self.meter = manager.open_resource(visa)
            stack.callback(self.meter.close)
            self.meter.timeout = 2000

    def state(self):
        s = self.rx.Execute(self.pb.Command(get_state=self.pb.Empty()), timeout=3)
        device = json.loads(s.device_check_json)
        if (not s.receiving or not s.running or s.scanning or s.recording_iq or s.recording_audio
                or s.calibration_measuring or device.get("agc", True) or not s.HasField("device_gain_db")):
            raise RuntimeError("select a running local RX with fixed gain, no scan, calibration or recording")
        return s

    def validate(self, conditions, width):
        device = json.loads(self.initial.device_check_json)
        self.center = device["centerHz"]
        # With one calibrated tuner stage the Soapy total is offset by
        # that stage's minimum. Keep multi-stage distributions unchanged.
        steps = device.get("referenceGainDb", [])
        totals = []
        if (set(self.initial.gain_stages_db) == {"TUNER"} and steps
                and device.get("tunerGainMin") == steps[0]
                and abs(self.initial.gain_stages_db["TUNER"] - steps[0] - self.initial.device_gain_db) <= .01):
            totals = [db - steps[0] for db in steps]
        for hz, gain, _ in conditions:
            if abs(hz - self.center) + max(width, self.initial.bandwidth_hz) / 2 >= .45 * self.initial.sample_rate:
                raise ValueError("select points wholly inside the current usable IQ band")
            if self.initial.gain_stages_db and abs(gain - self.initial.device_gain_db) > .01:
                if not any(abs(gain - total) <= .01 for total in totals):
                    raise ValueError("select an available total gain or keep the current multi-stage gain")

    def switch(self, hot):
        if self.hot == hot:
            return
        # Mark the state uncertain until the command or manual step completes.
        self.hot = None
        if self.meter is None:
            input(f"Set the calibrated noise source {'HOT' if hot else 'COLD'} and press Enter. ")
        else:
            self.meter.write("OUTP ON" if hot else "OUTP OFF")
            if self.meter.query("OUTP?").strip().upper() not in (("1", "ON") if hot else ("0", "OFF")):
                raise RuntimeError("noise source readback mismatch")
        self.hot = hot

    def configure(self, hz, gain):
        pb = self.pb
        s = self.state()
        if s.receiver_id != self.initial.receiver_id or s.vfo != self.initial.vfo or s.source != self.initial.source:
            raise RuntimeError("receiver or VFO changed")
        if s.frequency_hz != hz:
            self.rx.Execute(pb.Command(tune=pb.Tune(frequency_hz=hz)), timeout=3)
        if abs(s.device_gain_db - gain) > .01:
            self.rx.Execute(pb.Command(set_gain=pb.Gain(db=gain)), timeout=3)
        self.hz, self.gain = hz, gain
        self.check()

    def check(self):
        s = self.state()
        if (s.receiver_id != self.initial.receiver_id or s.source != self.initial.source or s.vfo != self.initial.vfo
                or s.frequency_hz != self.hz or abs(s.device_gain_db - self.gain) > .01
                or s.sample_rate != self.initial.sample_rate or s.bandwidth_hz != self.initial.bandwidth_hz
                or s.mode != self.initial.mode or json.loads(s.device_check_json)["centerHz"] != self.center):
            raise RuntimeError("RX condition changed or readback mismatch")
        return s

    def power(self, width):
        before = self.check()
        stream = self.rx.StreamIQ(self.pb.Empty(), timeout=4)
        count, previous, data = 0, None, []
        try:
            for block in stream:
                o = block.origin
                if (o.gap_reason or block.skipped_blocks or o.automatic_gain or not o.HasField("gain_db")
                        or abs(o.gain_db - self.gain) > .01 or o.rf_revision != before.rf_revision
                        or block.sample_rate != before.sample_rate or block.center_hz != self.center
                        or not o.HasField("source_index") or (previous is not None and o.source_index != previous)):
                    raise RuntimeError("gap, gain or timing change during measurement")
                samples = np.frombuffer(block.pairs, "<c8")
                if not len(samples) or len(samples) != o.input_count or np.max(np.abs(samples.view("<f4"))) >= .995:
                    raise RuntimeError("empty, truncated or clipped IQ block")
                data.append(samples)
                count += len(samples)
                previous = o.source_index + len(samples)
                if count >= 65536:
                    break
        finally:
            stream.cancel()
        if count < 65536 or self.check().rf_revision != before.rf_revision:
            raise RuntimeError("measurement window interrupted")
        x = np.concatenate(data)[:65536].reshape(8, 8192)
        w = np.hanning(x.shape[1])
        bins = np.fft.fftfreq(len(w), 1 / before.sample_rate)
        selected = np.abs(bins + self.center - self.hz) < width / 2
        if selected.sum() < 4:
            raise ValueError("measurement band covers fewer than four bins")
        p = np.abs(np.fft.fft(x * w, axis=1)[:, selected]) ** 2
        return float(np.mean(p.sum(axis=1)) / (len(w) * np.dot(w, w)))

    def restore(self):
        self.configure(self.initial.frequency_hz, self.initial.device_gain_db)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("plan", type=Path)
    parser.add_argument("report", type=Path)
    parser.add_argument("--port", type=int, help="Live SDRX gRPC loopback port. Default is simulation.")
    parser.add_argument("--visa", help="Optional SCPI noise source supporting OUTP OFF/ON and OUTP?")
    args = parser.parse_args()
    if args.visa and args.port is None:
        parser.error("--visa requires --port")
    if args.report.exists():
        parser.error("choose a new report filename")
    plan = json.loads(args.plan.read_text(encoding="utf-8"))
    with ExitStack() as stack:
        rx = Simulated() if args.port is None else LocalReceiver(stack, bounded(args.port, 1, 65535), args.visa)
        report = measure(plan, rx)
    with args.report.open("x", encoding="utf-8") as out:
        json.dump(report, out, indent=2, allow_nan=False)


if __name__ == "__main__":
    main()
