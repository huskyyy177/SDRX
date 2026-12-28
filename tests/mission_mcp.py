"""End-to-end MCP tests. Use private, receive-only demo profiles and native pipes."""
import argparse
import datetime
import json
import os
from pathlib import Path
import queue
import socket
import struct
import subprocess
import tempfile
import threading
import time


class Client:
    def __init__(self, exe, *args):
        self.proc = subprocess.Popen([exe, *args], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     text=True, encoding="utf-8", env=dict(os.environ, QT_QPA_PLATFORM="offscreen"))
        self.seq = 0
        self.lines = queue.Queue()

        def read():
            for line in self.proc.stdout:
                self.lines.put(line)
            self.lines.put(None)
        threading.Thread(target=read, daemon=True).start()

    def send(self, method, params=None, notify=False):
        msg = dict(jsonrpc="2.0", method=method, params=params or {})
        if not notify:
            self.seq += 1
            msg["id"] = self.seq
        self.proc.stdin.write(json.dumps(msg, ensure_ascii=False) + "\n")
        self.proc.stdin.flush()
        if notify:
            return
        line = self.lines.get(timeout=15)
        assert line, f"MCP exited {self.proc.poll()} during {method}"
        reply = json.loads(line)
        assert reply["id"] == self.seq and reply["jsonrpc"] == "2.0", reply
        return reply

    def initialize(self, version="2025-11-25"):
        reply = self.send("initialize", dict(protocolVersion=version, capabilities={},
                          clientInfo=dict(name="SDRX test client", version="1")))
        assert reply["result"]["serverInfo"]["version"] == "2.5.0", reply
        assert reply["result"]["protocolVersion"] == version, reply
        self.send("notifications/initialized", notify=True)
        tools = self.send("tools/list")["result"]["tools"]
        self.tools = tools
        assert len({t["name"] for t in tools}) == len(tools)
        for tool in tools:
            schema = tool["inputSchema"]
            assert schema["type"] == "object" and not schema["additionalProperties"]
            assert set(schema["required"]) <= set(schema["properties"])
            assert tool["name"].startswith("sdrx_") and tool["description"]
        return {t["name"] for t in tools}

    def tool(self, tool, **args):
        return self.send("tools/call", {"name": "sdrx_" + tool, "arguments": args})

    def call(self, tool, **args):
        result = self.tool(tool, **args)["result"]
        assert not result["isError"], (tool, result)
        obj = json.loads(result["content"][0]["text"])
        assert obj == result.get("structuredContent", obj)
        return obj

    def until(self, tool, check, timeout=12):
        end = time.monotonic() + timeout
        while True:
            data = self.call(tool)
            if check(data):
                return data
            assert time.monotonic() < end, (tool, data)
            time.sleep(0.18)

    def close(self):
        self.proc.stdin.close()
        try:
            assert self.proc.wait(timeout=12) == 0
        finally:
            if self.proc.poll() is None:
                self.proc.kill()
                self.proc.wait()


def standalone(exe, profile):
    capture = profile / "recordings"
    capture.mkdir()
    (profile / "config.toml").write_text('recording_directory = ' + json.dumps(capture.as_posix()) + '\n', encoding="utf-8")
    cli = Client(exe, "--mcp", "--config-dir", str(profile))
    try:
        assert cli.send("tools/list")["error"]["code"] == -32002
        tools = cli.initialize()
        assert "sdrx_discover" in tools and "sdrx_trigger_ptt" not in tools
        assert cli.tool("setting", key="source.bias_tee", value=True)["result"]["isError"]
        assert cli.tool("tune", hz="100MHz")["error"]["code"] == -32602
        assert cli.tool("receive", enabled=True, extra=True)["error"]["code"] == -32602
        assert cli.tool("point", az=0, el=0)["error"]["code"] == -32602
        assert cli.call("settings")["settings"]["recording_directory"] == capture.as_posix()
        cli.call("source", source="demo", demo=6)
        cli.call("setting", key="audio.muted", value=True)
        cli.call("setting", key="recording.pre_seconds", value=1)
        cli.call("receive", enabled=True)
        cli.until("state", lambda s: s["ready"])
        assert cli.call("vfo_add")["vfo"] == 1
        assert cli.call("tune", hz=99950000, mode="AM", width=8000)["mode"] == "AM"
        cli.call("mount", decoder="ax25")
        cli.call("analyze")
        result = cli.until("analysis", lambda s: bool(s["result"]))["result"]
        assert result["hz"] == 99950000 and result["modulation"] == "AM", result
        cli.call("discover", minSnr=14, seconds=4, cooldown=50, capture=True, limit=1)
        found = cli.until("signals", lambda s: s["survey"].get("rounds", 0) >= 2)
        assert len(found["signals"]) >= 3, found
        active = cli.until("missions", lambda s: s["active"].get("state") == "recording")["active"]
        assert active["vfo"] >= 2 and active["kind"] == "discovery", active
        assert cli.tool("mission_plan", hz=100025000, seconds=8)["result"]["isError"]
        assert cli.tool("receive", enabled=False)["result"]["isError"]
        cli.call("stop_discovery")
        done = cli.until("missions", lambda s: not s["active"] and s["reports"])["reports"][0]
        report = cli.call("report", id=done["id"])
        assert report["state"] == "completed" and report["writtenBytes"] > 8192, report
        assert not report["decode"]["validated"] and report["analysis"]["samples"] >= 4096
        assert Path(report["report"]).is_file() and Path(report["segments"][0]["metadata"]).is_file()
        assert Path(report["iq"]).stat().st_size == report["iqBytes"]
        after = cli.call("state")
        assert after["running"] and after["vfo"] == 1 and len(after["vfos"]) == 2, after
        assert cli.call("decoders")["active"][0]["key"] == "ax25"
        cli.call("unmount", vfo=1)
        cli.call("vfo_remove", vfo=1)
        cli.call("receive", enabled=False)
        print(json.dumps(dict(tools=len(tools), classified=result["modulation"],
                              detections=[(round(x["hz"]), x.get("analysis", {}).get("modulation")) for x in found["signals"]],
                              state=report["state"], samples=report["analysis"]["samples"], bytes=report["iqBytes"],
                              vfo=report["vfo"], decode=report["decode"]["state"])))
    finally:
        cli.close()


