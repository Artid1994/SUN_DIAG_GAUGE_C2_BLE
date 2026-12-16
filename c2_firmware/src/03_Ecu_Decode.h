#pragma once

static uint8_t primaryPollsSinceT20 = 0;

static bool wakeConnect() {
  KLINE.end();
  pinMode(KLINE_TX_PIN, OUTPUT);
  digitalWrite(KLINE_TX_PIN, HIGH);
  digitalWrite(KLINE_TX_PIN, LOW);
  delay(70);
  digitalWrite(KLINE_TX_PIN, HIGH);
  delay(130);
  klineBegin();

  sendNoReply(WAKE, sizeof(WAKE));
  sendNoReply(AN, sizeof(AN));
  sendNoReply(TN, sizeof(TN));
  return true;
}

static bool session() {
  uint8_t r[32];
  uint8_t n;
  return sendFrame(SESSION, sizeof(SESSION), r, sizeof(r), n, 300);
}

static void hex5(char *o, const uint8_t *p) {
  for (uint8_t i = 0; i < 5; i++) snprintf(o + i * 2, 3, "%02X", p[i]);
  o[10] = 0;
}

static bool detect() {
  uint8_t r[64];
  uint8_t n = 0;
  if (!sendFrame(ECU_ID, sizeof(ECU_ID), r, sizeof(r), n, 500)) return false;

#if DEBUG_ECU
  Serial.printf("[ECU_ID] RAW RX n=%u:", n);
  for (uint8_t i = 0; i < n; i++) Serial.printf(" %02X", r[i]);
  Serial.println();
#endif

  // The command echo is consumed above; scan every valid five-byte window in reply.
  for (uint8_t off = 0; off + 5 <= n - 1; off++) {
    char id[16];
    hex5(id, r + off);
    for (uint8_t i = 0; i < ECU_MAP_N; i++) {
      if (strcmp(id, ECU_MAP[i].id) != 0) continue;
      strcpy(ecuId, id);
      strncpy(model, ECU_MAP[i].model, sizeof(model) - 1);
      model[sizeof(model) - 1] = 0;
      const uint8_t nextGroup = (ECU_MAP[i].ambiguous || !ECU_MAP[i].allowed) ? 0 : ECU_MAP[i].group;
      if (group != 0 && nextGroup == 0) dtc.clearUsedThisIgnition = false;
      group = nextGroup;
      primaryPollsSinceT20 = 0;
      return group != 0;
    }
  }

  strcpy(ecuId, "UNKNOWN");
  strcpy(model, "ECU ไม่รองรับ");
  if (group != 0) dtc.clearUsedThisIgnition = false;
  group = 0;
  return false;
}

static float trim(uint8_t x) {
  return (((float)x / 128.0f) * 0.998f - 1.0f) * 100.0f;
}

static float trimP(uint8_t x) {
  return ((float)x / 128.258f - 1.0f) * 100.0f;
}

static float pcxAfr(float x) {
  static const float ix[] = {
    0, .020, .028, .042, .098, .351,
    .6925, .800, .870, .936, 1.014
  };
  static const float oy[] = {
    20, 18.7, 18, 17, 16.1, 15,
    14, 13, 12, 11, 10
  };

  if (x <= ix[0]) return oy[0];

  for (uint8_t i = 1; i < 11; i++) {
    if (x <= ix[i]) {
      return oy[i - 1] + (oy[i] - oy[i - 1]) * (x - ix[i - 1]) / (ix[i] - ix[i - 1]);
    }
  }

  return 10;
}

static bool readTable(const uint8_t *cmd, uint8_t cmdN, uint8_t *r, uint8_t &n) {
  return sendFrame(cmd, cmdN, r, 64, n, 400);
}

static bool decode() {
  uint8_t main[64];
  uint8_t aux[64];
  uint8_t nm = 0;
  uint8_t na = 0;
  const uint8_t *mc = (group == 2) ? T11 : T17;
  const uint8_t ml = (group == 2) ? sizeof(T11) : sizeof(T17);

  if (!readTable(mc, ml, main, nm)) return false;
  // PCX/CLICK T11 needs main[27] for IACV flow; keep bounds explicit.
  if ((group == 2 && nm < 28) || (group != 2 && nm < 20)) return false;

  if (group == 2) {
    live.rpm = ((uint16_t)main[9] << 8) | main[10];
    live.tps = constrain(main[12] / 2.0f, 0.0f, 100.0f);
    live.ect = main[14] - 40;
    live.bat = main[21] / 10.0f;
    live.inj = (((uint16_t)main[23] << 8) | main[24]) / 250.0f;
    live.ign = (main[25] - 128) / 2.0f;
    live.tpsV = main[11] * (5.0f / 256.377f);
    live.ectV = main[13] * (5.0f / 256.377f);
    live.iat = main[16] - 40;
    live.map = main[18];
    live.iacv = main[27] / 13.0121f;
  } else {
    live.rpm = ((uint16_t)main[4] << 8) | main[5];
    live.tps = constrain(main[7] * .5f, 0.0f, 100.0f);
    live.ect = (group == 1 ? main[13] : main[11]) - 40;
    live.bat = main[14] / 10.0f;
    live.inj = (((uint16_t)main[15] << 8) | main[16]) / 250.0f;
    live.ign = main[17] / 2.0f - 64.0f;
    live.ltft = trim(main[18]);
    live.tpsV = main[6] * (5.0f / 256.0f);
    live.ectV = (group == 1 ? main[8] : main[10]) * (5.0f / 256.0f);
    live.iat = 0;
    live.map = 0;
    live.iacv = 0;
  }

  primaryPollsSinceT20++;
  if (primaryPollsSinceT20 >= 10) {
    if (readTable(T20, sizeof(T20), aux, na)) {
      if ((group == 2 && na >= 12) || (group != 2 && na >= 7)) {
        if (group == 2) {
          live.afr = pcxAfr((aux[9] / 753.747f) * 14.7f);
          live.o2 = (aux[9] / 753.747f) * 14.7f;
          live.stft = trimP(aux[10]);
        } else {
          live.afr = (group == 3) ? 0.0f : 20.0f - aux[4] * .17857f;
          live.o2 = aux[4] * (2.5f / 128.0f);
          live.stft = trim(aux[5]);
        }
        live.stftOk = true;
        primaryPollsSinceT20 = 0;
      } else {
        // T20 reply too short: keep last AFR/STFT and retry after 10 polls.
        primaryPollsSinceT20 = 0;
      }
    } else {
      // Transient T20 timeout: keep primary sensors and last AFR/STFT.
      // Do not fail the whole decode; retry T20 on the next poll.
    }
  }

  live.ltftOk = (group != 2);
  live.connected = true;
  live.last = millis();
  live.seq++;
  return true;
}

static bool ensure() {
  if (group) return true;
  if (!wakeConnect()) return false;
  session();
  return detect();
}
