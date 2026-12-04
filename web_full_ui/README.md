# S-GAUGE Web BLE v0.1.0

เว็บแอปต้นแบบสำหรับรับ JSON จาก S-GAUGE ผ่าน Bluetooth Low Energy (BLE)

## ฟังก์ชัน
- Dashboard RPM/TPS/AFR/STFT/LTFT/INJ/IGN/BAT
- MAP Recorder 35 × 29 ตามแกน XDF
- Auto Record เมื่อ ECU=ON และ RPM >= 700
- หยุด Session เมื่อเครื่องดับต่อเนื่อง 3 วินาที
- Export MAP CSV และ RAW CSV
- Session History เก็บใน LocalStorage
- Demo Mode สำหรับทดสอบโดยไม่ต้องมีรถ
- PWA ใช้แบบเต็มหน้าจอได้

## สำคัญ
Bluetooth Classic SPP เดิมของ S-GAUGE ใช้กับ Web Bluetooth ไม่ได้โดยตรง ต้องเพิ่ม BLE Notify ใน ESP32 ตามตัวอย่าง `ESP32_BLE_BRIDGE.ino`

## วิธีเปิด
Web Bluetooth ต้องเปิดผ่าน HTTPS หรือ localhost

### GitHub Pages
1. อัปโหลดไฟล์ทั้งหมดขึ้น repository
2. Settings → Pages
3. Source เลือก GitHub Actions
4. Run workflow `Deploy S-GAUGE Web`
5. เปิด URL Pages ด้วย Chrome Android
6. กด “เชื่อมต่อ BLE”

### ทดสอบบนคอม
```bash
python3 -m http.server 8080
```
เปิด `http://localhost:8080`

## JSON
ส่งหนึ่งบรรทัดต่อแพ็กเก็ตและปิดท้ายด้วย `\n`

```json
{"seq":1,"rpm":1850,"tps":3.2,"afr":14.7,"stft":1.2,"ltft":-0.8,"inj":2.4,"ign":16.0,"bat":13.9,"ecu":"ON","model":"LEAD125"}
```

## UUID เริ่มต้น
- Service: `12345678-1234-1234-1234-1234567890ab`
- Notify characteristic: `abcdef01-1234-1234-1234-1234567890ab`