def recovery(exe, profile):
    capture = profile / "observations"
    capture.mkdir()
    (profile / "config.toml").write_text('recording_directory = ' + json.dumps(capture.as_posix()) + '\n', encoding="utf-8")
    cli = Client(exe, "--mcp", "--config-dir", str(profile))
    name = 'Local <script>alert("radio")</script> & "IQ"'
    try:
        cli.initialize("2025-06-18")
        cli.call("setting", key="recording.sigmf", value=True)
        cli.call("setting", key="recording.segment_mb", value=1)
        start = int(time.time()*1000) + 2500
        booked = cli.call("mission_plan", startMs=start, seconds=3, name=name, hz=100025000, audio=True,
                          decoder="none")
        reserve = cli.call("mission_plan", startMs=start+30000, seconds=4, name="cancel", hz=100025000)
    finally:
        cli.close()
    cli = Client(exe, "--mcp", "--config-dir", str(profile))
    try:
        cli.initialize()
        items = cli.call("missions")["queue"]
        assert any(r["id"] == reserve["id"] for r in items)
        cli.call("mission_cancel", id=reserve["id"])
        done = cli.until("missions", lambda m: len(m["reports"]) == 2 and not m["finalizing"])
        assert not done["active"] and not done["queue"]
        session = cli.call("report", id=booked["id"])
        assert session["state"] == "completed" and len(session["segments"]) >= 3, session
        assert len(session["audioSegments"]) >= 1 and not cli.call("state")["running"]
        assert all(Path(part["metadata"]).suffix == ".sigmf-meta" and Path(part["metadata"]).is_file()
                   and Path(part["path"]).stat().st_size == part["bytes"] for part in session["segments"])
        assert sum(part["bytes"] for part in session["segments"]) == session["iqBytes"]
        web = Path(session["html"]).read_text(encoding="utf-8")
        assert "<script>" not in web and "&lt;script&gt;" in web and ".sigmf-meta" in web
        assert len(cli.call("archive", text="alert")["rows"]) == 1
        assert not cli.call("mission_events", id=booked["id"])["rows"]
        assert cli.call("report", id=reserve["id"])["state"] == "cancelled"
        assert cli.tool("report", id="missing")["result"]["isError"]
        interrupted = cli.call("mission_plan", seconds=45, name="interrupt", hz=100025000)
        cli.until("missions", lambda m: m["active"].get("state") == "recording")
    finally:
        # End of stdin models a client session closing during capture.
        cli.close()
    cli = Client(exe, "--mcp", "--mcp-read-only", "--config-dir", str(profile))
    try:
        tools = cli.initialize()
        assert "sdrx_receive" not in tools
        job = cli.call("report", id=interrupted["id"])
        assert job["state"] == "interrupted" and Path(job["report"]).is_file(), job
        assert len(cli.call("archive", offset=1)["rows"]) == 2
        print(json.dumps(dict(restored=booked["state"], segments=len(session["segments"]),
                              stopped=job["state"], html_escaped=True, readonly=len(tools))))
    finally:
        cli.close()


