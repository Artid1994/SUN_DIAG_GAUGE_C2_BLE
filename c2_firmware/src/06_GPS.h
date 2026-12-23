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
static uint32_t gpsEpochS = 0;   // UTC Unix epoch seconds (0 when invalid/stale)
static bool gpsTimeValid = false;
static uint32_t gpsTimeLast = 0; // millis() of last valid UTC date/time

// Days since 1970-01-01 for a proleptic Gregorian date (Howard Hinnant's
// civil calendar algorithm). GPS RMC time is UTC, so no timezone offset is
// applied; leap seconds are not represented in Unix time.
static uint32_t daysFromCivil(int y, unsigned m, unsigned d) {
  y -= (m <= 2);
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned mp = (m > 2) ? (m - 3) : (m + 9);
  const unsigned doy = (153u * mp + 2u) / 5u + d - 1u;
  const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
  return static_cast<uint32_t>(era * 146097 + static_cast<int>(doe) - 719468);
}

static uint32_t gpsUtcToEpoch(TinyGPSDate &date, TinyGPSTime &time) {
  return static_cast<uint32_t>(
      daysFromCivil(static_cast<int>(date.year()), date.month(), date.day()) *
          86400ULL +
      static_cast<uint64_t>(time.hour()) * 3600ULL +
      static_cast<uint64_t>(time.minute()) * 60ULL +
      static_cast<uint64_t>(time.second()));
}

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

        // Accept only a plausible UTC date/time (>= 2024) and refresh the
        // staleness stamp. A missing/invalid RMC clears the epoch immediately.
        if (gps.date.isValid() && gps.time.isValid() && gps.date.year() >= 2024) {
          gpsEpochS = gpsUtcToEpoch(gps.date, gps.time);
          gpsTimeLast = millis();
          gpsTimeValid = true;
        } else {
          gpsTimeValid = false;
          gpsEpochS = 0;
        }
      }
    }
  }
  // No satellite lock, or no data for more than 2 seconds: report 0.0 / 0.
  if (gpsLastFix == 0 || (millis() - gpsLastFix) > 2000) {
    gpsSpeed = 0.0f;
    gpsSats = 0;
  }

  // Keep the Unix epoch fresh only while a valid UTC date/time has arrived
  // recently; otherwise report 0.
  if (gpsTimeValid && (gpsTimeLast == 0 || (millis() - gpsTimeLast) > 2000)) {
    gpsTimeValid = false;
    gpsEpochS = 0;
  }
}
