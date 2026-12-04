#!/usr/bin/env python3
"""tools/web_gauge.py -- SUN DIAG GAUGE C2 over BLE + Web Dashboard.

Connects to the SUN-DIAG-C2-BLE device over BLE (GATT 0xFFF0 / 0xFFF1),
reconstructs the JSON telemetry stream, appends per-second CSV logs under
logs/ and serves a live racing-gauge dashboard on http://127.0.0.1:8080
with a latency-agnostic SSE feed at /stream.
"""

import argparse
import asyncio
import collections
import csv
import json
import queue
import sys
import threading
import time
from datetime import datetime
from pathlib import Path
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from bleak import BleakClient, BleakScanner

DEVICE_NAME = "SUN-DIAG-C2-BLE"
SERVICE_UUID = "0000fff0-0000-1000-8000-00805f9b34fb"
NOTIFY_UUID = "0000fff1-0000-1000-8000-00805f9b34fb"

CSV_COLUMNS = [
    "timestamp", "seq", "ecu", "model", "rpm", "afr", "ect",
    "tps", "bat", "ign", "inj", "stft", "ltft",
    "gps", "sats",
]

DEFAULT_HOST = "127.0.0.1"
DEFAULT_PORT = 8080


# --------------------------------------------------------------------------
# JSON reassembly (same approach as tools/log_ble.py)
# --------------------------------------------------------------------------
class JsonStream:
    """Reassemble JSON objects that arrive split across BLE notifications."""

    def __init__(self):
        self._buffer = bytearray()

    def feed(self, data: bytes) -> list:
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

    def _find_start(self) -> int:
        index = self._buffer.find(b"{")
        if index >= 0:
            return index
        if len(self._buffer) > 4096:
            self._buffer.clear()
        return None

    def _find_end(self) -> int:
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
    row = {column: payload.get(column, "") for column in CSV_COLUMNS}
    row["timestamp"] = datetime.now().astimezone().isoformat(timespec="milliseconds")
    return row


def print_row(row: dict) -> None:  # noqa: D103
    print(
        f"{row['timestamp']} seq={row['seq']} ecu={row['ecu']} "
        f"model={row['model']} rpm={row['rpm']} afr={row['afr']} "
        f"ect={row['ect']} tps={row['tps']} bat={row['bat']} "
        f"ign={row['ign']} inj={row['inj']} stft={row['stft']} "
        f"ltft={row['ltft']} gps={row['gps']} sats={row['sats']}",
        flush=True,
    )


# --------------------------------------------------------------------------
# BLE discovery + connection
# --------------------------------------------------------------------------
async def find_device(timeout: float):
    """Return a BLE device matching SUN-DIAG-C2-BLE (service 0xFFF0)."""
    device = await BleakScanner.find_device_by_filter(
        lambda discovered, advertisement: (
            discovered.name == DEVICE_NAME or advertisement.local_name == DEVICE_NAME
        ),
        timeout=timeout,
        service_uuids=[SERVICE_UUID],
    )
    if device is None:
        raise RuntimeError(f"BLE device not found: {DEVICE_NAME}")
    return device


def make_log_path(log_dir: Path) -> Path:
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    return log_dir / f"sdg_web_{stamp}.csv"


# --------------------------------------------------------------------------
# Data sharing
# --------------------------------------------------------------------------
class Shared:
    """Cross-thread state: latest payload + change flag."""

    def __init__(self):
        self.lock = threading.Lock()
        self.latest = None
        self.changed = False


class CSVController:
    """Controls the background CSV writer: pause/resume, log rotation, frame rate."""

    def __init__(self, log_dir: Path, payload_q: queue.Queue):
        self.log_dir = Path(log_dir)
        self.log_dir.mkdir(parents=True, exist_ok=True)
        self.payload_q = payload_q
        self._lock = threading.RLock()
        self._paused = False
        self.rows_written = 0
        self.hz = 0.0
        self.log_path = self._next_path()
        self._pending_path = None
        self._hz_window = collections.deque(maxlen=60)

    def _next_path(self) -> Path:
        with self._lock:
            self._pending_path = None
            return make_log_path(self.log_dir)

    def begin_new_log(self) -> None:
        with self._lock:
            if self._pending_path is not None:
                return
            self._pending_path = make_log_path(self.log_dir)

    def pause(self) -> None:
        with self._lock:
            self._paused = True

    def resume(self) -> None:
        with self._lock:
            self._paused = False

    def tick(self) -> None:
        """Call once per row written (background thread)."""
        with self._lock:
            self.rows_written += 1
            now = time.monotonic()
            self._hz_window.append(now)
            cutoff = now - 1.0
            while self._hz_window and self._hz_window[0] < cutoff:
                self._hz_window.popleft()
            self.hz = len(self._hz_window)

    @property
    def paused(self) -> bool:
        with self._lock:
            return self._paused


def _close_csv(logfile, writer):
    """Close a CSV file handle cleanly (no-op if already closed)."""
    if logfile is not None:
        try:
            logfile.close()
        except ValueError:
            pass


