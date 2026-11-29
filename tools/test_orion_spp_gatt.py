#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Measure Orion SPP RX and GATT notifications with a native Windows Bluetooth adapter."""

import argparse
import json
import os
from pathlib import Path
import re
import select
import subprocess
import time

from capture_orion_frame import open_console, wait_ready
from test_orion_lan_rx import Console


PROFILES = {
    "notify-1m": (False, 1, 0),
    "spp": (True, 0, 0),
    "spp-ble-idle-1m": (True, 1, 0),
    "dual-1m": (True, 1, 0),
    "dual-1m-paced": (True, 1, 124000),
    "notify-2m": (False, 2, 0),
    "dual-2m": (True, 2, 0),
    "dual-2m-paced": (True, 2, 124000),
}

SPP_FIELDS = ("channel", "connected", "peer", "rx_bytes", "invalid", "max_chunk",
              "bt_state", "bt_visible", "bt_pending", "audio_stream")
GATT_FIELDS = ("mtu", "payload", "ci", "latency", "tx_phy", "rx_phy", "dle_tx", "dle_rx",
               "tx_time_us", "rx_time_us", "rx_frames", "tx_frames", "tx_errors")
SECRETS = re.compile(rb"(?im)^(.*(?:Link Key|BLE LTK|BLE IRK|passwd|password|WPA PSK)[:=]).*$")


def windows_path(path):
    return subprocess.check_output(["wslpath", "-w", str(path)], text=True).strip()


