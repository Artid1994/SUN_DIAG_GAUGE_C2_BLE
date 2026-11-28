// SUN DIAG GAUGE C2 - Complete reference-based read-only telemetry
// Protected reference headers are not modified; formulas/tables are embedded from them.
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <WiFi.h>
#include <WebServer.h>
#include <string.h>
#include <math.h>
#define FW_VERSION "v1.0.0-c2"
#define FW_BUILD __DATE__ " " __TIME__

static constexpr int KLINE_RX_PIN=6, KLINE_TX_PIN=7;
static constexpr uint32_t KLINE_BAUD=10400, USB_BAUD=115200;
static constexpr char BLE_SERVICE_UUID[]="FFF0";
static constexpr char BLE_CHAR_TX_UUID[]="FFF1";
static const uint8_t WAKE[]={0xFE,0x04,0x72,0x8C};
static const uint8_t AN[]={0x2C,0x41,0x4E,0x23};
static const uint8_t TN[]={0x2C,0x54,0x4E,0x23};
static const uint8_t SESSION[]={0x72,0x05,0x00,0xF0,0x99};
static const uint8_t ECU_ID[]={0x72,0x07,0x72,0x00,0x00,0x05,0x10};
static const uint8_t T17[]={0x72,0x05,0x71,0x17,0x01};
static const uint8_t T20[]={0x72,0x05,0x71,0x20,0xF8};
static const uint8_t T11[]={0x72,0x05,0x71,0x11,0x07};

struct EcuMap { const char *id; const char *model; uint8_t group; bool allowed; bool ambiguous; };
static const EcuMap ECU_MAP[] = {
 {"0104780D01","LEAD125",1,1,0},{"0105950D01","LEAD125",1,1,0},{"01052A0D01","GIORNO+125",1,1,0},
 {"0101990D01","PCX150",2,1,0},{"0102180D01","PCX150",2,1,0},{"0102990D01","PCX150",2,1,0},
 {"0903CF0D01","PCX160 e:HEV",2,1,0},{"0103CF0D01","PCX160",2,1,0},{"0103D00D01","PCX160",2,1,0},{"0105040D01","PCX160",2,1,0},{"0105050D01","PCX160",2,1,0},{"0105B40D01","PCX160",2,1,0},{"0105B30D01","PCX160",2,1,0},{"01046D0D01","CLICK160",2,1,0},
 {"0100B20D01","WAVE110i",3,1,0},{"0100CE0D02","WAVE110i",3,1,0},{"0101610D01","WAVE110i",3,1,0},{"0102B90D01","WAVE110i",3,1,0},{"01034C0D01","WAVE110i",3,1,0},{"01040F0D01","WAVE110i",3,1,0},{"0105550D01","WAVE110i",3,1,0},
 {"01033E0D01","WAVE125i",3,1,0},{"01034F0D01","WAVE125i",3,1,0},{"0102580D01","WAVE125i",3,1,0},{"0101B30D01","WAVE125i",3,1,0},{"01047B0D01","WAVE125i",3,1,0},
 {"0101BA0D01","DREAM110",3,1,0},{"0102B50D01","DREAM CUB110",3,1,0},{"0103FA0D01","SUPER CUB110",3,1,0},{"0105260D01","SUPER CUB110",3,1,0},{"01010E0D01","AMBIGUOUS WAVE/CUB",3,0,1},{"0101880D01","WAVE110i",3,1,0}
};
static constexpr uint8_t ECU_MAP_N=sizeof(ECU_MAP)/sizeof(ECU_MAP[0]);

struct Live { uint32_t seq=0; uint32_t last=0; uint16_t rpm=0; float afr=0,ect=0,tps=0,bat=0,ign=0,inj=0,stft=0,ltft=0; bool stftOk=false,ltftOk=false,connected=false; };
struct Dtc { char lines[12][72]{}; uint8_t count=0,current=0,past=0; bool readOk=false,clearOk=false,busy=false; char status[48]="READY"; };
HardwareSerial KLINE(1); WebServer web(80); Live live; Dtc dtc;
NimBLECharacteristic *bleTx=nullptr; volatile bool bleSub=false; volatile uint16_t bleMtu=23; uint32_t lastPoll=0,lastBle=0; uint8_t group=0; char ecuId[16]="UNKNOWN", model[32]="ECU ไม่รองรับ";