def instruments(exe, profile):
    (profile / "config.toml").write_text('recording_directory = ' + json.dumps(profile.as_posix()) + '\n', encoding="utf-8")
    cli = Client(exe, "--mcp", "--config-dir", str(profile))
    try:
        tools = cli.initialize("2025-03-26")
        cli.call("source", source="demo", demo=0)
        cli.call("receive", enabled=True)
        cli.until("state", lambda s: s["ready"])
        cli.call("replay_buffer", enabled=True)
        cli.call("snr_log", enabled=True, interval=.1)
        cli.call("cfar", enabled=True, training=20, guard=5, exponent=4, minHits=3)
        cli.call("probe_select", tap="processed", integrate=True, seconds=.2)
        frame = cli.until("probe", lambda s: "powerDb" in s["frame"])["frame"]
        assert "trace" not in frame and "scopeI" in cli.call("probe", traces=True)["frame"]
        assert cli.call("slice", baud=1200)["wave"]
        assert cli.tool("vsa", mode="4fsk", baud=0)["result"]["isError"]
        cli.call("vsa", mode="qpsk", baud=2400, timing=True, phase=True)
        vsa = cli.until("probe", lambda s: "samples" in s["frame"])["frame"]
        assert cli.call("hold", enabled=True)["accepted"]
        assert cli.call("probe")["hold"] and vsa["samples"] >= 4096
        cli.call("hold", enabled=False)
        cli.call("ofdm", scfBins=64)
        ofdm = cli.until("probe", lambda s: s["frame"].get("ofdm") and s["frame"].get("samples"))
        assert len(cli.call("scf", index=1)["slice"]) == 128
        cli.call("zoom", span=4000, rbw=20, measurement="carrier")
        zoom = cli.until("probe", lambda s: s["frame"].get("zoomSize", 0) > 0)
        cli.call("probe_select", tap="off")
        cli.call("cfar", enabled=False)
        cli.call("event_search", hours=1, span=240000, hz=100000000)
        cli.until("events", lambda s: not s["busy"])
        cli.call("snr_log", enabled=False)
        state = cli.call("capture_state")
        assert state["snr"]["count"] > 0 and state["replay"]["seconds"] > 0, state
        cli.call("save_buffer")
        clip = cli.until("capture_state", lambda s: not s["replay"]["busy"])["replay"]["file"]
        assert Path(clip).is_file()
        cli.call("receive", enabled=False)
        assert Path(clip).name in cli.call("recordings")["files"]
        assert cli.tool("open_iq", name="../unrelated.wav")["result"]["isError"]
        cli.call("open_iq", name=Path(clip).name)
        assert cli.call("state")["source"] == "file"
        print(json.dumps(dict(receive_tools=len(tools), processed_power=round(frame["powerDb"], 2),
                              vsa_samples=vsa["samples"], ofdm_samples=ofdm["frame"]["samples"],
                              zoom_fft=zoom["frame"]["zoomSize"], replay=True)))
    finally:
        cli.close()


def planning(exe, profile):
    (profile / "config.toml").write_text('recording_directory = ' + json.dumps(profile.as_posix()) + '\n', encoding="utf-8")
    cli = Client(exe, "--mcp", "--config-dir", str(profile))
    try:
        tools = cli.initialize()
        utc = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.000")
        tle = f"OMM,LAB,2026-001A,{utc},15.5,0.0005,51.64,55,100,0,0,U,12346,1,1,0.0001,0,0"
        station = cli.call("station", lat=34.6, lon=110.1, mode="NFM", hz=137100000, tle=tle)
        assert station["lat"] == 34.6
        orbit = cli.call("orbit")
        assert "doppler" in orbit and -90 <= orbit["el"] <= 90
        coverage = cli.call("footprint", lat=orbit["lat"], lon=orbit["lon"], altKm=orbit["alt"])
        assert len(coverage["points"]) >= 32
        pred = cli.call("predict", days=1)
        forecast = cli.until("passes", lambda p: not p["busy"])
        assert pred["forecastId"] == forecast["forecastId"]
        upcoming = next(i for i, p in enumerate(forecast["passes"]) if p["start"] > time.time()*1000+60000 and p.get("end"))
        path = cli.call("passes", index=upcoming)["passPath"]
        assert path[0]["time"] < path[-1]["time"]
        assert cli.tool("pass_schedule", index=upcoming, forecastId="stale")["result"]["isError"]
        assert cli.tool("pass_schedule", index=upcoming)["error"]["code"] == -32602
        assert cli.tool("pass_schedule", index=upcoming, rotor=True, forecastId=pred["forecastId"])["result"]["isError"]
        booked = cli.call("pass_schedule", index=upcoming, decoder="apt", forecastId=pred["forecastId"])
        assert booked["kind"] == "sat" and booked["forecastId"] == pred["forecastId"]
        cli.call("mission_cancel", id=booked["id"])
        assert "az" in cli.call("sky", target="sun", lat=0, lon=10)
        assert "el" in cli.call("pointing", lat=0, lon=179.9, targetLat=.1, targetLon=-179.9, altFt=11000)
        link = cli.call("propagation", hz=100000000, lat=30, lon=179.8, targetLat=30, targetLon=-179.8,
                        terrain="0,500,0")
        assert 38 < link["km"] < 39 and link["clearance"] < 0
        assert "AIS" in cli.call("band", hz=161975000)["description"]
        cli.call("source", source="rtl_tcp")
        cli.call("rtl_tcp", host="127.0.0.1", port=12340, rate=250000)
        assert cli.call("state")["sampleRate"] == 250000 and not cli.call("state")["running"]
        print(json.dumps(dict(passes=len(forecast["passes"]), pointing_samples=len(path), footprint=len(coverage["points"]),
                              protected_rotator=True, stale_rejected=True)))
    finally:
        cli.close()
    cli = Client(exe, "--mcp", "--mcp-physical", "--config-dir", str(profile))
    try:
        physical = cli.initialize()
        assert physical-tools == {"sdrx_point", "sdrx_bias_tee", "sdrx_trigger_ptt"}
        catalog = json.loads((Path(__file__).parents[1] / "api/mcp-tools.json").read_text(encoding="utf-8"))
        assert catalog["tools"] == cli.tools
        assert tools == {name for name, level in catalog["minimumAccess"].items() if level != "physical"}
        assert not cli.call("rotator")["ready"]
        print(json.dumps(dict(physical_schema_count=len(physical), hardware_exercised=False)))
    finally:
        cli.close()