def write_csv_loop(controller: CSVController) -> None:
    """Background thread that writes incoming payloads to CSV.

    Honors pause/resume and log rotation requested from the web UI.
    """
    writer = None
    logfile = None
    while True:
        # Rotate to a fresh file as soon as a new log is requested.
        if controller._pending_path is not None:
            with controller._lock:
                if controller._pending_path is not None:
                    _close_csv(logfile, writer)
                    logfile = open(controller._pending_path, "w", newline="", encoding="utf-8")
                    writer = csv.DictWriter(logfile, fieldnames=CSV_COLUMNS, extrasaction="ignore")
                    writer.writeheader()
                    logfile.flush()
                    controller.rows_written = 0
                    controller.log_path = controller._pending_path
                    controller._pending_path = None
                    print(f"[web_gauge] CSV new log: {controller.log_path}", flush=True)
            continue

        if controller.paused:
            time.sleep(0.05)
            continue

        if writer is None:
            with controller._lock:
                path = controller.log_path
            logfile = open(path, "a", newline="", encoding="utf-8")
            writer = csv.DictWriter(logfile, fieldnames=CSV_COLUMNS, extrasaction="ignore")
            writer.writeheader()
            controller.rows_written = 0
            logfile.flush()

        q = controller.payload_q
        try:
            payload = q.get(timeout=0.1)
        except queue.Empty:
            continue
        row = row_from_payload(payload)
        writer.writerow(row)
        logfile.flush()
        controller.tick()
        print_row(row)


def notification_handler(payload_q: queue.Queue, shared: Shared):
    """Build once; bleak calls it on every incoming notification chunk."""
    stream = JsonStream()  # single reassembly state shared across all chunks

    def handler(_sender, data: bytearray) -> None:
        for payload in stream.feed(bytes(data)):
            payload_q.put(payload)
            with shared.lock:
                shared.latest = payload
                shared.changed = True

    return handler


# --------------------------------------------------------------------------
# HTTP server (WebSocket-free, stdlib only)
# --------------------------------------------------------------------------
class Handler(BaseHTTPRequestHandler):
    server_version = "SDGWebGauge/1.0"

    # ------------------------------------------------------------------------
    def do_GET(self):  # noqa: D102
        if self.path == "/stream":
            self._stream()
        elif self.path == "/data":
            self._data()
        elif self.path == "/download_csv":
            self._download_csv()
        elif self.path == "/control":
            self._control()
        else:
            self._send_html()

    def do_POST(self):  # noqa: D102
        if self.path in ("/new_log", "/pause_csv", "/resume_csv"):
            self._handle_control()
        else:
            self.send_error(404)

    def _handle_control(self):  # noqa: D102
        action = self.path.rstrip("/")
        with self.server.csv._lock:
            if action == "/new_log":
                self.server.csv.begin_new_log()
            elif action == "/pause_csv":
                self.server.csv.pause()
            elif action == "/resume_csv":
                self.server.csv.resume()
        self.send_response(200)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", "2")
        self.end_headers()
        self.wfile.write(b"{}")

    def _control(self):
        c = self.server.csv
        with c._lock:
            paused = c._paused
            rows_written = c.rows_written
            hz = c.hz
            log_path = c.log_path
        payload = {
            "paused": paused,
            "rows_written": rows_written,
            "hz": round(hz, 1),
            "log_path": str(log_path),
        }
        self._send_json(payload)

    def _download_csv(self):
        c = self.server.csv
        path = c.log_path
        try:
            data = path.read_bytes()
        except OSError:
            self.send_error(404, "CSV not found")
            return
        self.send_response(200)
        self.send_header("Content-Type", "text/csv; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Content-Disposition", 'attachment; filename="' + path.name + '"')
        self.end_headers()
        self.wfile.write(data)

    # ------------------------------------------------------------------------
    def _send_json(self, obj: dict) -> None:
        data = json.dumps(obj).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def _send_html(self) -> None:
        body = DASHBOARD_HTML.encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _stream(self) -> None:
        """SSE endpoint: hold the connection and push the latest payload."""
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Connection", "keep-alive")
        self.end_headers()
        last_sent = None
        try:
            while True:
                with self.server.shared.lock:
                    if self.server.shared.changed:
                        last_sent = self.server.shared.latest
                        self.server.shared.changed = False
                if last_sent is not None:
                    self.wfile.write(
                        ("data: " + json.dumps(last_sent) + "\n\n").encode("utf-8")
                    )
                    last_sent = None
                else:
                    self.wfile.write(b": keepalive\n\n")
                time.sleep(0.1)
        except OSError:
            pass  # client went away
        except Exception:
            pass

    def _data(self) -> None:
        with self.server.shared.lock:
            latest = self.server.shared.latest
        self._send_json(latest if latest is not None else {})

    def log_message(self, _fmt, *_args):  # silence per-request logs
        return


