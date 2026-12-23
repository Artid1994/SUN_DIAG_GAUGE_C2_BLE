#pragma once

#include <nvs_flash.h>
#include <esp_mac.h>
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_gatt.h"
#include "host/ble_hs_adv.h"
#include "host/ble_hs_mbuf.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "06_GPS.h"

static bool buildJson(char *o, size_t cap) {
  // notifyJson() passes a 384-byte buffer. Worst case is 377 chars + NUL
  // (31-byte model, 10-digit seq/fail/sats/epoch, large GPS speed), including
  // the "epoch_s" field, so 384 leaves 6 bytes spare. The snprintf() length
  // check below still rejects any future format change that would overrun.
  bool ok = live.connected && (millis() - live.last < 2000);
  int written = snprintf(o, cap,
    "{\"type\":\"live\",\"seq\":%lu,\"fail\":%lu,\"rpm\":%u,\"afr\":%.2f,\"ect\":%.1f,"
    "\"tps\":%.1f,\"tpsV\":%.2f,\"bat\":%.2f,\"ign\":%.1f,\"inj\":%.2f,"
    "\"stft\":%.1f,\"ltft\":%.1f,\"iat\":%.1f,\"map\":%.2f,\"o2\":%.2f,"
    "\"iacv\":%.1f,\"ectV\":%.2f,\"stft_ok\":%s,\"ltft_ok\":%s,"
    "\"ecu\":\"%s\",\"model\":\"%s\",\"gps\":%.1f,\"sats\":%u,\"epoch_s\":%lu}\n",
    (unsigned long)live.seq, (unsigned long)klineFailCount,
    ok ? live.rpm : 0, ok ? live.afr : 0,
    ok ? live.ect : 0, ok ? live.tps : 0, ok ? live.tpsV : 0,
    ok ? live.bat : 0, ok ? live.ign : 0, ok ? live.inj : 0,
    ok ? live.stft : 0, ok ? live.ltft : 0,
    ok ? live.iat : 0, ok ? live.map : 0, ok ? live.o2 : 0,
    ok ? live.iacv : 0, ok ? live.ectV : 0,
    ok && live.stftOk ? "true" : "false",
    ok && live.ltftOk ? "true" : "false", ok ? "ON" : "OFF", model,
    gpsSpeed, (unsigned int)gpsSats,
    (unsigned long)(gpsTimeValid ? gpsEpochS : 0u));
  if (written < 0 || (size_t)written >= cap) {
    if (cap) o[0] = 0;
    return false;
  }
  return true;
}

static bool bleReady = false;
static uint16_t bleRxValHandle = 0;

static char bleDeviceName[20];
static char wifiApName[20];

static void initBleNames() {
  uint8_t mac[6] = {0};
  if (esp_read_mac(mac, ESP_MAC_BT) != ESP_OK) {
    esp_read_mac(mac, ESP_MAC_BASE);
  }
  snprintf(bleDeviceName, sizeof(bleDeviceName), "SUN-DIAG-%02X%02X", mac[4], mac[5]);
  snprintf(wifiApName, sizeof(wifiApName), "SDG-LIVE-%02X%02X", mac[4], mac[5]);
  Serial.printf("[BLE] name=%s\n", bleDeviceName);
}

static volatile uint8_t sBleDtcCmd = 0;
static volatile bool sBleDtcNotifyPending = false;

static int bleAdvertise(void);
static int bleGapEvent(struct ble_gap_event *event, void *) {
  switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
      if (event->connect.status == 0) {
        bleConnHandle = event->connect.conn_handle;
        bleMtu = 23;      // รีเซ็ตเป็น 23 เสมอสำหรับ client ใหม่ (ป้องกันค่าค้างจาก client เก่า)
        bleSub = true;    // เปิดส่งทันทีเพื่อรองรับ client ที่ไม่ส่ง CCCD
        Serial.printf("[BLE] connected handle=%u mtu=%u\n", bleConnHandle, bleMtu);
      }
      break;
    case BLE_GAP_EVENT_DISCONNECT:
      Serial.printf("[BLE] disconnected reason=%d\n", event->disconnect.reason);
      bleConnHandle = 0xFFFF;
      bleSub = false;
      bleMtu = 23;
      bleAdvertise();
      break;
    case BLE_GAP_EVENT_SUBSCRIBE:
      if (event->subscribe.attr_handle == bleTxValHandle) {
        bleConnHandle = event->subscribe.conn_handle;
        bleSub = (event->subscribe.cur_notify != 0);
        Serial.printf("[BLE] subscribe notify=%d\n", bleSub ? 1 : 0);
      }
      break;
    case BLE_GAP_EVENT_MTU:
      bleMtu = event->mtu.value;
      Serial.printf("[BLE] mtu updated=%u\n", bleMtu);
      break;
    default:
      break;
  }
  return 0;
}