def ownership(exe, profile):
    """Read-only inspection must leave a due receiver job for its owner."""
    capture = profile / "receive"
    capture.mkdir()
    (profile / "config.toml").write_text('recording_directory = ' + json.dumps(capture.as_posix()) + '\n', encoding="utf-8")
    cli = Client(exe, "--mcp", "--config-dir", str(profile))
    try:
        cli.initialize()
        cli.call("setting", key="recording.sigmf", value=True)
        cli.call("setting", key="recording.segment_mb", value=1)
        now = int(time.time()*1000)
        queued = cli.call("mission_plan", startMs=now+2200, hz=144800000, seconds=7,
                          name="Out of band", decoder="none", width=15000)
    finally:
        cli.close()
    review = Client(exe, "--mcp", "--mcp-read-only", "--config-dir", str(profile))
    try:
        names = review.initialize("2024-11-05")
        catalog = json.loads((Path(__file__).parents[1] / "api/mcp-tools.json").read_text(encoding="utf-8"))
        assert names == {name for name, level in catalog["minimumAccess"].items() if level == "read"}
        assert "sdrx_missions" in names and "sdrx_discover" not in names and "sdrx_mission_plan" not in names
        assert review.tool("mission_cancel", id=queued["id"])["error"]["code"] == -32602
        duplicate = subprocess.run([exe, "--mcp", "--config-dir", str(profile)], input=b"", capture_output=True, timeout=5)
        assert duplicate.returncode == 2 and b"profile in use" in duplicate.stderr, duplicate
        assert "sources" in review.call("devices")
        assert "active" in review.call("decoders")
        assert "replay" in review.call("capture_state")
        assert "version" in review.call("state")
        time.sleep(max(0, (now+2850)/1000-time.time()))
        assert not review.call("state")["running"] and not list(capture.iterdir())
        assert review.call("missions")["queue"][0]["id"] == queued["id"]
    finally:
        review.close()
    cli = Client(exe, "--mcp", "--config-dir", str(profile))
    try:
        cli.initialize()
        active = cli.until("missions", lambda s: s["active"].get("state") == "recording")["active"]
        assert active["centerHz"] != 100000000 and active["startDelayMs"] > 500
        cli.until("missions", lambda s: bool(s["reports"]) and not s["finalizing"])
        session = cli.call("report", id=queued["id"])
        assert session["state"] == "completed" and session["analysis"].get("attempts", 0) == 0, session
        assert not session.get("mounted") and session["decode"]["state"] == "not-attempted"
        assert cli.call("state")["centerHz"] == 100000000
        assert len(session["segments"]) > 1
        assert cli.tool("mission_replay", id=queued["id"], segment=len(session["segments"]))["result"]["isError"]
        replay = cli.call("mission_replay", id=queued["id"], segment=1)
        assert Path(session["segments"][1]["metadata"]).name in replay["status"]
        assert cli.call("state")["source"] == "file"
        print(json.dumps(dict(readonly=len(names), duplicate_rejected=True, deferred=True, center=active["centerHz"],
                              start_delay=active["startDelayMs"], segments=len(session["segments"]), replay=1, trials=0)))
    finally:
        cli.close()