static uint8_t checksum(const uint8_t *p,uint8_t n){ uint16_t s=0; for(uint8_t i=0;i<n;i++)s+=p[i]; return (uint8_t)(0x100-(s&255)); }
static bool sumOk(const uint8_t *p,uint8_t n){ uint8_t s=0;for(uint8_t i=0;i<n;i++)s+=p[i];return s==0; }
static void hex5(char *o,const uint8_t *p){for(uint8_t i=0;i<5;i++)snprintf(o+i*2,3,"%02X",p[i]);o[10]=0;}
static void flush(){while(KLINE.available())KLINE.read();}
static bool readBytes(uint8_t *p,uint8_t n,uint32_t ms){uint8_t k=0;uint32_t t=millis();while(k<n&&(millis()-t)<ms){while(KLINE.available()&&k<n)p[k++]=KLINE.read();delay(1);}return k==n;}

// tx includes the echoed command; reply is marker/length/payload/checksum, checksum retained.
static bool sendFrame(const uint8_t *tx,uint8_t txN,uint8_t *reply,uint8_t cap,uint8_t &n,uint32_t timeout=300){
  n=0; flush(); KLINE.write(tx,txN); KLINE.flush();
  uint8_t echo[8]; if(txN>sizeof(echo)||!readBytes(echo,txN,80)||memcmp(echo,tx,txN)) return false;
  if(!readBytes(reply,2,timeout)||reply[0]!=0x02||reply[1]<4||reply[1]>cap)return false;
  n=reply[1]; if(!readBytes(reply+2,n-2,100)||!sumOk(reply,n))return false; return true;
}
static void klineBegin(){KLINE.end();pinMode(KLINE_TX_PIN,OUTPUT);digitalWrite(KLINE_TX_PIN,HIGH);pinMode(KLINE_RX_PIN,INPUT_PULLUP);KLINE.begin(KLINE_BAUD,SERIAL_8N1,KLINE_RX_PIN,KLINE_TX_PIN);delay(10);}
static void sendNoReply(const uint8_t *tx,uint8_t n){flush();KLINE.write(tx,n);KLINE.flush();delay(100);}
static bool wakeConnect(){
  KLINE.end();pinMode(KLINE_TX_PIN,OUTPUT);digitalWrite(KLINE_TX_PIN,HIGH);digitalWrite(KLINE_TX_PIN,LOW);delay(70);digitalWrite(KLINE_TX_PIN,HIGH);delay(130);klineBegin();
  sendNoReply(WAKE,sizeof(WAKE));
  sendNoReply(AN,sizeof(AN));
  sendNoReply(TN,sizeof(TN));
  return true;
}
static bool session(){uint8_t r[32],n;return sendFrame(SESSION,sizeof(SESSION),r,sizeof(r),n,300);}
static bool detect(){
  uint8_t r[64],n=0; if(!sendFrame(ECU_ID,sizeof(ECU_ID),r,sizeof(r),n,500))return false;
  // The command echo is consumed above; scan every valid five-byte window in reply.
  for(uint8_t off=0;off+5<=n-1;off++){char id[16];hex5(id,r+off);for(uint8_t i=0;i<ECU_MAP_N;i++)if(!strcmp(id,ECU_MAP[i].id)){strcpy(ecuId,id);strncpy(model,ECU_MAP[i].model,sizeof(model)-1);model[sizeof(model)-1]=0;group=ECU_MAP[i].ambiguous?0:ECU_MAP[i].group;return group!=0;}}
  strcpy(ecuId,"UNKNOWN");strcpy(model,"ECU ไม่รองรับ");group=0;return false;
}
static float trim(uint8_t x){return (((float)x/128.0f)*0.998f-1.0f)*100.0f;}
static float trimP(uint8_t x){return ((float)x/128.258f-1.0f)*100.0f;}
static float pcxAfr(float x){static const float ix[]={0,.020,.028,.042,.098,.351,.6925,.800,.870,.936,1.014},oy[]={20,18.7,18,17,16.1,15,14,13,12,11,10};if(x<=ix[0])return oy[0];for(uint8_t i=1;i<11;i++)if(x<=ix[i])return oy[i-1]+(oy[i]-oy[i-1])*(x-ix[i-1])/(ix[i]-ix[i-1]);return 10;}
static bool readTable(const uint8_t *cmd,uint8_t cmdN,uint8_t *r,uint8_t &n){return sendFrame(cmd,cmdN,r,64,n,400);}
static bool decode(){
  uint8_t main[64],aux[64],nm=0,na=0; const uint8_t *mc=(group==2)?T11:T17; const uint8_t ml=(group==2)?sizeof(T11):sizeof(T17);
  if(!readTable(mc,ml,main,nm))return false; if(!readTable(T20,sizeof(T20),aux,na))return false;
  if(group==2){
    live.rpm=((uint16_t)main[9]<<8)|main[10];live.tps=constrain(main[12]/2.0f,0.0f,100.0f);live.ect=main[14]-40;live.bat=main[21]/10.0f;live.inj=(((uint16_t)main[23]<<8)|main[24])/250.0f;live.ign=(main[25]-128)/2.0f;live.afr=pcxAfr((aux[9]/753.747f)*14.7f);live.stft=trimP(aux[10]);
  } else {
    live.rpm=((uint16_t)main[4]<<8)|main[5];live.tps=constrain(main[7]*.5f,0.0f,100.0f);live.ect=(group==1?main[13]:main[11])-40;live.bat=main[14]/10.0f;live.inj=(((uint16_t)main[15]<<8)|main[16])/250.0f;live.ign=main[17]/2.0f-64.0f;live.afr=(group==3)?0.0f:20.0f-aux[4]*.17857f;live.stft=trim(aux[5]);live.ltft=trim(main[18]);
  }
  live.stftOk=true;live.ltftOk=(group!=2);live.connected=true;live.last=millis();live.seq++;
  return true;
}
static bool ensure(){if(group)return true;if(!wakeConnect())return false;session();return detect();}