# --------------------------------------------------------------------------
# Dashboard (racing dark theme)
# --------------------------------------------------------------------------
DASHBOARD_HTML = """
<!doctype html>
<html lang="th">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>SUN-DIAG-C2-BLE Gauge Dashboard</title>
<style>
:root{--bg:#090B10;--bg2:#0d101a;--panel:#121620;--line:#1F2937;--txt:#e8eef5;--muted:#8593a3;--green:#00E676;--cyan:#00E5FF;--red:#FF1744;--amber:#FFAB00}
*{margin:0;padding:0;box-sizing:border-box}
body{
  background:var(--bg); color:var(--txt);
  font-family:Inter,ui-sans-serif,system-ui,-apple-system,"Segoe UI",sans-serif;
  font-variant-numeric:tabular-nums;
  min-height:100vh; overflow-x:hidden;
  background-image:
    radial-gradient(circle at 10% 20%, rgba(52,211,166,.06), transparent 42%),
    radial-gradient(circle at 90% 80%, rgba(96,165,250,.06), transparent 46%);
}
.topbar{
  position:sticky; top:0; z-index:10;
  display:flex; align-items:center; justify-content:space-between;
  padding:14px 22px;
  background:rgba(10,12,16,.85); border-bottom:1px solid var(--line);
}
.brand{font-weight:700;font-size:16px;letter-spacing:.14em;color:var(--green)}
.topstats{display:flex;gap:22px;font-size:12px;color:var(--muted)}
.topstats .stat{display:flex;flex-direction:column;min-width:74px}
.topstats .stat b{display:block;font-size:15px;color:var(--txt)}
.ucd.on{color:var(--green)} .ucd.off{color:var(--red)}
.main{
  display:grid; grid-template-columns:45% 55%; gap:18px;
  padding:22px; max-width:1440px; margin:0 auto;
}
.center{display:flex;flex-direction:column;align-items:center;justify-content:center;gap:10px;background:var(--panel);border:1px solid var(--line);border-radius:12px;box-shadow:0 16px 40px #0005;padding:18px}
.rpm-display{text-align:center}
.rpm-value{font-size:clamp(58px,8vw,104px);font-weight:800;color:var(--green);line-height:1;text-shadow:0 0 28px #00e67644;font-variant-numeric:tabular-nums}
.rpm-unit{font-size:18px; color:var(--muted); letter-spacing:.12em}
#gauge{width:100%; max-width:420px; height:290px; display:block}
.gauge-stat{font-size:15px; color:var(--muted); letter-spacing:.18em}
.cards{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:14px;padding:0;align-content:stretch}
.card{
  background:var(--panel); border:1px solid var(--line); border-radius:12px;
  padding:18px;position:relative;overflow:hidden;box-shadow:0 12px 28px #0004;min-height:112px;
}
.card-label{font-size:11px; text-transform:uppercase; letter-spacing:.14em; color:var(--muted)}
.card-value{font-size:25px; font-weight:700; color:var(--txt); margin-top:5px}
.card .unit{font-size:12px; color:var(--muted); font-weight:400; margin-left:3px}
.peak-row{position:absolute;top:12px;right:12px;display:flex;justify-content:flex-end;font-size:11px}
.peak{color:var(--amber); font-weight:700; letter-spacing:.05em}
.peak-on{color:var(--red); font-weight:700}
.peak-row button{
  background:rgba(245,158,11,.22); border:1px solid var(--amber); color:var(--amber);
  border-radius:6px; padding:3px 8px; font-family:inherit; font-size:10px; cursor:pointer;
}
.peak-row button:hover{background:rgba(245,158,11,.4)}
.peak-bar{
  position:fixed; bottom:24px; left:50%; transform:translateX(-50%);
  display:flex; align-items:center; gap:16px; z-index:10;
  background:var(--panel); border:1px solid var(--line); border-radius:999px; padding:10px 22px;
}
.peak-flags{display:flex; align-items:center; gap:10px; color:var(--amber)}
.peak-flags .dot{width:8px; height:8px; border-radius:50%; background:var(--amber)}
.peak-flags b{font-weight:700}
.peak-bar button{
  background:var(--bg); border:1px solid var(--line); color:var(--txt);
  border-radius:8px; padding:8px 14px; font-family:inherit; font-size:13px; cursor:pointer;
}
.peak-bar button:hover{border-color:var(--amber); color:var(--amber)}
.footer{text-align:center; color:var(--muted); font-size:11px; padding:16px}
.footer .spacer{display:block;margin-bottom:6px}
.sse-err{color:var(--red); font-size:12px; text-align:center}
.warning-bar{height:0;font-size:12px;color:var(--red);background:rgba(255,23,68,.12);border-bottom:2px solid var(--red);display:none;overflow:hidden;transition:height .2s ease;box-shadow:0 0 25px #ff174455}
.warning-bar.active{height:42px;display:flex;align-items:center;gap:14px;padding:0 22px}
.warning-bar .warn-item{display:flex;flex-direction:column;gap:2px}
.warning-bar .warn-item b{display:block;font-size:13px}
.warning-bar .warn-item .val{color:var(--red);font-weight:700}
.card.flash{border-color:var(--red);box-shadow:0 0 0 3px rgba(239,68,68,.35)}
.card.flash .card-value{color:var(--red)}
.ctrl-bar{display:flex;align-items:center;gap:12px;padding:12px 18px;background:var(--panel);border:1px solid var(--line);border-radius:10px;margin:10px 22px 0;flex-wrap:wrap}
.ctrl-bar .ctrl-group{display:flex;align-items:center;gap:8px;font-size:12px;color:var(--muted)}
.ctrl-bar .ctrl-group b{color:var(--txt);font-weight:700}
.ctrl-bar a,.ctrl-bar button{background:var(--bg);border:1px solid var(--line);color:var(--txt);border-radius:8px;padding:8px 14px;font-family:inherit;font-size:13px;cursor:pointer;text-decoration:none}
.ctrl-bar a:hover,.ctrl-bar button:hover{border-color:var(--amber);color:var(--amber)}
.ctrl-bar .muted{color:var(--muted);font-size:11px}
.chart-wrap{display:block;background:var(--panel);border:1px solid var(--line);border-radius:10px;padding:12px 14px;margin:10px 22px 0}
.chart-title{font-size:11px;text-transform:uppercase;letter-spacing:.14em;color:var(--muted);margin-bottom:8px}
.chart-toolbar{display:flex;gap:14px;margin-bottom:8px;flex-wrap:wrap}
.chart-toolbar .chk{display:flex;align-items:center;gap:6px;font-size:12px;color:var(--txt);cursor:pointer}
.chart-toolbar .chk input{width:14px;height:14px;accent-color:var(--green)}
.live-chart{width:100%;height:140px;display:block}
@media (max-width:840px){.chart-wrap{height:110px}.chart-toolbar{gap:8px}}
@media (max-width:840px){.cards{grid-template-columns:repeat(2,1fr)}.main{grid-template-columns:1fr}.center{min-height:360px}#gauge{max-width:380px;height:250px}.topbar{padding:12px;gap:12px;flex-wrap:wrap}.topstats{gap:12px}.chart-wrap,.ctrl-bar{margin-left:12px;margin-right:12px}}
.shift-leds{display:flex;gap:7px;margin:4px 0}.shift-led{width:20px;height:9px;border-radius:3px;background:#26303c;transition:.12s}.shift-led.on{background:var(--green);box-shadow:0 0 12px currentColor}.shift-led:nth-child(n+6).on{background:var(--amber);color:var(--amber)}.shift-led:nth-child(n+9).on{background:var(--red);color:var(--red)}
.progress{height:5px;background:#252d39;border-radius:9px;margin-top:13px;overflow:hidden}.progress i{display:block;height:100%;width:0;background:var(--cyan);box-shadow:0 0 12px var(--cyan);transition:width .18s}
</style>
</head>
<body>

<div class="topbar">
  <div class="brand">SUN DIAG GAUGE</div>
  <label class="chk">🔊<input type="checkbox" id="chk-audio" checked> Sound</label>
  <div class="topstats">
    <div class="stat"><b id="lbl-model">—</b><span class="stat">model</span></div>
    <div class="stat"><b><span id="lbl-ecu" class="ucd">—</span></b>ECU</div>
    <div class="stat"><b id="lbl-seq">seq 0</b>seq</div>
    <div class="stat"><b id="lbl-ttl">0.0s</b>uptime</div>
  </div>
<div id="footer-note" style="margin: 10px 22px 0; color: var(--muted); font-size: 12px; min-height: 18px;">Connecting…</div>

<div class="warning-bar" id="warning-bar"></div>

<div class="main">
  <div class="center">
    <div class="rpm-display">
      <div class="rpm-value" id="rpm-value">0</div>
      <div class="rpm-unit">RPM</div>
    </div>
    <div class="shift-leds" id="shift-leds" aria-label="Shift lights"></div>
    <svg id="gauge" viewBox="0 0 220 240">
      <g>
        <path class="track" d="M 30 160 A 80 80 0 0 1 190 160" fill="none" stroke="#24303c" stroke-width="14"/>
        <path class="fill" d="M 30 160 A 80 80 0 0 1 190 160" fill="none" stroke="#00E676" stroke-width="12" stroke-linecap="round"/>
        <line class="needle" x1="110" y1="160" x2="110" y2="80" stroke="#00E5FF" stroke-width="2.5" stroke-linecap="round"/>
      </g>
    </svg>
    <div class="gauge-stat"><span id="rpm-label">0</span> rev/min</div>
  </div>

  <div class="cards" id="cards"></div>
</div>

<div class="peak-bar">
  <div class="peak-flags"><span class="dot"></span>Peak Hold <b id="peak-state">OFF</b></div>
  <button id="btn-reset">Reset Peak</button>
</div>

<div class="ctrl-bar">
  <div class="ctrl-group"><b id="lbl-hz">0</b><span class="muted">Hz</span></div>
  <div class="ctrl-group"><b id="lbl-rows">0</b><span class="muted">rows</span></div>
  <div class="ctrl-group">
    <button id="btn-newlog">New Log</button>
    <button id="btn-pause" style="display:none">Pause</button>
    <button id="btn-resume" style="display:none">Resume</button>
  </div>
  <div class="ctrl-group"><button id="btn-dl">Download CSV</button><a id="dl-link" href="/download_csv" style="display:none">CSV</a></div>
</div>

<div class="chart-wrap" id="chart-wrap">
  <div class="chart-title">Live Chart · 30s / 300 pts</div>
  <div class="chart-toolbar">
    <label class="chk"><input type="checkbox" id="ch-rpm" checked> RPM</label>
    <label class="chk"><input type="checkbox" id="ch-tps" checked> TPS</label>
    <label class="chk"><input type="checkbox" id="ch-afr" checked> AFR</label>
  </div>
  <canvas class="live-chart" id="chart" width="1000" height="140"></canvas>
</div>

<div class="footer">
  <span class="spacer"></span>
  Live via <b>/stream</b> &nbsp;·&nbsp; CSV logged to <b>logs/sdg_web_*.csv</b> &nbsp;·&nbsp; JSON endpoint <b>/data</b>
</div>
<div class="sse-err" id="sse-err"></div>

<script>
(function () {
  "use strict";

  var MAX_RPM = 15000;
  var CHART_MAX = 300;
  var METRICS = [
    { key: "afr",   label: "AFR", unit: "λ", primary: true },
    { key: "ect",   label: "ECT", unit: "°C", primary: true },
    { key: "tps",   label: "TPS", unit: "%", primary: true },
    { key: "bat",   label: "BAT", unit: "V" },
    { key: "ign",   label: "IGN", unit: "°" },
    { key: "inj",   label: "INJ", unit: "ms" },
    { key: "stft",  label: "STFT/LTFT", combined: true }
  ];
  var UNITS = { rpm: "RPM", afr: "λ", ect: "°C", tps: "%", bat: "V", ign: "°", inj: "ms", stft: "%" };

  var state = {};
  METRICS.forEach(function (m) { state[m.key] = 0; });
  var peaks = {};
  var cardMap = {};
  var sse = null;
  var lastSent = null;
  var startTime = Date.now();

  // ---- Live chart --------------------------------------------------------
  var chartData = { rpm: [], tps: [], afr: [] };
  var chartVisible = { rpm: true, tps: true, afr: true };
  var chartCanvas = null;
  var chartCtx = null;
  var chartW = 0;
  var chartH = 0;

  // ---- Warning / audio ---------------------------------------------------
  var audioCtx = null;
  var audioOn = true;
  var warningActive = false;
  var lastBeep = 0;

  function fmt(v, key) {
    if (v === undefined || v === null || !isFinite(v)) return "—";
    if (key === "rpm") return Math.round(v).toLocaleString();
    return Number(v).toFixed(1);
  }

  function buildCards() {
    var wrap = document.getElementById("cards");
    METRICS.forEach(function (m) {
      var card = document.createElement("div");
      card.className = "card";
      card.dataset.key = m.key;
      if (m.primary) card.classList.add("primary-card");
      if (m.combined) {
        card.innerHTML =
          '<div class="card-label">' + m.label + '</div>' +
          '<div class="card-value">' +
            '<span class="num" id="v-stft">—</span><span class="unit">%</span>' +
            '<span class="sep">/</span>' +
            '<span class="num" id="v-ltft">—</span><span class="unit">%</span>' +
          '</div>' +
          '<div class="peak-row">' +
            '<span class="peak" id="p-stft">—</span>' +
            '<span class="peak-on" id="po-stft" style="display:none">▲ Peak</span>' +
          '</div>';
      } else {
        card.innerHTML =
          '<div class="card-label">' + m.label + '</div>' +
          '<div class="card-value">' +
            '<span class="num" id="v-' + m.key + '">0</span><span class="unit">' + UNITS[m.key] + '</span>' +
            (m.primary ? '<div class="progress"><i id="bar-' + m.key + '"></i></div>' : '') +
          '</div>' +
          '<div class="peak-row">' +
            '<span class="peak" id="p-' + m.key + '">—</span>' +
            '<span class="peak-on" id="po-' + m.key + '" style="display:none">▲ Peak</span>' +
          '</div>';
      }
      wrap.appendChild(card);
      cardMap[m.key] = {
        card: card,
        valEl: card.querySelector(".num"),
        peakEl: card.querySelector(".peak"),
        peakOnEl: card.querySelector(".peak-on")
      };
    });
  }

  function updatePeaks(payload) {
    METRICS.forEach(function (m) {
      var v = payload[m.key];
      if (v === undefined || v === null || !isFinite(v)) return;
      if (!(m.key in peaks) || v > peaks[m.key]) peaks[m.key] = v;
    });
    if (peaks.stft !== undefined) {
      var s = payload.stft, l = payload.ltft;
      [s, l].forEach(function (x) {
        if (x !== undefined && isFinite(x) && x > peaks.stft) peaks.stft = x;
      });
      if (l !== undefined && isFinite(l) && l > peaks.stft) peaks.stft = l;
    }
  }

  function updateCards(payload) {
    METRICS.forEach(function (m) {
      var el = cardMap[m.key];
      if (!el) return;
      if (m.combined) {
        var s = payload.stft, l = payload.ltft;
        el.valEl.textContent = fmt(s, "stft");
        var ltftEl = el.card.querySelector("#v-ltft");
        if (ltftEl) {
          ltftEl.textContent = fmt(l, "ltft");
        }
        [s, l].forEach(function (x) {
          if (x !== undefined && isFinite(x)) {
            if (peaks.stft === undefined || x > peaks.stft) peaks.stft = x;
          }
        });
        var pk = peaks.stft;
        el.peakEl.textContent = pk === undefined ? "—" : "P " + fmt(pk, "stft");
        el.peakOnEl.style.display =
          (s !== undefined && isFinite(s) && s >= pk) &&
          (l !== undefined && isFinite(l) && l >= pk) ? "inline-block" : "none";
        return;
      }
      var v = payload[m.key];
      el.valEl.textContent = fmt(v, m.key);
      if (m.primary) {
        var max = m.key === "afr" ? 20 : (m.key === "ect" ? 130 : 100);
        var bar = document.getElementById("bar-" + m.key);
        if (bar) bar.style.width = Math.max(0, Math.min(100, Number(v) / max * 100)) + "%";
      }
      var pk = peaks[m.key];
      if (pk === undefined) {
        el.peakEl.textContent = "—";
        el.peakOnEl.style.display = "none";
      } else {
        el.peakEl.textContent = "P " + fmt(pk, m.key);
        el.peakOnEl.style.display = (v !== undefined && isFinite(v) && v >= pk) ? "inline-block" : "none";
      }
    });
  }

  function updateGauge(payload) {
    var v = payload.rpm;
    var t = (v === undefined || !isFinite(v)) ? 0 : Math.min(1, v / MAX_RPM);
    var arc = Math.PI * 80;
    var dash = t * arc;
    var fill = document.querySelector(".fill");
    fill.setAttribute("stroke-dasharray", Math.round(dash) + " " + Math.round(arc - dash));
    var rot = (270 + t * 180) % 360;
    var needle = document.querySelector(".needle");
    needle.setAttribute("transform", "rotate(" + rot + " 110 160)");
    var rpmEl = document.getElementById("rpm-value");
    var lbl = document.getElementById("rpm-label");
    var txt = Math.round(v).toLocaleString();
    rpmEl.textContent = txt;
    lbl.textContent = txt;
    document.querySelectorAll(".shift-led").forEach(function (led, i) {
      led.classList.toggle("on", t >= (i + 1) / 10);
    });
  }

  function updateMeta(payload) {
    document.getElementById("lbl-model").textContent = payload.model || "—";
    var ecu = (payload.ecu || "").trim().toUpperCase();
    var el = document.getElementById("lbl-ecu");
    el.textContent = ecu || "—";
    el.className = "ucd " + (ecu === "ON" ? "on" : "off");
    document.getElementById("lbl-seq").textContent = "seq " + (payload.seq || "—");
  }

  // ---- Warning + audio alert ----------------------------------------------
  function checkWarnings(payload) {
    var bar = document.getElementById("warning-bar");
    if (!bar) return;
    var list = [];
    if (payload.ect !== undefined && isFinite(payload.ect) && payload.ect > 105) {
      list.push({ key: "ect", val: fmt(payload.ect, "ect"), txt: payload.ect + " °C" });
    }
    if (payload.bat !== undefined && isFinite(payload.bat) &&
        (payload.bat < 11.8 || payload.bat > 15.0)) {
      list.push({ key: "bat", val: fmt(payload.bat, "bat"), txt: payload.bat + " V" });
    }
    if (payload.rpm !== undefined && isFinite(payload.rpm) && payload.rpm > 1200 &&
        payload.afr !== undefined && isFinite(payload.afr) &&
        (payload.afr > 16.5 || payload.afr < 11.5)) {
      list.push({ key: "rpm", val: Math.round(payload.rpm), txt: "RPM " + Math.round(payload.rpm) + " · AFR " + fmt(payload.afr, "afr") });
    }
    bar.classList.toggle("active", list.length > 0);
    var html = "";
    list.forEach(function (w) {
      html += '<div class="warn-item"><b>' + w.key.toUpperCase() + '</b><span class="val">' + w.txt + "</span></div>";
    });
    bar.innerHTML = html;

    var activeKeys = {};
    list.forEach(function (w) { activeKeys[w.key] = true; });
    METRICS.forEach(function (m) {
      if (m.combined) return;
      var el = cardMap[m.key];
      if (el) el.classList.toggle("flash", !!activeKeys[m.key]);
    });

    if (list.length > 0 && audioOn) {
      if (!warningActive || Date.now() - lastBeep > 1000) {
        beep();
        lastBeep = Date.now();
      }
    } else {
      warningActive = false;
    }
    warningActive = list.length > 0;
  }

  function beep() {
    try {
      if (!audioOn) return;
      if (!audioCtx) {
        var C = window.AudioContext || window.webkitAudioContext;
        if (!C) return;
        audioCtx = new C();
      }
      var osc = audioCtx.createOscillator();
      var gain = audioCtx.createGain();
      osc.connect(gain);
      gain.connect(audioCtx.destination);
      osc.type = "sine";
      osc.frequency.value = 880;
      gain.gain.value = 0.28;
      osc.start();
      gain.gain.exponentialRampToValueAtTime(0.001, audioCtx.currentTime + 0.2);
      osc.stop(audioCtx.currentTime + 0.2);
    } catch (e) {
      /* silent fallback */
    }
  }

  // ---- CSV control buttons ------------------------------------------------
  document.getElementById("btn-reset").addEventListener("click", resetPeaks);
  document.getElementById("btn-newlog").addEventListener("click", function () {
    fetch("/new_log", { method: "POST" }).catch(function () {});
  });
  document.getElementById("btn-pause").addEventListener("click", function () {
    fetch("/pause_csv", { method: "POST" }).catch(function () {});
  });
  document.getElementById("btn-resume").addEventListener("click", function () {
    fetch("/resume_csv", { method: "POST" }).catch(function () {});
  });
  document.getElementById("btn-dl").addEventListener("click", function () {
    window.open("/download_csv", "_blank");
  });
  document.getElementById("chk-audio").addEventListener("change", function (e) {
    audioOn = e.target.checked;
  });
  document.getElementById("ch-rpm").addEventListener("change", function (e) {
    chartVisible.rpm = e.target.checked;
  });
  document.getElementById("ch-tps").addEventListener("change", function (e) {
    chartVisible.tps = e.target.checked;
  });
  document.getElementById("ch-afr").addEventListener("change", function (e) {
    chartVisible.afr = e.target.checked;
  });

  // ---- CSV control poll ---------------------------------------------------
  function refreshCsvCtrl() {
    fetch("/control", { cache: "no-store" })
      .then(function (r) { return r.json(); })
      .then(function (c) {
        document.getElementById("lbl-hz").textContent = Math.round(c.hz) + " Hz";
        document.getElementById("lbl-rows").textContent = c.rows_written;
        var pa = document.getElementById("btn-pause");
        var re = document.getElementById("btn-resume");
        if (c.paused) {
          pa.style.display = "none";
          re.style.display = "inline-block";
        } else {
          pa.style.display = "inline-block";
          re.style.display = "none";
        }
        var link = document.getElementById("dl-link");
        if (c.log_path) {
          link.textContent = "⬇ " + c.log_path.split("/").pop();
          link.title = c.log_path;
        }
      })
      .catch(function () {});
  }

  // ---- Live chart ---------------------------------------------------------
  function resizeChart() {
    if (!chartCanvas) return;
    var wrap = document.getElementById("chart-wrap");
    if (!wrap) return;
    chartW = wrap.clientWidth;
    chartH = wrap.clientHeight || 140;
    chartCanvas.width = chartW;
    chartCanvas.height = chartH;
  }

  function drawChart() {
    if (!chartCtx || chartW === 0) return;
    var ctx = chartCtx;
    ctx.clearRect(0, 0, chartW, chartH);

    var keys = ["rpm", "tps", "afr"];
    var visible = keys.filter(function (k) { return chartVisible[k]; });
    if (visible.length === 0) return;

    var all = [];
    visible.forEach(function (k) { all = all.concat(chartData[k]); });
    var ymin = Infinity, ymax = -Infinity;
    all.forEach(function (v) {
      if (isFinite(v) && v < ymin) ymin = v;
      if (isFinite(v) && v > ymax) ymax = v;
    });
    if (!isFinite(ymin)) { ymin = 0; ymax = 1; }
    var pad = (ymax - ymin) * 0.15 || 1;
    ymin -= pad;
    ymax += pad;

    ctx.strokeStyle = "#24303c";
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(0, ymin);
    ctx.lineTo(chartW, ymin);
    ctx.stroke();
    ctx.beginPath();
    ctx.moveTo(0, ymax);
    ctx.lineTo(chartW, ymax);
    ctx.stroke();

    var colors = { rpm: "#34d3a6", tps: "#f59e0b", afr: "#ef4444" };
    visible.forEach(function (k) {
      ctx.strokeStyle = colors[k];
      ctx.lineWidth = 2;
      ctx.beginPath();
      var step = chartW / (CHART_MAX - 1);
      var arr = chartData[k];
      arr.forEach(function (v, i) {
        if (!isFinite(v)) return;
        var x = i * step;
        var yy = chartH - (v - ymin) / (ymax - ymin) * chartH;
        if (i === 0) ctx.moveTo(x, yy); else ctx.lineTo(x, yy);
      });
      ctx.stroke();
    });
  }

  function pushChart(key, value) {
    var arr = chartData[key];
    if (!arr) return;
    arr.push(value);
    if (arr.length > CHART_MAX) arr.shift();
  }

  // ---- Init ---------------------------------------------------------------
  buildCards();
  for (var ledIndex = 0; ledIndex < 10; ledIndex++) {
    var led = document.createElement("span");
    led.className = "shift-led";
    document.getElementById("shift-leds").appendChild(led);
  }
  connect();

  // Safety net: if SSE is blocked/dropped, pull the latest JSON from /data every 150 ms.
  var dataTicker = setInterval(function () {
    fetch("/data", { cache: "no-store" })
      .then(function (r) { return r.json(); })
      .then(function (payload) {
        if (payload && typeof payload === "object" && Object.keys(payload).length) {
          Object.assign(state, payload);
          updatePeaks(payload);
          updateCards(payload);
          updateGauge(payload);
          updateMeta(payload);
          pushChart("rpm", payload.rpm);
          pushChart("tps", payload.tps);
          pushChart("afr", payload.afr);
          checkWarnings(payload);
          var note = document.getElementById("footer-note");
          if (note) {
            note.textContent = "Live via /data · " + (payload.model || "SDG") + " · ecu=" + (payload.ecu || "—");
          }
        }
      })
      .catch(function () {
        /* /data unreachable — SSE remains the primary feed */
      });
  }, 150);

  var tick = function () {
    var t = Date.now() - startTime;
    var el = document.getElementById("lbl-ttl");
    el.textContent = (t / 1000).toFixed(1) + "s";
    requestAnimationFrame(tick);
  };
  requestAnimationFrame(tick);

  // Live chart rendering
  chartCanvas = document.getElementById("chart");
  if (chartCanvas) {
    chartCtx = chartCanvas.getContext("2d");
    resizeChart();
    window.addEventListener("resize", resizeChart);
    setInterval(drawChart, 100);
  }

  refreshCsvCtrl();
})();
</script>
</body>
</html>
"""


