# SPDX-License-Identifier: Apache-2.0
"""Use the Windows Bluetooth radio for Orion's SPP and GATT throughput diagnostics."""

import argparse
import asyncio
import contextlib
import json
from pathlib import Path
import socket
import time


SERVICE = "79180b9c-f9dc-47b2-a71b-4cd98f201203"
ADV = "79180b9c-f9dc-47b2-a71b-4cd98f201201"
NOTIFY = "79180b9c-f9dc-47b2-a71b-4cd98f201205"
CONTROL = "79180b9c-f9dc-47b2-a71b-4cd98f201206"
SPP_BLOCK = bytes(range(256)) * 32


def emit(event, **fields):
    print(json.dumps(dict(event=event, epoch_ns=time.time_ns(), **fields)), flush=True)


def stopped(args, deadline):
    return time.monotonic() >= deadline or (args.stop and args.stop.exists())


def connect_spp(address, channel):
    for attempt in range(2):
        link = socket.socket(socket.AF_BLUETOOTH, socket.SOCK_STREAM, socket.BTPROTO_RFCOMM)
        try:
            link.settimeout(12)
            link.connect((address, channel))
            return link
        except OSError as error:
            link.close()
            if attempt or not (isinstance(error, TimeoutError) or getattr(error, "winerror", 0) == 10051):
                raise
            emit("connect_retry", error=str(error))
            time.sleep(1)


def spp(args):
    with connect_spp(args.address, args.channel) as link:
        link.settimeout(4)
        emit("ready", transport="spp", peer=link.getpeername(), rate=args.rate)
        data = memoryview(SPP_BLOCK)
        start = last = time.monotonic()
        deadline = start + args.seconds
        sent = 0
        while not stopped(args, deadline):
            if args.rate:
                delay = start + sent / args.rate - time.monotonic()
                if delay > 0:
                    time.sleep(min(delay, .025))
                    continue
            offset = sent % len(data)
            size = min(len(data) - offset, 1024 if args.rate else len(data))
            count = link.send(data[offset:offset + size])
            if not count:
                raise ConnectionError("SPP closed during send")
            sent += count
            if time.monotonic() - last >= 1:
                emit("spp_sample", sent=sent)
                last = time.monotonic()
        emit("send_complete", sent=sent)
        if args.release:
            until = time.monotonic() + 18
            while not args.release.exists() and time.monotonic() < until:
                time.sleep(.04)
            if not args.release.exists():
                raise TimeoutError("Board receiver did not finish draining the SPP stream")


async def gatt(args):
    from bleak import BleakClient, BleakScanner

    device = await BleakScanner.find_device_by_filter(
        lambda peer, adv: peer.address.upper() == args.address.upper() and ADV in adv.service_uuids,
        timeout=16,
    )
    if device is None:
        raise TimeoutError("Orion diagnostic advertisement was not found")
    emit("advertisement", address=device.address)
    async with BleakClient(device, timeout=18, winrt={"use_cached_services": False}) as client:
        service = client.services.get_service(SERVICE)
        if not service:
            raise RuntimeError("Diagnostic GATT service is missing")
        control = service.get_characteristic(CONTROL)
        notify = service.get_characteristic(NOTIFY)
        await client.write_gatt_char(control, bytes((4, args.interval, args.phy)), response=True)
        await asyncio.sleep(4)
        if args.idle:
            emit("ready", transport="ble-idle", mtu=client.mtu_size)
            deadline = time.monotonic() + args.seconds
            while not stopped(args, deadline):
                if not client.is_connected:
                    raise ConnectionError("Orion BLE disconnected during the idle control")
                await asyncio.sleep(.1)
            emit("receive_complete", received=0, notifications=0, gaps=0, invalid=0)
            return
        if client.mtu_size < args.payload + 3:
            raise RuntimeError(f"ATT MTU {client.mtu_size} is too small for {args.payload} bytes")
        emit("link", transport="gatt-notify", mtu=client.mtu_size, payload=args.payload,
             requested_phy=args.phy, requested_interval=args.interval)
        prefix = bytes([0xa5]) * (args.payload - 4)
        first_packet = asyncio.Event()
        count = total = next_sequence = gaps = invalid = 0

        def receive(_, data):
            nonlocal count, total, next_sequence, gaps, invalid
            if len(data) != args.payload or data[4:] != prefix:
                invalid += 1
                return
            sequence = int.from_bytes(data[:4], "little")
            if sequence < next_sequence:
                invalid += 1
                return
            gaps += sequence - next_sequence
            next_sequence = sequence + 1
            count += 1
            total += len(data)
            first_packet.set()
            if args.packets:
                emit("notify", sequence=sequence, size=len(data))

        await client.start_notify(notify, receive)
        await client.write_gatt_char(control, b"\x02" + args.payload.to_bytes(2, "little"), response=True)
        await asyncio.wait_for(first_packet.wait(), timeout=10)
        emit("ready", transport="gatt-notify", mtu=client.mtu_size)
        deadline = time.monotonic() + args.seconds
        last = 0
        while not stopped(args, deadline):
            if not client.is_connected:
                raise ConnectionError("Orion BLE disconnected during notifications")
            now = time.monotonic()
            if now - last >= 1:
                emit("gatt_sample", received=total, notifications=count, gaps=gaps, invalid=invalid)
                last = now
            await asyncio.sleep(.05)
        with contextlib.suppress(asyncio.TimeoutError):
            await asyncio.wait_for(client.write_gatt_char(control, b"\x00", response=True), timeout=3)
        emit("receive_complete", received=total, notifications=count, gaps=gaps, invalid=invalid)
        if gaps or invalid:
            raise RuntimeError("GATT notification integrity failed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    subparsers = parser.add_subparsers(dest="mode", required=True)
    classic = subparsers.add_parser("spp")
    classic.add_argument("--channel", type=int, metavar="1..30", default=5)
    classic.add_argument("--rate", type=int, default=0, help="Optional send limit in bytes/sec")
    classic.add_argument("--release", type=Path, help="Keep the connection open until this file exists")
    le = subparsers.add_parser("notify")
    le.add_argument("--phy", type=int, choices=(1, 2), default=1)
    le.add_argument("--interval", type=int, metavar="6..80", default=6, help="Units of 1.25 ms")
    le.add_argument("--payload", type=int, metavar="5..497", default=497)
    le.add_argument("--packets", action="store_true", help="Record each valid notification")
    le.add_argument("--idle", action="store_true", help="Hold the BLE link without subscribing")
    for mode in (classic, le):
        mode.add_argument("address")
        mode.add_argument("--seconds", type=float, default=30)
        mode.add_argument("--stop", type=Path)
    args = parser.parse_args()
    if args.seconds <= 0 or getattr(args, "rate", 0) < 0:
        parser.error("Duration must be positive and rate must be nonnegative")
    if args.mode == "spp" and not 1 <= args.channel <= 30:
        parser.error("RFCOMM channel must be 1–30")
    if args.mode == "notify" and not (6 <= args.interval <= 80 and 5 <= args.payload <= 497):
        parser.error("Connection interval must be 6–80 and payload 5–497 bytes")
    try:
        if args.mode == "spp":
            spp(args)
        else:
            asyncio.run(gatt(args))
    except Exception as error:
        emit("error", type=type(error).__name__, message=str(error))
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