static void buildJson(char *o,size_t cap){bool ok=live.connected&&(millis()-live.last<2000);snprintf(o,cap,"{\"type\":\"live\",\"seq\":%lu,\"rpm\":%u,\"afr\":%.2f,\"ect\":%.1f,\"tps\":%.1f,\"bat\":%.2f,\"ign\":%.1f,\"inj\":%.2f,\"stft\":%.1f,\"ltft\":%.1f,\"stft_ok\":%s,\"ltft_ok\":%s,\"ecu\":\"%s\",\"model\":\"%s\"}",(unsigned long)live.seq,ok?live.rpm:0,ok?live.afr:0,ok?live.ect:0,ok?live.tps:0,ok?live.bat:0,ok?live.ign:0,ok?live.inj:0,ok?live.stft:0,ok?live.ltft:0,ok&&live.stftOk?"true":"false",ok&&live.ltftOk?"true":"false",ok?"ON":"OFF",model);}
static void notifyJson(){
  if(!bleTx||!bleSub)return;
  char b[320]; buildJson(b,sizeof(b));
  size_t len=strlen(b), chunk=(bleMtu>3)?(size_t)(bleMtu-3):20;
  for(size_t i=0;i<len;i+=chunk){size_t k=min(chunk,len-i);bleTx->setValue((uint8_t*)b+i,k);bleTx->notify();delay(4);}
}

static void dtcClear(){dtc.count=dtc.current=dtc.past=0;for(auto &x:dtc.lines)x[0]=0;}
static bool dtcReadGroup(uint8_t svc,bool cur){bool got=false;for(uint8_t pg=1;pg<=0x0B;pg++){uint8_t c[5]={0x72,0x05,svc,pg,0};c[4]=checksum(c,4);uint8_t r[64],n=0;if(!sendFrame(c,5,r,sizeof(r),n,500))continue;got=true;for(uint8_t p=5;p+1<n-1&&p<=9;p+=2){uint8_t a=r[p],b=r[p+1];if((a==0&&b==0)||(a==255&&b==255))continue;bool dup=false;for(uint8_t i=0;i<dtc.count;i++){char q[16];snprintf(q,sizeof(q),"%c %02u-%02u",cur?'C':'P',a,b);if(!strncmp(dtc.lines[i],q,7))dup=true;}if(!dup&&dtc.count<12){snprintf(dtc.lines[dtc.count++],72,"%c %02u-%02u UNKNOWN DTC",cur?'C':'P',a,b);if(cur)dtc.current++;else dtc.past++;}}if(n>2&&r[2]==0)break;}return got;}
static void dtcRead(){if(live.rpm>0){strcpy(dtc.status,"READ LOCK: ENGINE RUNNING");return;}dtc.busy=true;dtcClear();if(!ensure()){strcpy(dtc.status,"READ FAILED: ECU OFF");dtc.busy=false;return;}bool a=dtcReadGroup(0x74,true),b=dtcReadGroup(0x73,false);dtc.readOk=a||b;snprintf(dtc.status,sizeof(dtc.status),dtc.readOk?"CURRENT:%u PAST:%u":"READ FAILED",dtc.current,dtc.past);dtc.busy=false;}
static void dtcClearCmd(){if(live.rpm>0){strcpy(dtc.status,"CLEAR LOCK: RPM!=0");return;}if(live.bat<11.5f){strcpy(dtc.status,"CLEAR LOCK: BAT<11.5V");return;}if(!dtc.readOk){strcpy(dtc.status,"CLEAR LOCK: READ FIRST");return;}uint8_t c[5]={0x72,0x05,0x60,0x03,0};c[4]=checksum(c,4);uint8_t r[32],n=0;dtc.clearOk=sendFrame(c,5,r,sizeof(r),n,500);strcpy(dtc.status,dtc.clearOk?"CLEAR SENT":"CLEAR FAILED");}

