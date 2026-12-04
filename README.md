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
| GPS RX (HW UART0) | `IO4` | ย้ายจาก SoftwareSerial → Hardware UART0 ผ่าน GPIO Matrix: `Serial.begin(9600, SERIAL_8N1, 4, 20)` |
| GPS TX (HW UART0) | `IO20` | Debug TX (TX0) — ส่ง log/debug ออกทาง UART0 TX0 |
| USB serial / upload | TX0=`IO20` RX0=`IO19` | ผ่านชิป CH340C — เสียบอัปโหลดได้ตลอดเวลาโดยไม่ต้องถอดสาย GPS IO4 |
| Serial Monitor | `9600` baud | 9600 baud (USB_BAUD = 9600) |
| หลีกเลี่ยง | `IO9` | ขาที่ไม่ควรใช้งาน |

- GPS: VCC=3.3V, GND=GND, TX_GPS → IO4 (ห้ามต่อ 5V ตรงเข้า IO4)
- ไม่ใช้ SoftwareSerial ครับ: จังหวะ Interrupt เพี้ยนบน RISC-V ESP32-C2 ขณะรัน NimBLE+Wi-Fi จนเกิด Framing Error
- ไม่ใช้ RMT ครับ: ไม่มี `rmt_rx.h` ในแพ็กเกจ C2 / frameworks

## Wireless

- **BLE** (ESP-IDF NimBLE, Extended Advertising, 1M PHY, JSON ~10 Hz)
  - Device name: `SUN-DIAG-C2-BLE`
  - Service UUID: `0xFFF0` / `0000fff0-0000-1000-8000-00805f9b34fb`
  - Notify UUID: `0xFFF1` / `0000fff1-0000-1000-8000-00805f9b34fb`
  - ฝั่งรับต้อง compose notification หลายชิ้นให้เป็น JSON เต็ม
- **Wi-Fi AP** (ถ้าเปิด `ENABLE_WIFI`): SSID `SDG-LIVE`, `http://192.168.4.1/data`

## โครงสร้าง

```text
SUN_DIAG_GAUGE_C2_BLE/
├── c2_firmware/            <- target PlatformIO (src/00..06 + c2_firmware.ino)
│   ├── platformio.ini
│   ├── src/00_Config.h     <- version beta001, ขา, UUID
│   ├── src/06_GPS.h        <- GPS read + TinyGPSPlus (gpsSpeed, gpsSats, gpsRawBytes)
│   └── src/c2_firmware.ino <- main loop, BLE, Serial debug, WebServer
├── logs/                   <- บันทึกทดสอบ (ไม่ใช่เฟิร์มแวร์)
├── tools/                  <- สคริปต์ log_ble / log_sdg / web_gauge
├── web_full_ui/            <- หน้าเว็บเสริม (ไม่ใช่เฟิร์มแวร์ C2)
└── โค๊ดใช้เป็นต้นแบบห้ามแก้ไข/  <- โฟลเดอร์ต้นแบบ: ห้ามแก้ไข/ลบ
```

> ใน `c2_firmware/src/` มี 8 ไฟล์ (7 ไฟล์เดิม + `06_GPS.h` เพิ่ม) ครับ  
> พร้อมฟิลด์ `"gps"`, `"sats"` ใหม่ใน `05_Wireless_Telemetry.h` (TinyGPSPlus: gpsSpeed kph, gpsSats)

## Build / upload

รันจาก `/home/debian13/Desktop/SUN_DIAG_PROJECT/SUN_DIAG_GAUGE_C2_BLE`:

```bash
pio run -d c2_firmware
pio run -d c2_firmware -t upload --upload-port /dev/ttyUSB0
arduino-cli monitor -p /dev/ttyUSB0 -c baudrate=9600
```

## Troubleshooting Note

- **ทำไมไม่ `EspSoftwareSerial`?**
  - ESP32-C2 ใช้ RISC-V (40 MHz) และจังหวะ Interrupt ของ SoftwareSerial เพี้ยนมาก
  - ขณะรัน NimBLE + Wi-Fi พร้อมกัน เกิด Framing Error / ไม่ stable
  - แก้: ใช้ Hardware UART0 บนขา IO4 ผ่าน GPIO Matrix (SoftwareSerial ถูกลบจาก platformio.ini / lib_deps)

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
- **ห้ามแก้ไข** `c2_firmware/` และ `tools/` — ไฟล์เหล่านี้เป็น source ยืนยันแล้วครับ