static int bleChrAccess(uint16_t, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *) {
  if (attr_handle == bleRxValHandle && ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
    if (ctxt->om) {
      uint8_t payload[32] = {0};
      uint16_t plen = OS_MBUF_PKTLEN(ctxt->om);
      if (plen > 31) plen = 31;
      os_mbuf_copydata(ctxt->om, 0, plen, payload);
      payload[plen] = 0;

      if (strstr((const char *)payload, "DTC_READ") != NULL) {
        sBleDtcCmd = 1;
        sBleDtcNotifyPending = true;
      } else if (strstr((const char *)payload, "DTC_CLEAR") != NULL) {
        sBleDtcCmd = 2;
        sBleDtcNotifyPending = true;
      }
    }
    return 0;
  }
  return 0;
}

static const ble_uuid16_t bleServiceUuid = BLE_UUID16_INIT(0xFFF0);
static const ble_uuid16_t bleTxUuid      = BLE_UUID16_INIT(0xFFF1);
static const ble_uuid16_t bleRxUuid      = BLE_UUID16_INIT(0xFFF2);

static const struct ble_gatt_svc_def bleServices[] = {
  {
    .type = BLE_GATT_SVC_TYPE_PRIMARY,
    .uuid = &bleServiceUuid.u,
    .characteristics = (struct ble_gatt_chr_def[]) {
      {
        .uuid = &bleTxUuid.u,
        .access_cb = bleChrAccess,
        .flags = BLE_GATT_CHR_F_NOTIFY,
        .val_handle = &bleTxValHandle,
      },
      {
        .uuid = &bleRxUuid.u,
        .access_cb = bleChrAccess,
        .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
        .val_handle = &bleRxValHandle,
      },
      { 0 }
    },
  },
  { 0 }
};

static int bleAdvertise(void) {
  if (!bleReady || bleConnHandle != 0xFFFF) return -1;

  uint8_t own_addr_type;
  int rc = ble_hs_id_infer_auto(0, &own_addr_type);
  if (rc != 0) return rc;

  struct ble_gap_ext_adv_params extParams = {0};
  extParams.connectable = 1;
  extParams.scannable = 1;
  extParams.legacy_pdu = 1;
  extParams.own_addr_type = own_addr_type;
  extParams.primary_phy = BLE_HCI_LE_PHY_1M;
  extParams.secondary_phy = BLE_HCI_LE_PHY_1M;
  extParams.itvl_min = 0x30;
  extParams.itvl_max = 0x60;
  rc = ble_gap_ext_adv_configure(0, &extParams, NULL, bleGapEvent, NULL);
  if (rc != 0) return rc;

  struct ble_hs_adv_fields fields = {0};
  fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
  fields.name = (uint8_t *)bleDeviceName;
  fields.name_len = (uint8_t)strlen(bleDeviceName);
  fields.name_is_complete = 1;
  os_mbuf *adv_mbuf = ble_hs_mbuf_from_flat(NULL, 0);
  if (!adv_mbuf) return BLE_HS_ENOMEM;
  rc = ble_hs_adv_set_fields_mbuf(&fields, adv_mbuf);
  if (rc != 0) { os_mbuf_free_chain(adv_mbuf); return rc; }
  rc = ble_gap_ext_adv_set_data(0, adv_mbuf);
  if (rc != 0) return rc;

  struct ble_hs_adv_fields rsp = {0};
  rsp.uuids16 = &bleServiceUuid;
  rsp.num_uuids16 = 1;
  rsp.uuids16_is_complete = 1;
  os_mbuf *rsp_mbuf = ble_hs_mbuf_from_flat(NULL, 0);
  if (!rsp_mbuf) return BLE_HS_ENOMEM;
  rc = ble_hs_adv_set_fields_mbuf(&rsp, rsp_mbuf);
  if (rc != 0) { os_mbuf_free_chain(rsp_mbuf); return rc; }
  rc = ble_gap_ext_adv_rsp_set_data(0, rsp_mbuf);
  if (rc != 0) return rc;

  return ble_gap_ext_adv_start(0, 0, 0);
}