def frontends(exe, profile):
    """Exercise input configuration, bounded acquisition and target provenance."""
    capture = profile / "recordings"
    capture.mkdir()
    (profile / "config.toml").write_text('recording_directory = ' + json.dumps(capture.as_posix()) + '\n', encoding="utf-8")
    cli = Client(exe, "--mcp", "--config-dir", str(profile))
    try:
        tools = cli.initialize()
        assert "sdrx_frontend" in tools and "sdrx_save_trigger" in tools
        for source, key, value in [("spyserver", "decimation", 3), ("rfspace", "bits", 16),
                                   ("udp_iq", "rate", 250000), ("remoteiq", "port", 54001), ("kiwi", "port", 8120)]:
            cli.call("source", source=source)
            opts = cli.call("frontend_option", key=key, value=value)
            assert opts["options"][key] == value and not opts["status"]["connected"]
            assert cli.call("frontend")["source"] == source
        assert cli.tool("frontend_option", key="port", value=True)["result"]["isError"]
        assert cli.tool("frontend_option", key="biasTee", value=True)["error"]["code"] == -32602
        assert cli.tool("refresh_frontend")["result"]["isError"]
        assert cli.call("source", source="demo", demo=1)["source"] == "demo"
        scan = cli.call("scan_options", mode="range", peakSkip=True, autoMode=True, dwellMs=45,
                        holdSeconds=3.5, exclusions="100000000, 100025000")
        assert scan == cli.call("bookmarks")["scan"] and scan["mode"] == "range" and scan["holdSeconds"] == 3.5
        assert not cli.call("scan_options", exclusions="")["exclusions"]
        cli.call("receive", enabled=True)
        ready = cli.until("state", lambda s: s["ready"])
        assert cli.tool("frontend_option", key="rate", value=500000)["result"]["isError"]
        assert cli.tool("dual", enabled=True)["result"]["isError"]
        assert not cli.call("capture_state")["dual"]["active"]
        assert cli.tool("mount", decoder="vor", lat=1.5)["result"]["isError"]
        cli.call("mount", decoder="vor", lat=1.5, lon=-1.5, declination=2, name="LAB")
        cli.call("unmount", vfo=ready["vfo"])
        assert cli.tool("trigger", enabled=True)["result"]["isError"]
        cli.call("trigger", enabled=True, track="amplitude", edge="level", threshold=-150, widthUs=60)
        clip = cli.until("trigger_view", lambda t: "marker" in t)
        assert "points" not in clip and not clip["armed"]
        assert len(cli.call("trigger_view", cursor=.25, zoom=2, traces=True)["points"]) == 1536
        saved = cli.call("save_trigger")
        complete = cli.until("trigger_view", lambda t: not t["busy"])
        assert Path(complete["result"]).name == saved["file"]
        data = capture / saved["file"]
        metadata = json.loads(data.with_suffix(".sigmf-meta").read_text(encoding="utf-8"))
        assert data.stat().st_size == round(.7*ready["sampleRate"])*8
        assert metadata["annotations"][-1]["sdrx:trigger"]["absolute_sample"] == clip["marker"]
        cli.call("trigger", enabled=False)
        job = cli.call("mission_plan", hz=ready["frequencyHz"], kind="beacon", name="Follow-up",
                       targetId="LAB", targetLat=1.5, targetLon=-1.5, decoder="none", seconds=3)
        assert job["targetId"] == "LAB"
        cli.until("missions", lambda m: m["reports"] and m["reports"][0]["id"] == job["id"])
        report = cli.call("report", id=job["id"])
        assert report["state"] == "completed" and report["targetId"] == "LAB"
        targets = cli.call("targets", id=job["id"])
        assert targets["utcMs"] == report["finished"] and targets["targets"] == [] and targets["replay"]
        assert cli.tool("targets", id="unknown")["result"]["isError"]
        print(json.dumps(dict(receive_tools=len(tools), stopped_frontends=5, triggered_samples=data.stat().st_size//8,
                              vor_reference=True, target=job["targetId"], archive_scope=True)))
    finally:
        cli.close()


def udp_source(cli, rate, center):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.bind(("127.0.0.1", 0))
        dest = probe.getsockname()
    cli.call("source", source="udp_iq")
    for key, value in [("host", dest[0]), ("port", dest[1]), ("rate", rate)]:
        cli.call("frontend_option", key=key, value=value)
    cli.call("setting", key="source.remove_dc", value=False)
    cli.call("center", hz=center)
    cli.call("receive", enabled=True)
    return dest


def event_followup(exe, profile):
    """Schedule an observation from an active CFAR peak. Check the on-disk evidence and archived telemetry scope."""
    (profile / "config.toml").write_text('recording_directory = ' + json.dumps(profile.as_posix()) + '\n', encoding="utf-8")
    cli = Client(exe, "--mcp", "--config-dir", str(profile))
    try:
        tools = cli.initialize()
        cli.call("source", source="demo", demo=6)
        cli.call("setting", key="recording.segment_mb", value=1)
        cli.call("receive", enabled=True)
        cli.until("state", lambda s: s["ready"])
        cli.call("cfar", enabled=True, minHits=2, holdMs=1200)
        near = lambda e: abs(e["frequency"]-99950000) < 80
        events = cli.until("events", lambda s: any(map(near, s["active"])))
        am = next(e for e in events["active"] if near(e))
        assert cli.tool("event_plan", eventKey="stale/1", seconds=3)["result"]["isError"]
        job = cli.call("event_plan", eventKey=am["eventKey"], seconds=4, mode="AM", width=8000)
        assert job["kind"] == "cfar" and job["targetId"] == am["eventKey"]
        cli.call("cfar", enabled=False)
        cli.until("missions", lambda m: m["reports"] and m["reports"][0]["id"] == job["id"])
        report = cli.call("report", id=job["id"], offset=1, limit=2)
        saved = json.loads(Path(report["report"]).read_text(encoding="utf-8"))
        assert report["segmentCount"] == len(saved["segments"]) >= 3
        assert report["segmentOffset"] == 1 and report["segments"] == saved["segments"][1:3]
        assert saved["spectrumEvent"]["eventKey"] == am["eventKey"] and saved["state"] == "completed"
        assert saved["analysis"]["modulation"] == "AM" and not saved["decode"]["validated"]
        assert am["eventKey"] in Path(report["html"]).read_text(encoding="utf-8")
        print(json.dumps(dict(receive_tools=len(tools), event_key_preserved=True, modulation=saved["analysis"]["modulation"],
                              frames=saved["decode"]["frames"], dropped=saved["droppedSamples"], iq_bytes=saved["iqBytes"],
                              segments=report["segmentCount"], page_size=len(report["segments"]))))
    finally:
        cli.close()


