#!/usr/bin/env python3
"""Serve the S-GAUGE UI and bridge SUN-DIAG-C2-BLE telemetry to it."""

import argparse
import asyncio
import csv
import json
import queue
import sys
import threading
import time
from datetime import datetime
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import unquote, urlsplit

from bleak import BleakClient, BleakScanner

DEVICE_NAME = "SUN-DIAG-C2-BLE"
SERVICE_UUID = "0000fff0-0000-1000-8000-00805f9b34fb"
NOTIFY_UUID = "0000fff1-0000-1000-8000-00805f9b34fb"
COLUMNS = ["timestamp", "seq", "ecu", "model", "rpm", "afr", "ect", "tps", "bat", "ign", "inj", "stft", "ltft"]


class JsonStream:
    """Reassemble complete JSON objects across notification boundaries."""

    def __init__(self):
        self.buffer = bytearray()

    def feed(self, data):
        self.buffer.extend(data)
        result = []
        while True:
            start = self.buffer.find(b"{")
            if start < 0:
                if len(self.buffer) > 4096:
                    self.buffer.clear()
                return result
            del self.buffer[:start]
            depth = 0
            quoted = escaped = False
            end = None
            for index, byte in enumerate(self.buffer):
                if quoted:
                    if escaped:
                        escaped = False
                    elif byte == 0x5C:
                        escaped = True
                    elif byte == 0x22:
                        quoted = False
                elif byte == 0x22:
                    quoted = True
                elif byte == 0x7B:
                    depth += 1
                elif byte == 0x7D:
                    depth -= 1
                    if depth == 0:
                        end = index + 1
                        break
            if end is None:
                return result
            raw = bytes(self.buffer[:end])
            del self.buffer[:end]
            try:
                item = json.loads(raw.decode("utf-8"))
            except (UnicodeDecodeError, json.JSONDecodeError):
                continue
            if isinstance(item, dict):
                result.append(item)


class Shared:
    def __init__(self):
        self.lock = threading.Lock()
        self.latest = None
        self.changed = False


def make_handler(root: Path, shared: Shared):
    class Handler(SimpleHTTPRequestHandler):
        def __init__(self, *args, **kwargs):
            super().__init__(*args, directory=str(root), **kwargs)

        def do_GET(self):
            route = urlsplit(self.path).path
            if route == "/data":
                with shared.lock:
                    payload = shared.latest or {}
                body = json.dumps(payload).encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "application/json; charset=utf-8")
                self.send_header("Cache-Control", "no-store")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            elif route == "/stream":
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream; charset=utf-8")
                self.send_header("Cache-Control", "no-cache")
                self.send_header("Connection", "keep-alive")
                self.send_header("X-Accel-Buffering", "no")
                self.end_headers()
                try:
                    while True:
                        with shared.lock:
                            changed, payload = shared.changed, shared.latest
                            shared.changed = False
                        if changed and payload is not None:
                            msg = "data: " + json.dumps(payload, ensure_ascii=False) + "\n\n"
                        else:
                            msg = ": keepalive\n\n"
                        self.wfile.write(msg.encode("utf-8"))
                        self.wfile.flush()
                        time.sleep(0.1)
                except (BrokenPipeError, ConnectionResetError, OSError):
                    pass
            else:
                # Serve the app root for / and static assets below web_full_ui/.
                self.path = unquote(self.path)
                if route == "/":
                    self.path = "/index.html"
                super().do_GET()

        def log_message(self, _format, *args):
            return

    return Handler


async def ble_worker(shared: Shared, log_dir: Path, scan_timeout: float):
    log_dir.mkdir(parents=True, exist_ok=True)
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    log_path = log_dir / f"sgauge_full_{stamp}.csv"
    print(f"[run_full_web] CSV: {log_path}", flush=True)
    device = await BleakScanner.find_device_by_filter(
        lambda d, adv: d.name == DEVICE_NAME or adv.local_name == DEVICE_NAME,
        timeout=scan_timeout,
        service_uuids=[SERVICE_UUID],
    )
    if device is None:
        raise RuntimeError(f"BLE device not found: {DEVICE_NAME}")
    print(f"[run_full_web] Found {device.name or DEVICE_NAME} ({device.address})", flush=True)
    stream = JsonStream()
    rows = asyncio.Queue()
    loop = asyncio.get_running_loop()

    def notification_handler(_sender, data):
        for payload in stream.feed(bytes(data)):
            loop.call_soon_threadsafe(rows.put_nowait, payload)

    with log_path.open("w", newline="", encoding="utf-8") as logfile:
        writer = csv.DictWriter(logfile, fieldnames=COLUMNS, extrasaction="ignore")
        writer.writeheader()
        logfile.flush()
        async with BleakClient(device) as client:
            service = client.services.get_service(SERVICE_UUID)
            if service is None:
                raise RuntimeError(f"GATT service not found: {SERVICE_UUID}")
            characteristic = service.get_characteristic(NOTIFY_UUID)
            if characteristic is None:
                raise RuntimeError(f"Notify characteristic not found: {NOTIFY_UUID}")
            await client.start_notify(characteristic, notification_handler)
            print("[run_full_web] BLE connected; streaming live data", flush=True)
            try:
                while True:
                    payload = await rows.get()
                    record = {key: payload.get(key, "") for key in COLUMNS}
                    record["timestamp"] = datetime.now().astimezone().isoformat(timespec="milliseconds")
                    writer.writerow(record)
                    logfile.flush()
                    with shared.lock:
                        shared.latest = payload
                        shared.changed = True
            finally:
                await client.stop_notify(characteristic)


def main():
    parser = argparse.ArgumentParser(description="S-GAUGE full UI BLE web server")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8090)
    parser.add_argument("--scan-timeout", type=float, default=15.0)
    parser.add_argument("--web-dir", type=Path, default=Path(__file__).resolve().parents[1] / "web_full_ui")
    parser.add_argument("--log-dir", type=Path, default=Path(__file__).resolve().parents[1] / "logs")
    args = parser.parse_args()
    if args.scan_timeout <= 0:
        parser.error("--scan-timeout must be greater than zero")
    if not args.web_dir.is_dir():
        parser.error(f"Web UI directory does not exist: {args.web_dir}")

    shared = Shared()
    server = ThreadingHTTPServer((args.host, args.port), make_handler(args.web_dir.resolve(), shared))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    print(f"[run_full_web] Web UI: http://{args.host}:{args.port}/", flush=True)
    try:
        asyncio.run(ble_worker(shared, args.log_dir, args.scan_timeout))
    except KeyboardInterrupt:
        print("\n[run_full_web] Stopped", flush=True)
        return 0
    except Exception as exc:
        print(f"[run_full_web] ERROR: {exc}", file=sys.stderr, flush=True)
        return 1
    finally:
        server.shutdown()
        server.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