static void bleOnSync() {
  bleReady = true;
  bleAdvertise();
}

static void bleOnReset(int) {
  bleReady = false;
}

static void initBle() {
  esp_err_t ret = nvs_flash_init();
  if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_flash_erase();
    nvs_flash_init();
  }

  ble_hs_cfg.sync_cb = bleOnSync;
  ble_hs_cfg.reset_cb = bleOnReset;
  nimble_port_init();
  ble_svc_gap_init();
  ble_svc_gatt_init();
  initBleNames();
  ble_svc_gap_device_name_set(bleDeviceName);
  ble_gatts_count_cfg(bleServices);
  ble_gatts_add_svcs(bleServices);
  nimble_port_freertos_init([](void *) { nimble_port_run(); });

#if DEBUG_BLE
  Serial.println("[BLE] native NimBLE GATT 0xFFF0 / 0xFFF1 + 0xFFF2");
#endif
}

static void notifyJson() {
  static uint32_t lastBleStatus = 0;
  static int lastAdvRc = 0;
  if (millis() - lastBleStatus >= 2000) {
    if (bleReady && !ble_gap_adv_active()) {
      lastAdvRc = bleAdvertise();
    }
    Serial.printf("[BLE] adv_rc=%d adv=%d conn=%u mtu=%u sub=%d\n",
                  lastAdvRc, ble_gap_adv_active(), bleConnHandle, bleMtu, bleSub ? 1 : 0);
    lastBleStatus = millis();
  }
  if (bleConnHandle != 0xFFFF && bleSub && bleTxValHandle != 0) {
    char b[384];
    // 378 = worst-case 377 chars + NUL; buildJson() enforces the same cap at
    // runtime, so a full JSON never exceeds this buffer or the 180-byte chunks.
    static_assert(sizeof(b) >= 378, "BLE live JSON buffer too small for epoch_s");
    if (!buildJson(b, sizeof(b))) return;
    size_t len = strlen(b);
    size_t chunk = (bleMtu > 3) ? (size_t)(bleMtu - 3) : 20;
    if (chunk > 180) chunk = 180;
    for (size_t i = 0; i < len; i += chunk) {
      size_t k = min(chunk, len - i);
      os_mbuf *om = ble_hs_mbuf_from_flat(b + i, k);
      if (!om) return;
      int rc = ble_gatts_notify_custom(bleConnHandle, bleTxValHandle, om);
      if (rc != 0) break;
      delay(4);
    }
  }
}

static bool bleJsonEscape(const char *in, char *out, size_t cap) {
  if (!in || !out || cap == 0) return false;
  size_t o = 0;
  for (size_t i = 0; in[i] != 0; i++) {
    unsigned char c = (unsigned char)in[i];
    size_t need = 1;
    if (c == '"' || c == '\\') need = 2;
    else if (c == '\b' || c == '\f' || c == '\n' || c == '\r' || c == '\t') need = 2;
    else if (c < 0x20) need = 6;

    if (o + need >= cap) {
      out[0] = 0;
      return false; /* Never emit a truncated/partial JSON string. */
    }

    if (need == 1) {
      out[o++] = (char)c;
    } else if (c == '"' || c == '\\') {
      out[o++] = '\\';
      out[o++] = (char)c;
    } else if (c == '\b') {
      out[o++] = '\\';
      out[o++] = 'b';
    } else if (c == '\f') {
      out[o++] = '\\';
      out[o++] = 'f';
    } else if (c == '\n') {
      out[o++] = '\\';
      out[o++] = 'n';
    } else if (c == '\r') {
      out[o++] = '\\';
      out[o++] = 'r';
    } else if (c == '\t') {
      out[o++] = '\\';
      out[o++] = 't';
    } else {
      o += snprintf(out + o, cap - o, "\\u%04x", c);
    }
  }
  out[o] = 0;
  return true;
}