def rs41_burst():
    import math
    frame = bytes.fromhex((Path(__file__).parent / "data/rs41-position.hex").read_text(encoding="ascii"))
    assert len(frame) == 320
    sample = struct.Struct("<ff")
    phase = 0
    burst = bytearray()
    for octet in frame:
        for b in range(8):
            step = math.pi/10 if octet & (1 << b) else -math.pi/10
            for _ in range(10):
                phase += step
                burst.extend(sample.pack(.5*math.cos(phase), .5*math.sin(phase)))
    return burst


def wait_udp(cli, feed, dest, block):
    # The worker binds asynchronously. Make sure the receiver has read
    # actual samples before requesting a timed observation.
    ready_by = time.monotonic()+4
    while not cli.call("state")["ready"]:
        assert time.monotonic() < ready_by, "No UDP input"
        feed.sendto(block, dest)
        time.sleep(1/60)


def resumed_sigmf(exe, profile):
    """A recovered stream is live at close, but its two UTC epochs must stay separate."""
    (profile / "config.toml").write_text('recording_directory = ' + json.dumps(profile.as_posix()) + '\n', encoding="utf-8")
    cli = Client(exe, "--mcp", "--config-dir", str(profile))
    feed = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        cli.initialize()
        cli.call("setting", key="recording.sigmf", value=True)
        cli.call("setting", key="display.language", value="en")
        dest = udp_source(cli, 48000, 400000000)
        tone = struct.pack("<ff", .5, 0)*800
        wait_udp(cli, feed, dest, tone)
        job = cli.call("mission_plan", hz=400000000, mode="RAW", width=14000, seconds=6, name="Two UTC epochs")
        cli.until("missions", lambda m: m["active"].get("state") == "recording")
        for _ in range(12):
            feed.sendto(tone, dest)
        stalled = cli.until("state", lambda s: s["lastIqAgeMs"] > 2100, timeout=4)
        assert stalled["recordingIq"] and stalled["capture"]["iq"]["unknownGaps"] == 0, stalled
        resumed = time.time()
        saw_gap = False
        for i in range(360):
            feed.sendto(tone, dest)
            if i % 10 == 0:
                live = cli.call("state")
                if not live["recordingIq"]:
                    break
                if live["lastIqAgeMs"] < 500 and live["capture"]["iq"]["unknownGaps"] == 1:
                    saw_gap = True
            time.sleep(1/60)
        assert saw_gap, live
        cli.until("missions", lambda m: m["reports"] and m["reports"][0]["id"] == job["id"])
        report = cli.call("report", id=job["id"])
        assert report["state"] == "incomplete" and report["lastIqAgeMs"] < 1000, report
        assert report["unknownGaps"] == 1 and not report["droppedSamples"] and not report["writerDrops"]
        assert report["segmentCount"] == 2, report["segments"]
        parts = [json.loads(Path(p["metadata"]).read_text(encoding="utf-8")) for p in report["segments"]]
        stamps = [datetime.datetime.fromisoformat(p["captures"][0]["core:datetime"].replace("Z", "+00:00")).timestamp() for p in parts]
        assert stamps[1]-stamps[0] > 2 and abs(stamps[1]-resumed) < 1, stamps
        boundary = parts[1]["annotations"][0]
        assert boundary["core:sample_start"] == 0 and boundary["sdrx:rf"]["session_frame"] == 9600, boundary
        assert boundary["sdrx:rf"]["unknown_length"] and boundary["sdrx:rf"]["gap_reason"] == "clock_jump"
        html = Path(report["html"]).read_text(encoding="utf-8")
        assert "IQ gaps of unknown length" in html and "Time since last IQ at close" in html
        assert "First sample in window" in html and "New samples" in html
        print(json.dumps(dict(segments=len(parts), utc_distance_s=round(stamps[1]-stamps[0], 3),
                              gap_at=boundary["sdrx:rf"]["session_frame"], live_gap=saw_gap,
                              idle_ms=round(report["lastIqAgeMs"]), state=report["state"])))
    finally:
        feed.close()
        cli.close()


