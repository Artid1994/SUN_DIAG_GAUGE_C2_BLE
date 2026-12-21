#pragma once

static void dtcClear() {
  dtc.count = 0;
  dtc.current = 0;
  dtc.past = 0;
  for (auto &x : dtc.lines) x[0] = 0;
}

static bool dtcReadGroup(uint8_t svc, bool cur) {
  bool got = false;

  for (uint8_t pg = 1; pg <= 0x0B; pg++) {
    uint8_t c[5] = {0x72, 0x05, svc, pg, 0};
    c[4] = checksum(c, 4);
    uint8_t r[64];
    uint8_t n = 0;

    if (!sendFrame(c, 5, r, sizeof(r), n, 500)) continue;
    got = true;

    for (uint8_t p = 5; p + 1 < n - 1 && p <= 9; p += 2) {
      uint8_t a = r[p];
      uint8_t b = r[p + 1];
      if ((a == 0 && b == 0) || (a == 255 && b == 255)) continue;

      bool dup = false;
      for (uint8_t i = 0; i < dtc.count; i++) {
        char q[16];
        snprintf(q, sizeof(q), "%c %02u-%02u", cur ? 'C' : 'P', a, b);
        if (!strncmp(dtc.lines[i], q, 7)) dup = true;
      }

      if (!dup && dtc.count < 12) {
        snprintf(dtc.lines[dtc.count], 72,
                 "%c %02u-%02u UNKNOWN DTC", cur ? 'C' : 'P', a, b);
        // Only advance counters when a line was actually stored, so cur/pas
        // can never exceed the 12-slot lines[] capacity.
        dtc.count++;
        if (cur) dtc.current++;
        else dtc.past++;
      }
    }

    if (n > 2 && r[2] == 0) break;
  }

  return got;
}

static void dtcRead() {
  // Every path leaves dtc.busy consistent, including the early returns.
  dtc.busy = true;
  if (live.rpm > 0) {
    dtc.busy = false;
    strcpy(dtc.status, "READ LOCK: ENGINE RUNNING");
    return;
  }

  dtcClear();
  if (!ensure()) {
    dtc.busy = false;
    strcpy(dtc.status, "READ FAILED: ECU OFF");
    return;
  }

  bool a = dtcReadGroup(0x74, true);
  bool b = dtcReadGroup(0x73, false);
  dtc.readOk = a || b;
  snprintf(dtc.status, sizeof(dtc.status),
           dtc.readOk ? "CURRENT:%u PAST:%u" : "READ FAILED",
           dtc.current, dtc.past);
  dtc.busy = false;
}

static void dtcClearCmd() {
  // dtc.busy is owned by bleProcessDtcQueue(); reset on every path so a
  // rejected clear (RPM/battery/not-read-yet/no-code/limit) cannot wedge it.
  dtc.busy = true;
  if (live.rpm > 0) {
    dtc.busy = false;
    strcpy(dtc.status, "CLEAR LOCK: RPM!=0");
    return;
  }
  if (live.bat < 11.5f) {
    dtc.busy = false;
    strcpy(dtc.status, "CLEAR LOCK: BAT<11.5V");
    return;
  }
  if (!dtc.readOk) {
    dtc.busy = false;
    strcpy(dtc.status, "CLEAR LOCK: READ FIRST");
    return;
  }
  if (dtc.count == 0) {
    dtc.busy = false;
    strcpy(dtc.status, "CLEAR LOCK: NO CODE");
    return;
  }
  if (dtc.clearUsedThisIgnition) {
    dtc.busy = false;
    strcpy(dtc.status, "CLEAR LOCK: CLEAR LIMIT");
    return;
  }

  uint8_t c[5] = {0x72, 0x05, 0x60, 0x03, 0};
  c[4] = checksum(c, 4);
  uint8_t r[32];
  uint8_t n = 0;
  if (!sendFrame(c, 5, r, sizeof(r), n, 500)) {
    dtc.busy = false;
    dtc.clearOk = false;
    strcpy(dtc.status, "CLEAR FAILED");
    return;
  }
  dtc.clearUsedThisIgnition = true;
  delay(150);
  dtcRead();
  const bool firstVerify = dtc.readOk && dtc.count == 0;
  delay(800);
  dtcRead();
  const bool secondVerify = dtc.readOk && dtc.count == 0;
  dtc.clearOk = firstVerify && secondVerify;
  strcpy(dtc.status, dtc.clearOk ? "CLEAR VERIFIED 2X" : "CLEAR VERIFY FAILED");
}