static void notifyDtcJson() {
  if (bleConnHandle == 0xFFFF || !bleSub || bleTxValHandle == 0) return;

  char st_esc[64];
  if (!bleJsonEscape(dtc.status, st_esc, sizeof(st_esc))) return;

  char b[1024];

  // Reserve the header with the maximum possible cnt (12) so its length is
  // known before deciding how many entries fit. It is rewritten below with
  // the ACTUAL number of entries written into "c":[...] so "cnt" never lies.
  int off = snprintf(b, sizeof(b),
    "{\"dtc\":1,\"busy\":%d,\"ok\":%d,\"used\":%d,\"cur\":%u,\"pas\":%u,\"cnt\":%u,\"st\":\"%s\",\"c\":[",
    dtc.busy ? 1 : 0,
    (dtc.readOk || dtc.clearOk) ? 1 : 0,
    dtc.clearUsedThisIgnition ? 1 : 0,
    (unsigned int)dtc.current,
    (unsigned int)dtc.past,
    12,
    st_esc);
  if (off < 0 || off >= (int)sizeof(b)) {
    b[0] = 0;
    return;
  }

  const size_t reserved = (size_t)off;
  const size_t budget = sizeof(b) - reserved - 3; /* "]" "}" "\0" */

  /* Pass 1: count how many of the 12 slots actually fit in the budget. */
  int lines_added = 0;
  size_t arr_len = 0;
  for (int i = 0; i < 12 && i < dtc.count; i++) {
    char line_esc[160];
    if (!bleJsonEscape(dtc.lines[i], line_esc, sizeof(line_esc))) break;
    size_t need = (lines_added > 0 ? 1 : 0) + 2 + strlen(line_esc);
    if (arr_len + need + 1 > budget) break;
    arr_len += need;
    lines_added++;
  }

  /* Pass 2: rewrite the header with the real count, then emit exactly those lines. */
  off = snprintf(b, sizeof(b),
    "{\"dtc\":1,\"busy\":%d,\"ok\":%d,\"used\":%d,\"cur\":%u,\"pas\":%u,\"cnt\":%u,\"st\":\"%s\",\"c\":[",
    dtc.busy ? 1 : 0,
    (dtc.readOk || dtc.clearOk) ? 1 : 0,
    dtc.clearUsedThisIgnition ? 1 : 0,
    (unsigned int)dtc.current,
    (unsigned int)dtc.past,
    (unsigned int)lines_added,
    st_esc);
  if (off < 0 || off >= (int)sizeof(b)) {
    b[0] = 0;
    return;
  }

  for (int i = 0; i < lines_added; i++) {
    char line_esc[160];
    if (!bleJsonEscape(dtc.lines[i], line_esc, sizeof(line_esc))) break;
    int needed = snprintf(b + off, sizeof(b) - (size_t)off - 1, "%s\"%s\"", i > 0 ? "," : "", line_esc);
    if (needed < 0 || (size_t)needed >= sizeof(b) - (size_t)off - 1) break;
    off += needed;
  }

  /* "]}" + newline + NUL needs 4 bytes; never write past b[1024). */
  if ((int)sizeof(b) - off < 4) { b[0] = 0; return; }
  b[off++] = ']';
  b[off++] = '}';
  b[off++] = '\n';
  b[off] = 0;

  size_t len = (size_t)off;

  size_t chunk = (bleMtu > 3) ? (size_t)(bleMtu - 3) : 20;
  if (chunk > 180) chunk = 180;
  for (size_t i = 0; i < len; i += chunk) {
    size_t k = min(chunk, len - i);
    os_mbuf *om = ble_hs_mbuf_from_flat(b + i, k);
    if (!om) return;
    int rc = ble_gatts_notify_custom(bleConnHandle, bleTxValHandle, om);
    if (rc != 0) break;
    delay(4);
  }
}

static void bleProcessDtcQueue() {
  if (sBleDtcCmd != 0) {
    uint8_t cmd = sBleDtcCmd;
    sBleDtcCmd = 0;
    sBleDtcNotifyPending = false;
    dtc.busy = true;
    strncpy(dtc.status, cmd == 1 ? "READING DTC..." : "CLEARING DTC...",
            sizeof(dtc.status) - 1);
    dtc.status[sizeof(dtc.status) - 1] = 0;
    notifyDtcJson();
    if (cmd == 1) {
      dtcRead();
    } else if (cmd == 2) {
      dtcClearCmd();
    }
    dtc.busy = false;
    notifyDtcJson();
  }
}

static void initWeb() {
#if !ENABLE_WIFI
  return;
#else
  WiFi.mode(WIFI_AP);
  WiFi.softAP(wifiApName);
  web.begin();
#endif
}