# SUN DIAG GAUGE C2 BLE — beta001

NodeMcu-ESP32-C2 ฝั่ง **BLE transmitter** สำหรับอ่าน Honda K-Line แบบ read-only แล้วส่ง telemetry JSON ไปยังจอ CYD/มือถือ

**Version:** `beta001` (`FW_VERSION`, `FW_BUILD` ใน `c2_firmware/src/00_Config.h`)

## Board & Port / บอร์ดและพอร์ต

| Item / รายการ | Value / ค่า |
|---|---|
| SoC | ESP32-C2 (`ESP8684H`), RISC-V, 2 MB Flash |
| USB/UART | CH340C → `/dev/ttyUSB0` |
| UART0 GPS/debug | `RX=IO5`, `TX=IO20`, `9600` 8N1 |
| K-Line | `RX=IO7`, `TX=IO6`, `10400` 8N1, 3.3 V transceiver only |
| Debug/monitor | `arduino-cli monitor -p /dev/ttyUSB0 -c baudrate=9600` |
| Avoid | `IO9` (do not use at boot) |

**ไทย:** ใช้ UART0 ผ่าน GPIO Matrix สำหรับ GPS/debug; `Serial` ไม่ควรใช้ SoftwareSerial เพราะ C2 เป็น RISC-V และเกิด Framing Error ขณะรัน NimBLE/Wi-Fi  
**English:** UART0 is remapped through the GPIO Matrix for GPS/debug; do not use SoftwareSerial on the RISC-V C2 (framing errors with NimBLE/Wi-Fi).

## Hardware / pinout

Pinout verified against `c2_firmware/src/00_Config.h`: K-Line `RX=IO7`, `TX=IO6`, `10400 8N1`; GPS UART0 `RX=IO5`, `TX=IO20`, `9600 8N1`; USB/CH340 `/dev/ttyUSB0`; avoid `IO9` at boot.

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
  - Device name: auto `SUN-DIAG-XXXX` (AP `SDG-LIVE-XXXX`) from BT MAC last 2 bytes; observed `SUN-DIAG-883A` (earlier test: `SUN-DIAG-3A00`)
  - Service UUID: `0xFFF0` / `0000fff0-0000-1000-8000-00805f9b34fb`
  - Notify UUID: `0xFFF1` / `0000fff1-0000-1000-8000-00805f9b34fb`
  - Write UUID: `0xFFF2` — รับ `DTC_READ`/`DTC_CLEAR` และตอบทาง `0xFFF1` ด้วย `{"dtc":1,...}`
  - Auto Echo Eraser: ตรวจว่า ECU ส่ง echo กลับหรือไม่ (20ms) แล้วปรับโหมดอัตโนมัติ
  - T20 poll ทุก 10 primary polls (~1 วินาที); T20 timeout ชั่วคราวไม่ทำให้ decode หลุด
  - JSON มี `fail` และ sensor เฉลี่ย `iat`, `map`, `o2`, `iacv`, `tpsV`, `ectV` พร้อม `gps`/`sats`/`epoch_s`
  - `epoch_s` คือ UTC Unix epoch seconds จาก GPS RMC; ค่า `0` เมื่อเวลาไม่ถูกต้อง/หมดอายุ (ไม่มี fix ที่ถูกต้อง หรือผ่านไปมากกว่า 2 วินาทีตั้งแต่ได้เวลา UTC ที่ถูกต้อง)
  - buffer ส่ง live คือ 384 bytes; ค่าสูงสุดประมาณ 340 bytes เพราะมี 6 sensor + `fail` + `epoch_s` ถ้าเกิน buffer `buildJson()` จะคืน false ไม่ตัด JSON ตรงกลาง (300 bytes เดิมไม่พอสำหรับ schema นี้)
  - ฝั่งรับต้อง compose notification หลายชิ้นให้เป็น JSON เต็ม

| Field / ช่อง | Meaning / ความหมาย |
|---|---|
| `epoch_s` | UTC Unix epoch seconds (seconds since 1970-01-01 UTC); `0` when GPS time is invalid/stale. C2 does not apply a timezone offset; the CYD adds UTC+7 for display. |
- **Wi-Fi AP** currently disabled (`ENABLE_WIFI=0`); if enabled, SSID `SDG-LIVE-XXXX`, `http://192.168.4.1/data`

### BLE 1-to-1 Lock & Auto Naming / ล็อก 1 ต่อ 1 และชื่ออัตโนมัติ

