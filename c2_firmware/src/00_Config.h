#pragma once

#include <Arduino.h>

#include <WiFi.h>
#include <WebServer.h>
#include <string.h>
#include <math.h>

#define FW_VERSION "beta001"
#define FW_BUILD "beta001 (" __DATE__ " " __TIME__ ")"

#ifndef DEBUG_KLINE
#define DEBUG_KLINE 1
#endif
#ifndef DEBUG_ECU
#define DEBUG_ECU 1
#endif
#ifndef DEBUG_DTC
#define DEBUG_DTC 1
#endif
#ifndef DEBUG_BLE
#define DEBUG_BLE 1
#endif

#ifndef ENABLE_WIFI
#define ENABLE_WIFI 0
#endif

static constexpr int KLINE_RX_PIN = 7;
static constexpr int KLINE_TX_PIN = 6;
static constexpr uint32_t KLINE_BAUD = 10400;
static constexpr uint32_t KLINE_ECHO_TIMEOUT_MS = 20;
static constexpr uint32_t USB_BAUD = 9600;
static constexpr uint32_t BLE_PERIOD_MS = 100;
static constexpr char BLE_SERVICE_UUID[] = "FFF0";
static constexpr char BLE_CHAR_TX_UUID[] = "FFF1";

static const uint8_t WAKE[] = {0xFE, 0x04, 0x72, 0x8C};
static const uint8_t AN[] = {0x2C, 0x41, 0x4E, 0x23};
static const uint8_t TN[] = {0x2C, 0x54, 0x4E, 0x23};
static const uint8_t SESSION[] = {0x72, 0x05, 0x00, 0xF0, 0x99};
static const uint8_t ECU_ID[] = {0x72, 0x07, 0x72, 0x00, 0x00, 0x05, 0x10};
static const uint8_t T17[] = {0x72, 0x05, 0x71, 0x17, 0x01};
static const uint8_t T20[] = {0x72, 0x05, 0x71, 0x20, 0xF8};
static const uint8_t T11[] = {0x72, 0x05, 0x71, 0x11, 0x07};

struct EcuMap {
  const char *id;
  const char *model;
  uint8_t group;
  bool allowed;
  bool ambiguous;
};

static const EcuMap ECU_MAP[] = {
  {"0104780D01", "LEAD125", 1, 1, 0},
  {"0105950D01", "LEAD125", 1, 1, 0},
  {"01052A0D01", "GIORNO+125", 1, 1, 0},
  {"0101990D01", "PCX150", 2, 1, 0},
  {"0102180D01", "PCX150", 2, 1, 0},
  {"0102990D01", "PCX150", 2, 1, 0},
  {"0903CF0D01", "PCX160 e:HEV", 2, 1, 0},
  {"0103CF0D01", "PCX160", 2, 1, 0},
  {"0103D00D01", "PCX160", 2, 1, 0},
  {"0105040D01", "PCX160", 2, 1, 0},
  {"0105050D01", "PCX160", 2, 1, 0},
  {"0105B40D01", "PCX160", 2, 1, 0},
  {"0105B30D01", "PCX160", 2, 1, 0},
  {"0105B30D02", "PCX160", 2, 1, 0},
  {"0105B40D02", "PCX160 ABS", 2, 1, 0},
  {"01046D0D01", "CLICK160", 2, 1, 0},
  {"0100B20D01", "WAVE110i", 3, 1, 0},
  {"0100CE0D02", "WAVE110i", 3, 1, 0},
  {"0100CE0D01", "WAVE110", 3, 1, 0},
  {"0101610D01", "WAVE110i", 3, 1, 0},
  {"0102B90D01", "WAVE110i", 3, 1, 0},
  {"01034C0D01", "WAVE110i", 3, 1, 0},
  {"01034C0D11", "WAVE110i", 3, 1, 0},
  {"01040F0D01", "WAVE110i", 3, 1, 0},
  {"0105550D01", "WAVE110i", 3, 1, 0},
  {"01033E0D01", "WAVE125i", 3, 1, 0},
  {"01034F0D01", "WAVE125i", 3, 1, 0},
  {"0102580D01", "WAVE125i", 3, 1, 0},
  {"0101B30D01", "WAVE125i", 3, 1, 0},
  {"01047B0D01", "WAVE125i", 3, 1, 0},
  {"0101BA0D01", "DREAM110", 3, 1, 0},
  {"0102B50D01", "DREAM CUB110", 3, 1, 0},
  {"0103FA0D01", "SUPER CUB110", 3, 1, 0},
  {"0105260D01", "SUPER CUB110", 3, 1, 0},
  {"01010E0D01", "AMBIGUOUS WAVE/CUB", 3, 0, 1},
  {"0101880D01", "WAVE110i", 3, 1, 0},
  {"0106A70D01", "GIORNO+125 2026 (UNVERIFIED)", 1, 0, 0},
  {"0106900D11", "LEAD125 2026 (UNVERIFIED)", 1, 0, 0}
};

static constexpr uint8_t ECU_MAP_N = sizeof(ECU_MAP) / sizeof(ECU_MAP[0]);
