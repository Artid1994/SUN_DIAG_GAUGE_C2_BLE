# SUN DIAG GAUGE C2 BLE — beta001

NodeMcu-ESP32-C2 ฝั่ง **BLE transmitter** สำหรับอ่าน Honda K-Line แบบ read-only แล้วส่ง telemetry JSON ไปยังจอ CYD/มือถือ

**Version:** `beta001` (`FW_VERSION`, `FW_BUILD` ใน `c2_firmware/src/00_Config.h`)

## Hardware / pinout

| สัญญาณ | ขา | หมายเหตุ |
|---|---|---|
| K-LINE RX (UART1) | `IO7` | รับจากตัวแปลง K-Line |
| K-LINE TX (UART1) | `IO6` | ส่งไปตัวแปลง K-Line |
| GND | GND | ต้องต่อร่วมกับ ECU |
| ระดับสัญญาณ | 3.3 V | ใช้วงจรแปลง K-Line ที่เหมาะสม |
| Baud | `10400`, `8N1` | K-Line |
| GPS RX (HW UART0) | `IO5` | ย้ายจาก SoftwareSerial → Hardware UART0 ผ่าน GPIO Matrix: `Serial.begin(9600, SERIAL_8N1, 5, 20)` (เปลี่ยนจาก IO4 ตาม commit ebe43cf) |
| GPS TX (HW UART0) | `IO20` | Debug TX (TX0) — ส่ง log/debug ออกทาง UART0 TX0 |
| USB serial / upload | TX0=`IO20` RX0=`IO19` | ผ่านชิป CH340C — แต่ `Serial` ถูก remap เป็น UART0 5/20 สำหรับ GPS ต้องตรวจสอบว่า RX0=IO19 ไม่ถูกแย่ง/เสียสัญเคาะกัน |
 | Serial Monitor | `9600` baud | 9600 baud (USB_BAUD = 9600) |
| หลีกเลี่ยง | `IO9` | ขาที่ไม่ควรใช้งาน |

- GPS: VCC=3.3V, GND=GND, TX_GPS → IO5 (ห้ามต่อ 5V ตรงเข้า IO5)

> หมายเหตุ: `Serial` ถูก remap เป็น UART0 5/20 เพื่อรับ GPS/debug ถ้า USB serial ยังใช้ RX0=IO19 ต้องทดสอบ upload/monitor จริงก่อนใช้งานร่วม

- ไม่ใช้ SoftwareSerial ครับ: จังหวะ Interrupt เพี้ยนบน RISC-V ESP32-C2 ขณะรัน NimBLE+Wi-Fi จนเกิด Framing Error
- ไม่ใช้ RMT ครับ: ไม่มี `rmt_rx.h` ในแพ็กเกจ C2 / frameworks

## Wireless

- **BLE** (ESP-IDF NimBLE, Extended Advertising, 1M PHY, JSON ~10 Hz)
  - Device name: `SUN-DIAG-C2-BLE`
  - Service UUID: `0xFFF0` / `0000fff0-0000-1000-8000-00805f9b34fb`
  - Notify UUID: `0xFFF1` / `0000fff1-0000-1000-8000-00805f9b34fb`
  - Write UUID: `0xFFF2` — รับ `DTC_READ`/`DTC_CLEAR` และตอบทาง `0xFFF1` ด้วย `{"dtc":1,...}`
  - Auto Echo Eraser: ตรวจว่า ECU ส่ง echo กลับหรือไม่ (20ms) แล้วปรับโหมดอัตโนมัติ
  - T20 poll ทุก 10 primary polls (~1 วินาที); T20 timeout ชั่วคราวไม่ทำให้ decode หลุด
  - JSON มี `fail` และ sensor เฉลี่ย `iat`, `map`, `o2`, `iacv`, `tpsV`, `ectV` พร้อม `gps`/`sats`
  - buffer ส่ง live คือ 384 bytes; ค่าสูงสุดประมาณ 340 bytes เพราะมี 6 sensor + `fail` เพิ่ม ถ้าเกิน buffer `buildJson()` จะคืน false ไม่ตัด JSON ตรงกลาง (300 bytes เดิมไม่พอสำหรับ schema นี้)
  - ฝั่งรับต้อง compose notification หลายชิ้นให้เป็น JSON เต็ม
- **Wi-Fi AP** (ถ้าเปิด `ENABLE_WIFI`): SSID `SDG-LIVE`, `http://192.168.4.1/data`

## โครงสร้าง

