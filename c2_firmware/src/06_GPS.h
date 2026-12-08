#pragma once

#include <Arduino.h>
#include <TinyGPSPlus.h>

// GPS module UART (HardwareSerial RX on GPIO5):
//   RX  = IO5 (GPS RX pin, via GPIO Matrix)
//   TX  = IO20 (Debug output, via GPIO Matrix)
//   baud= 9600
//   8N1, independent of UART0/UART1 default pins

static TinyGPSPlus gps;

// GPS telemetry exposed to the BLE JSON payload.
// gpsSpeed  : km/h, 1 decimal; sent as 0.0 when no fix / no data >2s.
// gpsSats   : satellites in view (0 when no fix).
static float gpsSpeed = 0.0f;
static uint32_t gpsSats = 0;
static uint32_t gpsLastFix = 0; // millis() of last valid fix (0 = none)
static uint32_t gpsRawBytes = 0; // raw bytes read from HardwareSerial

// Non-blocking NMEA reader; call every loop().
static void gpsRefresh() {
  while (Serial.available()) {
    int c = Serial.read();
    if (c >= 0) {
      gpsRawBytes += 1;
      if (gps.encode((char)c)) {
        if (gps.location.isValid()) {
          gpsSpeed = gps.speed.kmph();
          gpsSats = gps.satellites.value();
          gpsLastFix = millis();
        }
      }
    }
  }
  // No satellite lock, or no data for more than 2 seconds: report 0.0 / 0.
  if (gpsLastFix == 0 || (millis() - gpsLastFix) > 2000) {
    gpsSpeed = 0.0f;
    gpsSats = 0;
  }
}