class SC:public NimBLEServerCallbacks{
  void onConnect(NimBLEServer*,NimBLEConnInfo&)override{bleSub=false;bleMtu=23;}
  void onDisconnect(NimBLEServer*,NimBLEConnInfo&,int)override{bleSub=false;bleMtu=23;NimBLEDevice::startAdvertising();}
  void onMTUChange(uint16_t mtu,NimBLEConnInfo&)override{bleMtu=mtu;}
} sc;
class CC:public NimBLECharacteristicCallbacks{void onSubscribe(NimBLECharacteristic*,NimBLEConnInfo&,uint16_t v)override{bleSub=(v&1)!=0;}} cc;
static void initBle(){NimBLEDevice::init("SUN-DIAG-C2-BLE");delay(250);NimBLEServer*s=NimBLEDevice::createServer();s->setCallbacks(&sc);NimBLEService*v=s->createService(BLE_SERVICE_UUID);bleTx=v->createCharacteristic(BLE_CHAR_TX_UUID,NIMBLE_PROPERTY::NOTIFY);bleTx->setCallbacks(&cc);NimBLEAdvertising*a=NimBLEDevice::getAdvertising();a->setName("SUN-DIAG-C2-BLE");a->addServiceUUID(v->getUUID());a->enableScanResponse(true);a->start();Serial.println("[BLE] advertising SUN-DIAG-C2-BLE (0xFFF0 / 0xFFF1)");}

static const char PAGE[] PROGMEM=R"HTML(<!doctype html><meta name=viewport content="width=device-width"><title>SDG-LIVE</title><style>body{font:16px Arial;background:#111;color:#eee;margin:20px}.v{font-size:1.5em;color:#6ee}button{padding:10px;margin:4px}.fw{color:#8cc;font-size:.9em}</style><h1>SDG-LIVE</h1><div class=fw>FW: v1.0.0-c2</div><pre id=d>loading</pre><button onclick="fetch('/dtc/read').then(x=>x.json()).then(show)">Read DTC</button><button onclick="fetch('/dtc/clear').then(x=>x.json()).then(show)">Clear DTC</button><pre id=t></pre><script>function show(x){t.textContent=JSON.stringify(x,null,2)}async function u(){try{d.textContent=JSON.stringify(await(await fetch('/data')).json(),null,2)}catch(e){d.textContent=e}}setInterval(u,500);u()</script>)HTML";
static void webPage(){web.send_P(200,"text/html",PAGE);}static void data(){char b[400];buildJson(b,sizeof(b));web.sendHeader("Cache-Control","no-store");web.send(200,"application/json",b);}static void dtcJson(){String x="{\"status\":\""+String(dtc.status)+"\",\"current\":"+String(dtc.current)+",\"past\":"+String(dtc.past)+",\"codes\":[";for(uint8_t i=0;i<dtc.count;i++){if(i)x+=",";x+="\""+String(dtc.lines[i])+"\"";}x+="]}";web.send(200,"application/json",x);}static void initWeb(){WiFi.mode(WIFI_AP);WiFi.softAP("SDG-LIVE");web.on("/",webPage);web.on("/data",data);web.on("/dtc/read",[]{dtcRead();dtcJson();});web.on("/dtc/clear",[]{dtcClearCmd();dtcJson();});web.begin();Serial.print("[WiFi] AP SDG-LIVE http://");Serial.println(WiFi.softAPIP());}
void setup(){Serial.begin(USB_BAUD);delay(200);Serial.print("[FW] ");Serial.print(FW_VERSION);Serial.print(" build ");Serial.println(FW_BUILD);Serial.println("SUN DIAG GAUGE C2 - COMPLETE");klineBegin();initBle();initWeb();}
void loop(){
  web.handleClient();
  static uint8_t failCount=0;
  if(millis()-lastPoll>=500){
    lastPoll=millis();
    if(ensure()){
      if(decode())failCount=0;
      else if(++failCount>=3){group=0;live.connected=false;failCount=0;Serial.println("[K-LINE] decode failed 3x; re-wake on next poll");}
    } else live.connected=false;
  }
  if(millis()-lastBle>=500){lastBle=millis();notifyJson();}
  static uint32_t ls=0;
  if(millis()-ls>=1000){ls=millis();Serial.printf("[SDG] model=%s id=%s rpm=%u ect=%.1f tps=%.1f bat=%.2f afr=%.2f\n",model,ecuId,live.rpm,live.ect,live.tps,live.bat,live.afr);}
  delay(2);
}