# --------------------------------------------------------------------------
# Main
# --------------------------------------------------------------------------
def parse_args(argv=None):
    parser = argparse.ArgumentParser(
        description="SUN DIAG GAUGE: BLE receiver + Web Gauge dashboard."
    )
    parser.add_argument(
        "--host", default=DEFAULT_HOST, help=f"bind address (default {DEFAULT_HOST})"
    )
    parser.add_argument(
        "--port", type=int, default=DEFAULT_PORT, help=f"HTTP port (default {DEFAULT_PORT})"
    )
    parser.add_argument(
        "--scan-timeout",
        type=float,
        default=15.0,
        help="BLE discovery timeout (default 15s)",
    )
    parser.add_argument(
        "--log-dir",
        type=Path,
        default=Path(__file__).resolve().parents[1] / "logs",
        help="Directory for CSV logs (default: project logs/)",
    )
    return parser.parse_args(argv)


def ble_main(args, payload_q, shared):
    """Async BLE worker. Runs until cancelled / KeyboardInterrupt."""

    async def run():
        device = await find_device(args.scan_timeout)
        print(f"[web_gauge] found '{device.name}' ({device.address})", flush=True)
        client = BleakClient(device)
        try:
            await client.connect()
            if not client.is_connected:
                print("[web_gauge] BLE connection failed", file=sys.stderr, flush=True)
                raise RuntimeError("BLE connection failed")
            service = client.services.get_service(SERVICE_UUID)
            characteristic = service.get_characteristic(NOTIFY_UUID)
            await client.start_notify(characteristic, notification_handler(payload_q, shared))
            print("[web_gauge] BLE connected; notifications enabled", flush=True)
            try:
                while True:
                    await asyncio.sleep(1.0)
            except asyncio.CancelledError:
                raise
        finally:
            await client.disconnect()

    return run()