def stalled_mission(exe, profile):
    """A long input pause cannot exhaust the retry budget or count as a complete recording."""
    (profile / "config.toml").write_text('recording_directory = ' + json.dumps(profile.as_posix()) + '\n', encoding="utf-8")
    cli = Client(exe, "--mcp", "--config-dir", str(profile))
    feed = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        cli.initialize()
        dest = udp_source(cli, 48000, 400000000)
        tone = struct.pack("<ff", .5, 0)*800
        wait_udp(cli, feed, dest, tone)
        job = cli.call("mission_plan", hz=400000000, mode="RAW", width=14000, seconds=17, name="Intermittent input")
        cli.until("missions", lambda m: m["active"].get("state") == "recording")
        feed.sendto(tone, dest)
        feed.sendto(tone, dest)
        cli.call("analyze")
        # A manual query must end after its own timeout. The mission still
        # has time left and should keep waiting for its first usable window.
        cli.until("analysis", lambda s: s["result"].get("error") == "insufficient-samples", timeout=9)
        active = cli.call("missions")["active"]
        assert not active.get("analysis") and not active.get("observationsLog"), active
        for _ in range(8):
            feed.sendto(tone, dest)
        cli.until("missions", lambda m: m["active"].get("observationsLog"), timeout=3)
        time.sleep(2.1)  # The first retry is due, with no new samples yet.
        first = cli.call("missions")["active"]["observationsLog"]
        assert len(first) == 1 and not first[0].get("decoder"), first
        burst = rs41_burst()
        resumed = time.time_ns() // 1_000_000
        for p in range(0, len(burst), 6400):
            feed.sendto(burst[p:p+6400], dest)
        cli.until("missions", lambda m: m["reports"] and m["reports"][0]["id"] == job["id"])
        report = cli.call("report", id=job["id"])
        history = report["observationsLog"]
        ends = [int(item["sourceIndex"]) + item["inputSamples"] for item in history]
        assert all(a < b for a, b in zip(ends, ends[1:])), history
        assert report.get("mounted") == "rs41" and report.get("snapshotPackets") == 1, history
        assert abs(history[-1]["windowUtcMs"]-resumed) < 1000, history
        assert history[-1]["inputSamples"] == len(burst)//8, history
        assert report["state"] == "incomplete" and report["lastIqAgeMs"] > 1000, report
        assert report["recordedSeconds"] > 0 and report["droppedSamples"] == 0 and report["unknownGaps"] == 2
        saved = json.loads(Path(report["report"]).read_text(encoding="utf-8"))
        assert saved["unknownGaps"] == 2 and saved["lastIqAgeMs"] == report["lastIqAgeMs"]
        gaps = []
        for part in saved["segments"]:
            metadata = json.loads(Path(part["metadata"]).read_text(encoding="utf-8"))
            for event in metadata.get("rf_events", metadata.get("annotations", [])):
                rf = event.get("sdrx:rf", {})
                if "clock_jump" in rf.get("gap_reason", ""):
                    assert rf["unknown_length"] and not rf["source_index_exact"] and not rf["known_lost_samples"], rf
                    gaps.append(rf["session_frame"])
        assert gaps == [1600, 8000], gaps
        print(json.dumps(dict(stalled_observations=len(first), samples=ends, snapshot=report["snapshotPackets"],
                              clock_breaks=gaps, time_error_ms=history[-1]["windowUtcMs"]-resumed,
                              state=report["state"], idle_ms=round(report["lastIqAgeMs"]))))
    finally:
        feed.close()
        cli.close()


