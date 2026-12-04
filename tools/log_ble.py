#!/usr/bin/env python3
"""Receive SUN DIAG GAUGE telemetry over BLE and append it to CSV."""

import argparse
import asyncio
import csv
import json
import sys
from datetime import datetime
from pathlib import Path

from bleak import BleakClient, BleakScanner


DEVICE_NAME = "SUN-DIAG-C2-BLE"
SERVICE_UUID = "0000fff0-0000-1000-8000-00805f9b34fb"
NOTIFY_UUID = "0000fff1-0000-1000-8000-00805f9b34fb"
COLUMNS = [
    "timestamp",
    "seq",
    "ecu",
    "model",
    "rpm",
    "afr",
    "ect",
    "tps",
    "bat",
    "ign",
    "inj",
    "stft",
    "ltft",
    "gps",
    "sats",
]


def make_log_path(log_dir: Path) -> Path:
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    return log_dir / f"sdg_ble_{stamp}.csv"


class JsonStream:
    """Reassemble JSON objects split across BLE notifications."""

    def __init__(self) -> None:
        self._buffer = bytearray()

    def feed(self, data: bytes) -> list[dict]:
        self._buffer.extend(data)
        objects = []
        while True:
            start = self._find_start()
            if start is None:
                return objects
            del self._buffer[:start]
            end = self._find_end()
            if end is None:
                return objects
            raw = bytes(self._buffer[:end])
            del self._buffer[:end]
            try:
                value = json.loads(raw.decode("utf-8"))
            except (UnicodeDecodeError, json.JSONDecodeError):
                continue
            if isinstance(value, dict):
                objects.append(value)

    def _find_start(self) -> int | None:
        index = self._buffer.find(b"{")
        if index >= 0:
            return index
        if len(self._buffer) > 1024:
            self._buffer.clear()
        return None

    def _find_end(self) -> int | None:
        depth = 0
        in_string = False
        escaped = False
        for index, byte in enumerate(self._buffer):
            if in_string:
                if escaped:
                    escaped = False
                elif byte == 0x5C:  # backslash
                    escaped = True
                elif byte == 0x22:  # double quote
                    in_string = False
                continue
            if byte == 0x22:
                in_string = True
            elif byte == 0x7B:  # {
                depth += 1
            elif byte == 0x7D:  # }
                depth -= 1
                if depth == 0:
                    return index + 1
        return None


def row_from_payload(payload: dict) -> dict:
    row = {column: payload.get(column, "") for column in COLUMNS}
    row["timestamp"] = datetime.now().astimezone().isoformat(timespec="milliseconds")
    return row


def print_row(row: dict) -> None:
    print(
        f"{row['timestamp']} seq={row['seq']} ecu={row['ecu']} "
        f"model={row['model']} rpm={row['rpm']} afr={row['afr']} "
        f"ect={row['ect']} tps={row['tps']} bat={row['bat']} "
        f"ign={row['ign']} inj={row['inj']} stft={row['stft']} "
        f"ltft={row['ltft']} gps={row['gps']} sats={row['sats']}",
        flush=True,
    )


async def find_device(timeout: float):
    print(f"Scanning for BLE device: {DEVICE_NAME}", flush=True)
    device = await BleakScanner.find_device_by_filter(
        lambda discovered, advertisement: (
            discovered.name == DEVICE_NAME
            or advertisement.local_name == DEVICE_NAME
        ),
        timeout=timeout,
        service_uuids=[SERVICE_UUID],
    )
    if device is None:
        raise RuntimeError(f"BLE device not found: {DEVICE_NAME}")
    return device


async def run(args: argparse.Namespace) -> int:
    args.log_dir.mkdir(parents=True, exist_ok=True)
    log_path = make_log_path(args.log_dir)
    print(f"CSV log: {log_path}", flush=True)

    with log_path.open("w", newline="", encoding="utf-8") as logfile:
        writer = csv.DictWriter(logfile, fieldnames=COLUMNS)
        writer.writeheader()
        logfile.flush()

        device = await find_device(args.scan_timeout)
        print(f"Connecting to {device.name or DEVICE_NAME} ({device.address})", flush=True)

        stream = JsonStream()
        loop = asyncio.get_running_loop()
        rows = asyncio.Queue()

        def notification_handler(_characteristic, data: bytearray) -> None:
            for payload in stream.feed(bytes(data)):
                loop.call_soon_threadsafe(rows.put_nowait, payload)

        async with BleakClient(device) as client:
            if not client.is_connected:
                raise RuntimeError("BLE connection failed")
            service = client.services.get_service(SERVICE_UUID)
            if service is None:
                raise RuntimeError(f"GATT service not found: {SERVICE_UUID}")
            characteristic = service.get_characteristic(NOTIFY_UUID)
            if characteristic is None:
                raise RuntimeError(f"Notify characteristic not found: {NOTIFY_UUID}")
            await client.start_notify(characteristic, notification_handler)
            print("Connected; notifications enabled. Press Ctrl+C to stop.", flush=True)
            try:
                while True:
                    payload = await rows.get()
                    row = row_from_payload(payload)
                    writer.writerow(row)
                    logfile.flush()
                    print_row(row)
            finally:
                await client.stop_notify(characteristic)

    return 0


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Log SUN DIAG GAUGE JSON telemetry from BLE notifications."
    )
    parser.add_argument("--scan-timeout", type=float, default=15.0)
    parser.add_argument(
        "--log-dir",
        type=Path,
        default=Path(__file__).resolve().parents[1] / "logs",
    )
    args = parser.parse_args()
    if args.scan_timeout <= 0:
        parser.error("--scan-timeout must be greater than zero")
    try:
        return asyncio.run(run(args))
    except KeyboardInterrupt:
        print("\nStopped.", flush=True)
        return 0
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr, flush=True)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