def main():
    args = parse_args()
    args.log_dir.mkdir(parents=True, exist_ok=True)

    shared = Shared()
    payload_q = queue.Queue()

    csv_ctrl = CSVController(args.log_dir, payload_q)
    print(f"[web_gauge] CSV log dir: {csv_ctrl.log_dir}", flush=True)

    # Background CSV writer
    threading.Thread(
        target=write_csv_loop, args=(csv_ctrl,), daemon=True
    ).start()

    # HTTP server (background daemon thread)
    httpd = ThreadingHTTPServer((args.host, args.port), Handler)
    httpd.shared = shared
    httpd.payload_q = payload_q
    httpd.csv = csv_ctrl
    server_thread = threading.Thread(target=httpd.serve_forever, daemon=True)
    server_thread.start()
    print(
        f"[web_gauge] Open http://{args.host}:{args.port} in your browser.",
        flush=True,
    )
    print("[web_gauge] Streaming at /stream · JSON at /data · CSV in logs/", flush=True)

    try:
        asyncio.run(ble_main(args, payload_q, shared))
    except KeyboardInterrupt:
        print("\n[web_gauge] stopped by user.", flush=True)
    except Exception as exc:
        print(f"[web_gauge] ERROR: {exc}", file=sys.stderr, flush=True)
        return 1
    finally:
        httpd.shutdown()
        httpd.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
