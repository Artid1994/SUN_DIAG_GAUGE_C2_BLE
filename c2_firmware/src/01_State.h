#pragma once

struct Live {
  uint32_t seq = 0;
  uint32_t last = 0;
  uint16_t rpm = 0;
  float afr = 0;
  float ect = 0;
  float tps = 0;
  float bat = 0;
  float ign = 0;
  float inj = 0;
  float stft = 0;
  float ltft = 0;
  float iat = 0;
  float map = 0;
  float o2 = 0;
  float iacv = 0;
  float tpsV = 0;
  float ectV = 0;
  bool stftOk = false;
  bool ltftOk = false;
  bool connected = false;
};

struct Dtc {
  char lines[12][72]{};
  uint8_t count = 0;
  uint8_t current = 0;
  uint8_t past = 0;
  bool readOk = false;
  bool clearOk = false;
  bool clearUsedThisIgnition = false;
  bool busy = false;
  char status[48] = "READY";
};

HardwareSerial KLINE(1);
WebServer web(80);
Live live;
Dtc dtc;

uint16_t bleConnHandle = 0xFFFF;
uint16_t bleTxValHandle = 0;
volatile bool bleSub = false;
volatile uint16_t bleMtu = 23;
uint32_t lastPoll = 0;
uint32_t lastBle = 0;
uint32_t klineFailCount = 0;
uint8_t group = 0;
char ecuId[16] = "UNKNOWN";
char model[32] = "ECU ไม่รองรับ";