def sync_clocks(python):
    code = "import sys,time; [print(time.time_ns(), flush=True) for line in sys.stdin]"
    readings = []
    with subprocess.Popen([str(python), "-u", "-c", code], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        for _ in range(12):
            before = time.time_ns()
            proc.stdin.write(b"stamp\n")
            proc.stdin.flush()
            windows = int(proc.stdout.readline())
            after = time.time_ns()
            readings.append({"offset_ns": windows - (before + after) // 2, "uncertainty_ns": (after - before) // 2})
        proc.stdin.close()
    return {"readings": readings, **min(readings, key=lambda value: value["uncertainty_ns"])}


def events(path):
    for line in path.read_bytes().splitlines():
        try:
            yield json.loads(line)
        except ValueError:
            continue


class Board(Console):
    def __init__(self, fd, uart, timeline):
        super().__init__(fd)
        self.uart = uart
        self.timeline = timeline
        self.saved = 0

    def save(self):
        end = self.data.rfind(b"\n") + 1
        self.uart.write(SECRETS.sub(rb"\1 [redacted]", self.data[self.saved:end]))
        self.uart.flush()
        self.saved = end

    def expect(self, *args, **kwargs):
        try:
            return super().expect(*args, **kwargs)
        finally:
            self.save()

    def drain(self, seconds):
        until = time.monotonic() + seconds
        while time.monotonic() < until:
            if not select.select([self.fd], [], [], max(0, until - time.monotonic()))[0]:
                break
            try:
                self.data.extend(os.read(self.fd, 8192))
            except BlockingIOError:
                continue
            self.save()

    def emit(self, event, **fields):
        self.timeline.write(json.dumps(dict(event=event, epoch_ns=time.time_ns(), **fields)) + "\n")
        self.timeline.flush()

    def snapshot(self, transport, **labels):
        spp = transport == "spp"
        command = "spp_bench" if spp else "gatt_bench_stats"
        prefix = b"SPP BENCH connected=" if spp else b"GATT BENCH rx_frames="
        required = SPP_FIELDS if spp else GATT_FIELDS
        for _ in range(5):
            before, start = time.time_ns(), time.monotonic_ns()
            line = self.expect(prefix + rb"[^\r\n]+\r?\n", self.send(command), seconds=5)[0]
            values = {k.decode(): int(v) if re.fullmatch(rb"-?\d+", v) else v.decode()
                      for k, v in re.findall(rb"(\w+)=([^\s]+)", line)}
            missing = [k for k in required if k not in values or (k != "peer" and not isinstance(values[k], int))]
            if not missing:
                values.update(wall_ns=(before + time.time_ns()) // 2, mono_ns=(start + time.monotonic_ns()) // 2)
                self.emit(transport, **labels, **values)
                return values
            self.emit("incomplete_snapshot", transport=transport, missing=missing, **labels)
        raise RuntimeError(f"Repeated incomplete {transport} snapshots")

    def spp_action(self, action, visible=None):
        pattern = rb"SPP BENCH command=" + action.encode() + rb" rc=(-?\d+)"
        for _ in range(4):
            reply = self.expect(pattern, self.send("spp_bench " + action), seconds=5)
            if int(reply[1]) == 0:
                if visible is None:
                    self.drain(.4)
                    return
                for _ in range(8):
                    status = self.snapshot("spp", phase=action)
                    if status["bt_visible"] == visible and not status["bt_pending"]:
                        return
                    self.drain(.25)
            self.drain(.3)
        raise RuntimeError(f"Cannot apply Classic Bluetooth action {action}")


class WindowsProbe:
    def __init__(self, args, label, mode, options):
        self.log = args.out / f"{label}.{mode}.jsonl"
        self.stop = args.out / f"{label}.{mode}.stop"
        self.release = self.stop.with_suffix(".release")
        launch = [str(args.windows_python), "-u", windows_path(args.probe), mode, args.address,
                  "--seconds", str(args.duration + 65), "--stop", windows_path(self.stop), *options]
        if mode == "spp":
            launch.extend(("--release", windows_path(self.release)))
        with self.log.open("wb") as output:
            self.proc = subprocess.Popen(launch, stdout=output, stderr=subprocess.STDOUT)

    def event(self, kind, board, timeout):
        until = time.monotonic() + timeout
        while time.monotonic() < until:
            rows = list(events(self.log))
            match = next((row for row in rows if row["event"] == kind), None)
            if match:
                return match
            error = next((row for row in rows if row["event"] == "error"), None)
            if error or self.proc.poll() is not None:
                raise RuntimeError(f"{self.log.name} failed: {error or self.proc.returncode}")
            board.drain(.15)
        raise TimeoutError(f"{self.log.name} did not emit {kind}")

    def close(self, board):
        self.stop.touch()
        self.release.touch()
        until = time.monotonic() + 10
        while self.proc.poll() is None and time.monotonic() < until:
            board.drain(.15)
        if self.proc.poll() is None:
            self.proc.terminate()
        self.proc.wait(timeout=5)
        self.stop.unlink(missing_ok=True)
        self.release.unlink(missing_ok=True)


def run_profile(board, args, label, offset):
    use_spp, phy, rate = PROFILES[label]
    idle = label == "spp-ble-idle-1m"
    classic = le = None
    try:
        if use_spp:
            board.spp_action("show", visible=1)
            channel = board.snapshot("spp", phase="listen")["channel"]
            classic = WindowsProbe(args, label, "spp", ["--channel", str(channel), "--rate", str(rate)])
            classic.event("ready", board, 29)
            for _ in range(8):
                if board.snapshot("spp", phase="connected")["connected"]:
                    break
                board.drain(.2)
            else:
                raise RuntimeError("Orion did not report an RFCOMM connection")
        if phy:
            board.send("orion_ble hide")
            board.drain(.35)
            board.expect(rb"MicroPixel BLE connectable advertising started", board.send("orion_ble advertise"))
            le = WindowsProbe(args, label, "notify", ["--phy", str(phy), "--interval", str(args.interval),
                                                       "--payload", str(args.payload), "--idle" if idle else "--packets"])
            le.event("ready", board, 42)
        board.drain(1.5)
        spp_rows, gatt_rows = [], []
        start = time.monotonic()
        while True:
            index = len(spp_rows)
            spp = board.snapshot("spp", profile=label, sample=index)
            link = board.snapshot("gatt", profile=label, sample=index)
            if bool(spp["connected"]) != use_spp or spp["audio_stream"] == 2 or (not use_spp and spp["bt_state"] != 1):
                raise RuntimeError(f"Unexpected Classic Bluetooth state in {label}: {spp}")
            if bool(link["mtu"]) != bool(phy) or link["rx_frames"]:
                raise RuntimeError(f"Unexpected BLE state or data writes in {label}: {link}")
            if phy and ((link["tx_phy"], link["rx_phy"]) != (phy, phy) or
                        (not idle and link["payload"] != args.payload)):
                raise RuntimeError(f"Requested PHY or ATT size was not applied in {label}: {link}")
            if (classic and classic.proc.poll() is not None) or (le and le.proc.poll() is not None):
                raise RuntimeError(f"Windows worker exited before the end of {label}")
            spp_rows.append(spp)
            gatt_rows.append(link)
            if time.monotonic() >= start + args.duration:
                break
            wake = min(start + args.duration, start + index + 1)
            board.drain(max(0, wake - time.monotonic()))
        entry = {"profile": label, "spp_paced_bytes_per_second": rate}
        if le:
            le.stop.touch()
            end = le.event("receive_complete", board, 10)
            if end["gaps"] or end["invalid"]:
                raise RuntimeError(f"GATT integrity failed in {label}: {end}")
            if len({tuple(row[k] for k in GATT_FIELDS[:10]) for row in gatt_rows}) != 1:
                raise RuntimeError(f"BLE connection parameters changed during {label}")
            first, last = gatt_rows[0], gatt_rows[-1]
            if idle and first["tx_frames"] != last["tx_frames"]:
                raise RuntimeError("The idle BLE link sent GATT notifications")
            seconds = (last["mono_ns"] - first["mono_ns"]) / 1e9
            delivered = sum(row["size"] for row in events(le.log) if row["event"] == "notify" and
                            first["wall_ns"] <= row["epoch_ns"] - offset < last["wall_ns"])
            entry.update(gatt_kbps=delivered * .008 / seconds, gatt_bytes=delivered, gatt_seconds=seconds,
                         notifications=end, ble_idle=idle, link={k: first[k] for k in GATT_FIELDS[:10]})
        if classic:
            classic.stop.touch()
            end = classic.event("send_complete", board, 12)
            until = time.monotonic() + 10
            while True:
                actual = board.snapshot("spp", profile=label, phase="drain")
                if actual["rx_bytes"] >= end["sent"] or time.monotonic() >= until:
                    break
                board.drain(.12)
            if actual["rx_bytes"] != end["sent"] or actual["invalid"]:
                raise RuntimeError(f"SPP stream integrity failed in {label}: {actual}, sent={end['sent']}")
            first, last = spp_rows[0], spp_rows[-1]
            seconds = (last["mono_ns"] - first["mono_ns"]) / 1e9
            received = last["rx_bytes"] - first["rx_bytes"]
            entry.update(spp_kbps=received * .008 / seconds, spp_bytes=received, spp_seconds=seconds,
                         spp_verified_bytes=end["sent"], spp_peer=actual["peer"], spp_max_chunk=actual["max_chunk"])
        board.emit("profile_complete", **entry)
        return entry
    finally:
        try:
            if le:
                le.close(board)
        finally:
            if classic:
                classic.close(board)
            board.send("orion_ble hide")
            board.drain(1)
            if board.snapshot("gatt", phase="cleanup")["mtu"]:
                board.send("orion_ble disconnect")
                board.drain(1)
            status = board.snapshot("spp", phase="cleanup")
            if status["bt_state"] != 1:
                board.spp_action("disconnect")
                board.drain(.7)
            board.spp_action("hide", visible=0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True, type=Path)
    parser.add_argument("--address", required=True, help="Orion public Bluetooth address")
    parser.add_argument("--windows-python", required=True, type=Path, help="Native python.exe with Bleak installed")
    probe = Path(__file__).resolve().parent / "windows/spp_gatt_throughput.py"
    parser.add_argument("--probe", type=Path, default=probe, help="Override the bundled Windows probe")
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--duration", type=float, default=25)
    parser.add_argument("--interval", type=int, default=6)
    parser.add_argument("--payload", type=int, default=497)
    parser.add_argument("--profiles", nargs="+", choices=PROFILES,
                        default=["notify-1m", "spp", "dual-1m", "dual-1m-paced", "notify-2m", "dual-2m-paced"])
    args = parser.parse_args()
    if args.duration < 3 or not 6 <= args.interval <= 80 or not 5 <= args.payload <= 497:
        parser.error("Duration must be at least 3 s, interval 6–80, and payload 5–497 bytes")
    args.out.mkdir(parents=True)
    clocks = sync_clocks(args.windows_python)
    (args.out / "clocks.json").write_text(json.dumps(clocks, indent=2))
    results, failures = [], []
    with open_console(args.port) as fd, (args.out / "uart.raw.log").open("wb") as uart, (
        args.out / "timeline.jsonl"
    ).open("w") as timeline:
        wait_ready(fd, 20)
        board = Board(fd, uart, timeline)
        expected = rb"Local public addr\s*:\s*" + re.escape(args.address.upper().encode())
        board.expect(expected, board.send("ble_read_local_address"))
        board.send("mpx stop weather")
        board.send("mpx stop netease-music")
        board.expect(rb"Channel: [^\r\n]+", board.send("wifi_sta_info"))
        board.expect(rb"coex hardware_configured=[^\r\n]+", board.send("wifi_coex_status"))
        board.spp_action("hide", visible=0)
        for profile in args.profiles:
            try:
                result = run_profile(board, args, profile, clocks["offset_ns"])
                results.append(result)
                print(json.dumps(result), flush=True)
            except (RuntimeError, TimeoutError) as error:
                failures.append({"profile": profile, "error": str(error)})
                board.emit("profile_failed", **failures[-1])
                print(json.dumps(failures[-1]), flush=True)
    report = {"profiles": results, "failures": failures}
    (args.out / "results.json").write_text(json.dumps(report, indent=2))
    return bool(failures)


if __name__ == "__main__":
    raise SystemExit(main())
