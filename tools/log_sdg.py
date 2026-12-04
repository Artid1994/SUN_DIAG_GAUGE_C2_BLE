#!/usr/bin/env python3
"""Poll the SUN DIAG live JSON endpoint and append rows to a CSV log."""

import argparse
import csv
import json
import sys
import time
from datetime import datetime
from pathlib import Path
from urllib.error import HTTPError, URLError
from urllib.request import Request, urlopen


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
]


def fetch_data(url: str, timeout: float) -> dict:
    request = Request(url, headers={"Accept": "application/json"})
    with urlopen(request, timeout=timeout) as response:
        payload = json.loads(response.read().decode("utf-8"))
    if not isinstance(payload, dict):
        raise ValueError("endpoint response is not a JSON object")
    return payload


def row_from_payload(payload: dict) -> dict:
    return {column: payload.get(column, "") for column in COLUMNS}


def make_log_path(log_dir: Path) -> Path:
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    return log_dir / f"sdg_log_{stamp}.csv"


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Poll http://192.168.4.1/data and log SUN DIAG telemetry."
    )
    parser.add_argument("--url", default="http://192.168.4.1/data")
    parser.add_argument("--interval", type=float, default=0.5)
    parser.add_argument("--timeout", type=float, default=3.0)
    parser.add_argument(
        "--log-dir",
        type=Path,
        default=Path(__file__).resolve().parents[1] / "logs",
    )
    args = parser.parse_args()

    if args.interval <= 0:
        parser.error("--interval must be greater than zero")
    if args.timeout <= 0:
        parser.error("--timeout must be greater than zero")

    args.log_dir.mkdir(parents=True, exist_ok=True)
    log_path = make_log_path(args.log_dir)
    print(f"Logging {args.url} -> {log_path}", flush=True)
    print("Press Ctrl+C to stop.", flush=True)

    with log_path.open("w", newline="", encoding="utf-8") as logfile:
        writer = csv.DictWriter(logfile, fieldnames=COLUMNS, extrasaction="ignore")
        writer.writeheader()
        logfile.flush()

        try:
            while True:
                started = time.monotonic()
                try:
                    payload = fetch_data(args.url, args.timeout)
                    timestamp = datetime.now().astimezone().isoformat(timespec="milliseconds")
                    row = row_from_payload(payload)
                    row["timestamp"] = timestamp
                    writer.writerow(row)
                    logfile.flush()
                    print(
                        f"{timestamp} seq={row['seq']} ecu={row['ecu']} "
                        f"model={row['model']} rpm={row['rpm']} afr={row['afr']} "
                        f"ect={row['ect']} tps={row['tps']} bat={row['bat']} "
                        f"ign={row['ign']} inj={row['inj']} stft={row['stft']} "
                        f"ltft={row['ltft']}",
                        flush=True,
                    )
                except (HTTPError, URLError, TimeoutError, OSError, ValueError, json.JSONDecodeError) as exc:
                    print(f"{datetime.now().astimezone().isoformat(timespec='seconds')} ERROR: {exc}", file=sys.stderr, flush=True)

                delay = args.interval - (time.monotonic() - started)
                if delay > 0:
                    time.sleep(delay)
        except KeyboardInterrupt:
            print(f"\nStopped. CSV log: {log_path}", flush=True)

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
