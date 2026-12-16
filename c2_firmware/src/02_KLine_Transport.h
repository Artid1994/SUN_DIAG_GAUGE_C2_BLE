#pragma once

static uint8_t checksum(const uint8_t *p, uint8_t n) {
  uint16_t s = 0;
  for (uint8_t i = 0; i < n; i++) s += p[i];
  return (uint8_t)(0x100 - (s & 255));
}

static bool sumOk(const uint8_t *p, uint8_t n) {
  uint8_t s = 0;
  for (uint8_t i = 0; i < n; i++) s += p[i];
  return s == 0;
}

static void flushKline() {
  while (KLINE.available()) KLINE.read();
}

static bool readBytes(uint8_t *p, uint8_t n, uint32_t ms) {
  uint8_t k = 0;
  uint32_t t = millis();
  while (k < n && (millis() - t) < ms) {
    while (KLINE.available() && k < n) p[k++] = KLINE.read();
    delay(1);
  }
  return k == n;
}

static void frameFail(const char *why, const uint8_t *tx, uint8_t txN) {
  klineFailCount++;
#if DEBUG_KLINE
  Serial.printf("[K-LINE] %s cmd=", why);
  for (uint8_t i = 0; i < txN && i < 8; i++) Serial.printf("%02X ", tx[i]);
  Serial.println();
#endif
}

enum KlineEchoMode : uint8_t {
  KLINE_ECHO_UNKNOWN = 0,
  KLINE_ECHO_PRESENT,
  KLINE_ECHO_ABSENT
};

static KlineEchoMode klineEchoMode = KLINE_ECHO_UNKNOWN;

static void setEchoMode(KlineEchoMode mode) {
  if (klineEchoMode == mode) return;
  klineEchoMode = mode;
#if DEBUG_KLINE
  Serial.printf("[K-LINE] auto echo=%s\n", mode == KLINE_ECHO_PRESENT ? "ON" : "OFF");
#endif
}

static bool isCommandAllowed(const uint8_t *tx, uint8_t txN) {
  if (!tx) return false;
  const uint8_t *fixed[] = {WAKE, AN, TN, SESSION, ECU_ID, T17, T20, T11};
  const uint8_t fixedN[] = {
    sizeof(WAKE), sizeof(AN), sizeof(TN), sizeof(SESSION),
    sizeof(ECU_ID), sizeof(T17), sizeof(T20), sizeof(T11)
  };
  for (uint8_t i = 0; i < sizeof(fixedN) / sizeof(fixedN[0]); i++) {
    if (txN == fixedN[i] && memcmp(tx, fixed[i], txN) == 0) return true;
  }
  if (txN != 5 || tx[0] != 0x72 || tx[1] != 0x05) return false;
  if (tx[2] == 0x74 || tx[2] == 0x73) return true;
  return tx[2] == 0x60 && tx[3] == 0x03;
}

static bool sendFrame(const uint8_t *tx, uint8_t txN, uint8_t *reply,
                      uint8_t cap, uint8_t &n, uint32_t timeout = 300) {
  n = 0;
  if (!isCommandAllowed(tx, txN)) {
    frameFail("BLOCKED_COMMAND", tx, txN);
    return false;
  }
  flushKline();
  KLINE.write(tx, txN);
  KLINE.flush();

  uint8_t headerBytes = 0;
  if (klineEchoMode != KLINE_ECHO_ABSENT) {
    uint8_t echoPos = 0;
    uint32_t echoStart = millis();
    while (echoPos < txN && (millis() - echoStart) < KLINE_ECHO_TIMEOUT_MS) {
      if (!KLINE.available()) {
        delay(1);
        continue;
      }

      uint8_t b = (uint8_t)KLINE.read();
      if (echoPos == 0 && b == 0x02) {
        setEchoMode(KLINE_ECHO_ABSENT);
        reply[0] = b;
        headerBytes = 1;
        break;
      }
      if (b != tx[echoPos]) {
        frameFail("ECHO_MISMATCH", tx, txN);
        return false;
      }
      echoPos++;
    }

    if (echoPos == txN) {
      setEchoMode(KLINE_ECHO_PRESENT);
    } else if (headerBytes == 0 && echoPos == 0) {
      setEchoMode(KLINE_ECHO_ABSENT);
    } else if (headerBytes == 0) {
      frameFail("ECHO_PARTIAL", tx, txN);
      return false;
    }
  }

  if (!readBytes(reply + headerBytes, 2 - headerBytes, timeout)) {
    frameFail("TIMEOUT", tx, txN);
    return false;
  }
  if (reply[0] != 0x02 || reply[1] < 4 || reply[1] > cap) {
    frameFail("BAD_HEADER", tx, txN);
    return false;
  }

  n = reply[1];
  if (!readBytes(reply + 2, n - 2, 100)) {
    frameFail("TIMEOUT", tx, txN);
    return false;
  }
  if (!sumOk(reply, n)) {
    frameFail("BAD_SUM", tx, txN);
    return false;
  }
  return true;
}

static void klineBegin() {
  KLINE.end();
  pinMode(KLINE_TX_PIN, OUTPUT);
  digitalWrite(KLINE_TX_PIN, HIGH);
  pinMode(KLINE_RX_PIN, INPUT_PULLUP);
  KLINE.begin(KLINE_BAUD, SERIAL_8N1, KLINE_RX_PIN, KLINE_TX_PIN);
  klineEchoMode = KLINE_ECHO_UNKNOWN;
  delay(10);
}

static bool sendNoReply(const uint8_t *tx, uint8_t n) {
  if (!isCommandAllowed(tx, n)) {
    frameFail("BLOCKED_COMMAND", tx, n);
    return false;
  }
  flushKline();
  KLINE.write(tx, n);
  KLINE.flush();
  delay(100);
  return true;
}