**ไทย:** `05_Wireless_Telemetry.h` ใช้ `esp_read_mac(..., ESP_MAC_BT)` (fallback `ESP_MAC_BASE`) แล้วสร้าง `SUN-DIAG-%02X%02X` จาก byte สุดท้าย 2 ของ MAC; `bleAdvertise()` จะคืน `-1` เมื่อ `bleConnHandle != 0xFFFF` ดังนั้นเมื่อมี client เชื่อมอยู่จะไม่ advertise ซ้ำ (1-to-1)  
**English:** `05_Wireless_Telemetry.h` derives `SUN-DIAG-XXXX` / `SDG-LIVE-XXXX` from `esp_read_mac(..., ESP_MAC_BT)` with `ESP_MAC_BASE` fallback. `bleAdvertise()` returns `-1` when `bleConnHandle != 0xFFFF`, so advertising is 1-to-1 and stops while connected.  
Observed: `[BLE] name=SUN-DIAG-883A`, `[BLE] adv_rc=0 adv=1`, zero panics (`SUN-DIAG-3A00` was an earlier test).

### DTC / DLC / `0xFFF2`

| Command / คำสั่ง | Behavior / พฤติกรรม |
|---|---|
| `DTC_READ` via Write `0xFFF2` | Read active/history DTCs; response on Notify `0xFFF1` as JSON |
| `DTC_CLEAR` via Write `0xFFF2` | Clear DTCs when the ECU/cycle allows; same JSON response path |
| `{"dtc":1,...}` | Confirm/status payload returned on `0xFFF1` |

**ไทย:** command/path เดียวกันกับ CYD client; อย่าส่งต่อ K-Line ตรงจาก CYD  
**English:** same command path as the CYD client; the display does not inject K-Line frames.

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
│   ├── src/06_GPS.h        <- GPS read + TinyGPSPlus (gpsSpeed, gpsSats, gpsRawBytes, UTC epoch_s)
│   ├── src/c2_firmware.ino <- main loop, BLE, Serial debug, WebServer
│   └── src/sdkconfig.h     <- NimBLE ext adv config
├── logs/                   <- บันทึกทดสอบ (ไม่ใช่เฟิร์มแวร์)
├── tools/                  <- สคริปต์ log_ble / log_sdg / web_gauge
├── web_full_ui/            <- หน้าเว็บเสริม (ไม่ใช่เฟิร์มแวร์ C2)
└── โค๊ดใช้เป็นต้นแบบห้ามแก้ไข/  <- โฟลเดอร์ต้นแบบ: ห้ามแก้ไข/ลบ
```

> ใน `c2_firmware/src/` มี 9 ไฟล์: `00_Config.h` ถึง `06_GPS.h`, `c2_firmware.ino`, และ `sdkconfig.h` ครับ
> JSON มี `"gps"`/`"sats"`/`"epoch_s"` จาก TinyGPSPlus และมี `"fail"` plus `iat`/`map`/`o2`/`iacv`/`tpsV`/`ectV`; `epoch_s` เป็น UTC Unix epoch seconds และ `0` เมื่อเวลาไม่ถูกต้อง/หมดอายุ

## Build / upload

รันจาก `/home/debian13/Desktop/SUN_DIAG_PROJECT/SUN_DIAG_GAUGE_C2_BLE`:

```bash
pio run -d c2_firmware
pio run -d c2_firmware -t upload --upload-port /dev/ttyUSB0
arduino-cli monitor -p /dev/ttyUSB0 -c baudrate=9600
```

Build ล่าสุด (`pio run` เท่านั้น, ไม่ flash): Flash 644,304 / 1,310,720 bytes (49.2%), RAM 23,772 / 278,528 bytes (8.5%). Source working tree มี `epoch_s`/GPS edits ใน `05_Wireless_Telemetry.h` และ `06_GPS.h` ที่ยังไม่ commit; ตัวเลขข้างต้นคือ build ที่ทำ local ก่อนหน้า
Observed boot: `[BLE] name=SUN-DIAG-883A`, `[BLE] adv_rc=0 adv=1`, zero panics (`SUN-DIAG-3A00` เป็นการทดสอบก่อนหน้า).

### Build/Upload Quick Reference / สรุปคำสั่ง

| Task / งาน | Command / คำสั่ง |
|---|---|
| Build | `pio run -d c2_firmware` |
| Upload | `pio run -d c2_firmware -t upload --upload-port /dev/ttyUSB0` |
| Monitor | `arduino-cli monitor -p /dev/ttyUSB0 -c baudrate=9600` |
| BLE scan (Linux) | `bluetoothctl` → `scan on` → look for `SUN-DIAG-883A` |

**ไทย:** build แยกจาก upload; อย่าอ้างว่า flash สำเร็จถ้าไม่ได้ใช้ `-t upload`  
**English:** build and upload are separate; do not claim a flash unless `-t upload` was used.

### Next steps / ขั้นตอนถัดไป

- Test live pairing between CYD and this C2/C3 box; verify `SUN-DIAG-883A` / `SUN-DIAG-B7C6` appears once and 1-to-1 advertising stops on connect.
- Optional gate for `0xFFF2`: add a PIN/confirmation gate before DTC_READ/DTC_CLEAR if the final product requires it.
- Commit the README/menu changes when ready; do not commit or push firmware binaries.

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
