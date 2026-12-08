// SUN DIAG GAUGE C2 - readable test build
// Protected reference headers are not modified.
#include "00_Config.h"
#include "01_State.h"
#include "02_KLine_Transport.h"
#include "03_Ecu_Decode.h"
#include "04_Dtc_Diag.h"
#include "05_Wireless_Telemetry.h"
#include "06_GPS.h"

void setup() {
  Serial.begin(9600, SERIAL_8N1, 5, 20);
  delay(200);
  Serial.print("[FW] ");
  Serial.print(FW_VERSION);
  Serial.print(" build ");
  Serial.println(FW_BUILD);
  Serial.println("SUN DIAG GAUGE C2 - COMPLETE");
  klineBegin();
  initBle();
  initWeb();
}

void loop() {
  gpsRefresh();
  web.handleClient();
  static uint8_t failCount = 0;

  if (millis() - lastPoll >= 100) {
    lastPoll = millis();
    if (ensure()) {
      if (decode()) {
        failCount = 0;
      } else if (++failCount >= 3) {
        group = 0;
        dtc.clearUsedThisIgnition = false;
        live.connected = false;
        failCount = 0;
#if DEBUG_KLINE
        Serial.println("[K-LINE] decode failed 3x; re-wake on next poll");
#endif
      }
    } else {
      live.connected = false;
    }
  }

  if (millis() - lastBle >= BLE_PERIOD_MS) {
    lastBle = millis();
    notifyJson();
    bleProcessDtcQueue();
  }

  static uint32_t ls = 0;
  if (millis() - ls >= 1000) {
    ls = millis();
#if DEBUG_ECU
    Serial.printf(
      "[SDG] model=%s id=%s rpm=%u ect=%.1f tps=%.1f bat=%.2f afr=%.2f "
      "gps=%.1f sats=%u raw=%lu\n",
      model, ecuId, live.rpm, live.ect, live.tps, live.bat, live.afr,
      gpsSpeed, gpsSats, gpsRawBytes
    );
#else
    Serial.printf(
      "[SDG] model=%s id=%s rpm=%u ect=%.1f tps=%.1f bat=%.2f afr=%.2f "
      "gps=%.1f sats=%u raw=%lu\n",
      model, ecuId, live.rpm, live.ect, live.tps, live.bat, live.afr,
      gpsSpeed, gpsSats, gpsRawBytes
    );
#endif
  }

  delay(2);
}