```text
SUN_DIAG_GAUGE_C2_BLE/
├── c2_firmware/            <- target PlatformIO (src/00..06 + src/c2_firmware.ino + sdkconfig.h)
│   ├── platformio.ini
│   ├── src/00_Config.h     <- version beta001, ขา, UUID, ECU map
│   ├── src/01_State.h      <- Live/Dtc/state incl. klineFailCount
│   ├── src/02_KLine_Transport.h <- K-Line + Auto Echo Eraser
│   ├── src/03_Ecu_Decode.h <- decode + 10:1 T20 polling + 6 secondary sensors
│   ├── src/04_Dtc_Diag.h   <- DTC read/clear
│   ├── src/05_Wireless_Telemetry.h <- BLE 0xFFF0/1/2 + JSON
│   ├── src/06_GPS.h        <- GPS read + TinyGPSPlus (gpsSpeed, gpsSats, gpsRawBytes)
│   ├── src/c2_firmware.ino <- main loop, BLE, Serial debug, WebServer
│   └── src/sdkconfig.h     <- NimBLE ext adv config
├── logs/                   <- บันทึกทดสอบ (ไม่ใช่เฟิร์มแวร์)
├── tools/                  <- สคริปต์ log_ble / log_sdg / web_gauge
├── web_full_ui/            <- หน้าเว็บเสริม (ไม่ใช่เฟิร์มแวร์ C2)
└── โค๊ดใช้เป็นต้นแบบห้ามแก้ไข/  <- โฟลเดอร์ต้นแบบ: ห้ามแก้ไข/ลบ
```

> ใน `c2_firmware/src/` มี 9 ไฟล์: `00_Config.h` ถึง `06_GPS.h`, `c2_firmware.ino`, และ `sdkconfig.h` ครับ
> JSON มี `"gps"`/`"sats"` จาก TinyGPSPlus และมี `"fail"` plus `iat`/`map`/`o2`/`iacv`/`tpsV`/`ectV`

## Build / upload

รันจาก `/home/debian13/Desktop/SUN_DIAG_PROJECT/SUN_DIAG_GAUGE_C2_BLE`:

```bash
pio run -d c2_firmware
pio run -d c2_firmware -t upload --upload-port /dev/ttyUSB0
arduino-cli monitor -p /dev/ttyUSB0 -c baudrate=9600
```

Build ล่าสุด (`pio run` เท่านั้น, ไม่ flash): Flash 644,126 / 1,310,720 bytes (49.1%), RAM 23,740 / 278,528 bytes (8.5%)

## Troubleshooting Note

- **ทำไมไม่ `EspSoftwareSerial`?**
  - ESP32-C2 ใช้ RISC-V (40 MHz) และจังหวะ Interrupt ของ SoftwareSerial เพี้ยนมาก
  - ขณะรัน NimBLE + Wi-Fi พร้อมกัน เกิด Framing Error / ไม่ stable
  - แก้: ใช้ Hardware UART0 บนขา IO5 (RX) / IO20 (TX) ผ่าน GPIO Matrix (SoftwareSerial ถูกลบจาก platformio.ini / lib_deps)

- **ทำไมไม่ `RMT`?**
  - โครงสร้าง Hardware เขียนต้อง `driver/rmt_rx.h` และรีจิสเตอร์ `rmt_driver_install` / `rmt_read`
  - แพ็กเกจ framework ของ ESP32-C2 ไม่มี `rmt_rx.h` — **ไม่รองรับ RMT** ครับ

## วิธีรันสคริปต์ฝั่ง Debian 13 (tools/log_ble.py, tools/web_gauge.py)

```bash
# 1. ติดตั้ง dependency (ถ้ายังไม่ได้ติดตั้ง)
python3 -m venv venv
source venv/bin/activate
pip install pyserial bleak requests

# 2. log_ble.py  (บันทึก GPS / BLE / K-Line + คอลัมน์ gps / sats)
python3 tools/log_ble.py --serial /dev/ttyUSB0 --baud 9600 --out logs/ble_$(date +%F_%H%M%S).csv

# 3. web_gauge.py  (web gauge + CSV export คอลัมน์ gps / sats + กันไม่ให้เบี่ยงเวลา)
python3 tools/web_gauge.py --serial /dev/ttyUSB0 --baud 9600 --csv logs/sdg_log.csv
```

### Cold Start กลางแจ้ง (1–3 นาที) — ตรวจสอบ

- [ ] เริ่ม `web_gauge.py` / `log_ble.py` ก่อน
- [ ] ปล่อยให้บอร์ด boot และ BLE advertisements รายงานครบ 1–3 นาที
- [ ] ตรวจสอบคอลัมน์ `gps` (km/h) และ `sats` (°)

## Security / paths

- **ห้ามแตะโฟลเดอร์ต้นแบบ** `โค๊ดใช้เป็นต้นแบบห้ามแก้ไข/` — สำเนาไว้เพื่ออ้างอิงเท่านั้น
- `c2_firmware/src/` เป็น source หลักของ firmware; `tools/` ใช้สำหรับบันทึก/วิเคราะห์ข้อมูล
- อย่าแก้ไข `โค๊ดใช้เป็นต้นแบบห้ามแก้ไข/`, `SUN_DIAG_CYD_DISPLAY*` หรือ `APP/` จากโปรเจกต์นี้
