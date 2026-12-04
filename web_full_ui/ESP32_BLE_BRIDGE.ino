/* S-GAUGE BLE Bridge - เพิ่มเฉพาะช่องทางส่ง JSON ห้ามแก้ K-Line/Decode เดิม */
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>

static const char* SG_BLE_DEVICE_NAME="S-GAUGE-SUN-BLE";
static const char* SG_BLE_SERVICE_UUID="12345678-1234-1234-1234-1234567890ab";
static const char* SG_BLE_NOTIFY_UUID="abcdef01-1234-1234-1234-1234567890ab";
BLECharacteristic* sgBleNotify=nullptr; bool sgBleClientConnected=false;

class SGBleServerCallbacks: public BLEServerCallbacks {
  void onConnect(BLEServer*) override { sgBleClientConnected=true; }
  void onDisconnect(BLEServer* server) override {
    sgBleClientConnected=false; delay(200); server->getAdvertising()->start();
  }
};

void sgBleBegin(){
  BLEDevice::init(SG_BLE_DEVICE_NAME);
  BLEServer* server=BLEDevice::createServer();
  server->setCallbacks(new SGBleServerCallbacks());
  BLEService* service=server->createService(SG_BLE_SERVICE_UUID);
  sgBleNotify=service->createCharacteristic(SG_BLE_NOTIFY_UUID,BLECharacteristic::PROPERTY_NOTIFY);
  sgBleNotify->addDescriptor(new BLE2902()); service->start();
  BLEAdvertising* advertising=BLEDevice::getAdvertising();
  advertising->addServiceUUID(SG_BLE_SERVICE_UUID); advertising->setScanResponse(true); advertising->start();
}

void sgBleSendJson(uint32_t seq,int rpm,float tps,float afr,float stft,float ltft,
                   float injectionMs,float ignitionDeg,float battery,bool ecuOn,const char* model){
  if(!sgBleClientConnected||sgBleNotify==nullptr)return;
  char json[280];
  int len=snprintf(json,sizeof(json),
    "{\"seq\":%lu,\"rpm\":%d,\"tps\":%.2f,\"afr\":%.2f,\"stft\":%.2f,"
    "\"ltft\":%.2f,\"inj\":%.3f,\"ign\":%.2f,\"bat\":%.2f,\"ecu\":\"%s\",\"model\":\"%s\"}\n",
    (unsigned long)seq,rpm,tps,afr,stft,ltft,injectionMs,ignitionDeg,battery,ecuOn?"ON":"OFF",model);
  if(len<=0)return;
  const size_t chunkSize=180;
  for(size_t offset=0;offset<(size_t)len;offset+=chunkSize){
    size_t n=min(chunkSize,(size_t)len-offset);
    sgBleNotify->setValue((uint8_t*)json+offset,n); sgBleNotify->notify(); delay(4);
  }
}

/* ตัวอย่าง:
void setup(){ sgBleBegin(); }
void loop(){
  static uint32_t seq=0;
  sgBleSendJson(++seq,liveRpm,liveTps,liveAfr,liveStft,liveLtft,
    liveInjectionMs,liveIgnitionDeg,liveBattery,ecuConnected,detectedModel);
  delay(100);
}
*/