def fresh_iq(exe, profile):
    """A stopped UDP stream must not confirm stale samples or leak old packets into a mission."""
    sample = struct.Struct("<ff")
    burst = rs41_burst()
    capture = profile / "sonde"
    capture.mkdir()
    (profile / "config.toml").write_text('recording_directory = ' + json.dumps(capture.as_posix()) + '\n', encoding="utf-8")
    cli = Client(exe, "--mcp", "--config-dir", str(profile))
    feed = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        cli.initialize()
        dest = udp_source(cli, 48000, 400000000)
        cli.call("replay_buffer", enabled=True)
        cli.call("discover", minSnr=16, seconds=3, limit=1, capture=True)
        # One independent burst only. A timer expiring cannot count as a second observation.
        time.sleep(.15)
        for p in range(0, len(burst), 6400):
            feed.sendto(burst[p:p+6400], dest)
        found = cli.until("signals", lambda s: s["survey"].get("rounds") == 1)
        assert found["signals"] and all(s["observations"] == 1 for s in found["signals"])
        time.sleep(2.05)
        assert cli.call("signals")["survey"]["rounds"] == 1 and not cli.call("missions")["active"]
        cli.call("stop_discovery")
        cli.call("record", kind="iq", enabled=True)
        booked = cli.call("mission_plan", hz=400000000, mode="RAW", width=14000, seconds=8, name="Sonde")
        cli.until("missions", lambda m: m["active"].get("state") == "waiting")
        cli.call("record", kind="iq", enabled=False)
        cli.until("missions", lambda m: m["active"].get("state") == "recording")
        for _ in range(8):
            feed.sendto(sample.pack(.5, 0)*800, dest)
        initial = cli.until("missions", lambda m: m["active"].get("observationsLog"), timeout=4)["active"]
        assert not initial.get("mounted") and not initial.get("snapshotPackets"), initial["observationsLog"]
        # The first new position must be acquired from samples after the recording boundary.
        end = time.monotonic()+10
        while time.monotonic() < end and cli.call("missions")["active"]:
            for p in range(0, len(burst), 6400):
                feed.sendto(burst[p:p+6400], dest)
                time.sleep(1/60)
        cli.until("missions", lambda m: m["reports"] and m["reports"][0]["id"] == booked["id"])
        report = cli.call("report", id=booked["id"])
        assert report.get("mounted") == "rs41" and report["state"] == "completed", report.get("observationsLog")
        targets = cli.call("targets", id=booked["id"])["targets"]
        assert len(targets) == 1 and targets[0]["id"] == "TEST0041", targets
        assert abs(targets[0]["lat"]) < .001 and abs(targets[0]["lon"]-90) < .001
        print(json.dumps(dict(stalled_rounds=1, waiting_released=True, old_packets=0, decoder=report["mounted"],
                              observations=len(report["observationsLog"]), target=targets[0]["id"], events=report["archivedEvents"])))
    finally:
        feed.close()
        cli.close()


def acars_udp(exe, profile):
    """Optional independent audio fixture, remodulated into a local GNU Radio CF32 stream."""
    fixture = os.environ.get("SDRX_ACARS_CAPTURE")
    if not fixture:
        return
    source = Path(fixture).read_bytes()
    start = source.index(b"data", 36) + 8
    assert struct.unpack_from("<HI", source, 22) == (4, 12500)
    # Lane 3 has a pair of short bursts. Preserve the original audio samples.
    audio = list(struct.iter_unpack("<hhhh", source[start:]))[17500:33750]
    iq = b"".join(struct.pack("<ff", .6+frame[2]/65536, 0)*2 for frame in audio)
    capture = profile / "air"
    capture.mkdir()
    (profile / "config.toml").write_text('recording_directory = ' + json.dumps(capture.as_posix()) + '\n', encoding="utf-8")
    stop = threading.Event()

    def supply():
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as feed:
            start = time.monotonic()
            sent = 0
            while not stop.is_set():
                for pos in range(0, len(iq), 4000):
                    block = iq[pos:pos+4000]
                    feed.sendto(block, dest)
                    sent += len(block)
                    if stop.wait(max(0, start+sent/200000-time.monotonic())):
                        return

    cli = Client(exe, "--mcp", "--config-dir", str(profile))
    thread = threading.Thread(target=supply, daemon=True)
    try:
        cli.initialize()
        dest = udp_source(cli, 25000, 131550000)
        thread.start()
        cli.until("state", lambda s: s["ready"])
        job = cli.call("mission_plan", hz=131550000, mode="AM", width=12500, seconds=7, name="Air data")
        cli.until("missions", lambda m: m["reports"] and m["reports"][0]["id"] == job["id"], timeout=15)
        report = cli.call("report", id=job["id"])
        assert report["state"] == "completed" and report.get("mounted") == "acars", report.get("observationsLog")
        assert report["analysis"]["decode"]["validated"] and report["decode"]["validated"]
        events = cli.call("mission_events", id=job["id"])["rows"]
        assert {item["phase"] for item in events} == {"snapshot", "stream"}
        assert len(events) == report["archivedEvents"] == report["snapshotPackets"]+report["packets"]
        assert all(item["kind"] == "acars" and item["mission"] == job["id"] for item in events)
        print(json.dumps(dict(receiver=report["source"], decoder=report["mounted"], decisions=report["observationsLog"],
                              snapshot=report["snapshotPackets"], stream=report["packets"], dropped=report["droppedSamples"])))
    finally:
        stop.set()
        if thread.is_alive():
            thread.join(1)
        cli.close()


def main():
    p = argparse.ArgumentParser()
    p.add_argument("exe", type=Path)
    checks = (standalone, recovery, instruments, planning, ownership, frontends, fresh_iq, acars_udp, event_followup,
              stalled_mission, resumed_sigmf)
    p.add_argument("--check", choices=["all", *(check.__name__ for check in checks)], default="all")
    args = p.parse_args()
    for check in checks:
        if args.check in ("all", check.__name__):
            with tempfile.TemporaryDirectory(prefix="sdrx-mission-") as folder:
                check(args.exe.resolve(), Path(folder))


if __name__ == "__main__":
    main()
