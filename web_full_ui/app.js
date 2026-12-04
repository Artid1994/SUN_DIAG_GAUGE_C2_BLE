const RPM_AXIS=[1000,1200,1400,1500,1600,1700,1800,2000,2250,2500,3000,3500,3750,4000,4250,4500,4750,5000,5250,5500,5750,6000,6250,6500,6750,7000,7250,7500,7750,8000,8250,8500,9000,9500,9850];
const TPS_AXIS=[0,0.4,0.6,1,1.5,2,3,4,5,6,7,8,10,12,14,16,18,20,25,30,34.9,40,45,50,54.9,59.9,65,71,72.5];
const state={device:null,characteristic:null,connected:false,demoTimer:null,rxBuffer:"",lastPacketAt:0,packetCount:0,current:{seq:0,rpm:0,tps:0,afr:null,stft:null,ltft:null,inj:null,ign:null,bat:null,ecu:"OFF",model:"UNKNOWN"},map:createMap(),raw:[],recording:false,autoRecord:true,session:null,lastRecordAt:0,engineOffSince:0,activeCell:[-1,-1],settings:{serviceUuid:"0000fff0-0000-1000-8000-00805f9b34fb",notifyUuid:"0000fff1-0000-1000-8000-00805f9b34fb",deviceName:"SUN-DIAG-C2-BLE",startRpm:700,stopDelay:3000,recordInterval:150}};
function createMap(){return RPM_AXIS.map(()=>TPS_AXIS.map(()=>({count:0,afr:0,stft:0,ltft:0,inj:0,ign:0})))}
function $(id){return document.getElementById(id)}function toast(m){const e=$("toast");e.textContent=m;e.classList.add("show");setTimeout(()=>e.classList.remove("show"),1800)}function fmt(v,n=1){return Number.isFinite(Number(v))?Number(v).toFixed(n):"--"}
function loadSettings(){try{Object.assign(state.settings,JSON.parse(localStorage.getItem("sgaugeWebSettings")||"{}"))}catch{};["serviceUuid","notifyUuid","deviceName","startRpm","stopDelay","recordInterval"].forEach(k=>$(k).value=state.settings[k])}
function saveSettings(){state.settings={serviceUuid:$("serviceUuid").value.trim(),notifyUuid:$("notifyUuid").value.trim(),deviceName:$("deviceName").value.trim(),startRpm:Number($("startRpm").value||700),stopDelay:Number($("stopDelay").value||3000),recordInterval:Number($("recordInterval").value||150)};localStorage.setItem("sgaugeWebSettings",JSON.stringify(state.settings));toast("บันทึกตั้งค่าแล้ว")}
async function connectBle(){
  // ย้ายมาใช้ Python Backend (fetch /data + SSE /stream) เป็นตัวขนส่งข้อมูล
  // เพื่อไม่ให้ Linux แสดงแจ้งเตือน "เบราว์เซอร์นี้ไม่รองรับ Web Bluetooth"
  state.connected=false;
  state.serverConnected=false;
  state.rxBuffer="";
  updateStatus();
  await connectServerStream();
  if(!state.lastPacketAt){
    try{const r=await fetch("/data",{cache:"no-store"});
      if(r.ok){const p=await r.json();
        if(p&&Object.keys(p).length)applyPacket(p);
      }
    }catch(e){}
  }
  if(state.lastPacketAt){
    state.connected=true;
    updateStatus();
  }else{
    const pump=setInterval(()=>{
      if(state.lastPacketAt){
        clearInterval(pump);
        state.connected=true;
        updateButtonText();
        updateStatus();
      }else{
        updateButtonText();
        updateStatus();
      }
    },1000);
    setTimeout(()=>clearInterval(pump),30000);
  }
}
function disconnectBle(){stopDemo();state.connected=false;state.serverConnected=false;if(state.eventSource){try{state.eventSource.close();}catch(e){}state.eventSource=null;}updateStatus();toast("ตัดการเชื่อมต่อ Python BLE แล้ว")}
function onBleData(e){/* Web Bluetooth สำรอง — ปัจจุบันไม่ได้ใช้งาน  (คั่วข้อมูลจาก Python Backend ผ่าน SSE) */}
function connectServerStream(){if(!window.EventSource)return;if(state.eventSource){try{state.eventSource.close();}catch(e){}state.eventSource=null;}const source=new EventSource("/stream");state.eventSource=source;source.onopen=()=>{state.serverConnected=true;updateStatus()};source.onmessage=e=>{try{const packet=JSON.parse(e.data);applyPacket(packet)}catch(err){console.warn("Invalid /stream packet",err)}};source.onerror=()=>{state.serverConnected=false;updateStatus()};fetch("/data",{cache:"no-store"}).then(r=>r.ok?r.json():{}).then(p=>{if(p&&Object.keys(p).length)applyPacket(p)}).catch(()=>{})}
function consumeJsonBuffer(){let i;while((i=state.rxBuffer.indexOf("\n"))>=0){const line=state.rxBuffer.slice(0,i).trim();state.rxBuffer=state.rxBuffer.slice(i+1);if(line)try{applyPacket(JSON.parse(line))}catch{const m=line.length>120?line.slice(0,120)+"…":line;toast("ข้อมูล BLE ไม่ถูกต้อง: "+m)}}}
function num(v){if(v===null||v===undefined||v==="")return null;const n=Number(v);return Number.isFinite(n)?n:null}
function applyPacket(o){const c=state.current;c.seq=Number(o.seq??c.seq??0);c.rpm=Number(o.rpm??0);c.tps=Number(o.tps??0);c.afr=num(o.afr);c.stft=num(o.stft);c.ltft=num(o.ltft);c.inj=num(o.inj??o.injection_ms);c.ign=num(o.ign??o.ignition_deg);c.bat=num(o.bat??o.battery);c.ecu=String(o.ecu??"OFF").toUpperCase();c.model=String(o.model??"UNKNOWN");state.lastPacketAt=Date.now();state.packetCount++;updateDashboard();recorderTick()}
function updateDashboard(){const c=state.current;$("rpmValue").textContent=Math.round(c.rpm);$("rpmFill").style.width=`${Math.min(100,Math.max(0,c.rpm/10000*100))}%`;$("tpsValue").textContent=fmt(c.tps,1);$("afrValue").textContent=fmt(c.afr,2);$("stftValue").textContent=fmt(c.stft,1);$("ltftValue").textContent=fmt(c.ltft,1);$("injValue").textContent=fmt(c.inj,2);$("ignValue").textContent=fmt(c.ign,1);$("batValue").textContent=fmt(c.bat,2);$("modelValue").textContent=c.model;$("seqValue").textContent=c.seq;$("packetValue").textContent=state.packetCount;updateStatus()}
function updateStatus(){const online=state.connected||state.serverConnected;const dataReceived=state.lastPacketAt>0;const active=online||dataReceived;$("bleStatus").textContent=active?"PYTHON STREAM":"กำลังรอสัญญาณ BLE...";$("bleStatus").className="pill "+(active?"on":"off");const on=state.current.ecu==="ON";$("ecuStatus").textContent=on?"ECU ON":"ECU OFF";$("ecuStatus").className="pill "+(on?"on":"off");$("recordStatus").textContent=state.recording?"RECORDING":"REC OFF";$("recordStatus").className="pill "+(state.recording?"recording":"off");$("manualRecordBtn").textContent=state.recording?"Stop":"Start";updateButtonText()}
function updateButtonText(){if($("connectBtn"))document.getElementById("connectBtn").textContent=state.connected?"เชื่อมต่อ Python BLE แล้ว":"กำลังรอสัญญาณ BLE..."}
function recorderTick(){const now=Date.now(),c=state.current,rpmValid=Number.isFinite(c.rpm)&&c.rpm>=0;running=c.ecu==="ON"&&rpmValid&&c.rpm>=state.settings.startRpm;if(state.autoRecord&&running&&!state.recording)startSession();if(state.recording&&running){state.engineOffSince=0;if(now-state.lastRecordAt>=state.settings.recordInterval){recordSample();state.lastRecordAt=now}}else if(state.recording&&!running){if(!state.engineOffSince)state.engineOffSince=now;if(now-state.engineOffSince>=state.settings.stopDelay)stopSession(true)}}
function startSession(){if(state.recording)return;state.recording=true;state.engineOffSince=0;state.session={id:new Date().toISOString().replace(/[:.]/g,"-"),startedAt:new Date().toISOString(),endedAt:null,model:state.current.model,samples:0};$("sessionName").textContent=state.session.id;updateStatus()}
function stopSession(save=true){if(!state.recording)return;state.recording=false;if(state.session){state.session.endedAt=new Date().toISOString();state.session.samples=state.raw.length;if(save)saveCurrentSession()}updateStatus()}
function nearest(a,v){let b=0,d=Infinity;a.forEach((x,i)=>{const q=Math.abs(x-v);if(q<d){d=q;b=i}});return b}
function recordSample(){const c=state.current;if(![c.rpm,c.tps].every(Number.isFinite))return;const ri=nearest(RPM_AXIS,c.rpm),ti=nearest(TPS_AXIS,c.tps),cell=state.map[ri][ti];cell.count++;["afr","stft","ltft","inj","ign"].forEach(k=>{if(Number.isFinite(c[k]))cell[k]+=c[k]});state.raw.push({time:new Date().toISOString(),seq:c.seq,rpm:c.rpm,tps:c.tps,afr:c.afr,stft:c.stft,ltft:c.ltft,inj:c.inj,ign:c.ign,bat:c.bat,ecu:c.ecu,model:c.model});state.activeCell=[ri,ti];renderMap();updateMapSummary()}
function avg(c,k){return c.count?c[k]/c.count:null}function color(metric,v){if(!Number.isFinite(v))return"";if(metric==="afr"){if(v<10||v>15)return"rgba(255,92,112,.45)";if(v<12||v>14.9)return"rgba(255,191,71,.38)";return"rgba(50,213,131,.30)"}if(metric==="stft"||metric==="ltft"){const a=Math.abs(v);if(a>15)return"rgba(255,92,112,.45)";if(a>8)return"rgba(255,191,71,.38)";return"rgba(50,213,131,.24)"}return"rgba(66,214,255,.16)"}
function renderMap(){const m=$("mapMetric").value,t=$("mapTable");let h="<thead><tr><th>RPM \\ TPS</th>";TPS_AXIS.forEach(x=>h+=`<th>${x}</th>`);h+="</tr></thead><tbody>";RPM_AXIS.forEach((rpm,ri)=>{h+=`<tr><td>${rpm}</td>`;TPS_AXIS.forEach((_,ti)=>{const c=state.map[ri][ti],v=avg(c,m),a=state.activeCell[0]===ri&&state.activeCell[1]===ti;h+=`<td class="${c.count?"":"empty"} ${a?"active-cell":""}" style="background:${color(m,v)}" title="Samples: ${c.count}">${c.count?fmt(v,m==="afr"||m==="inj"?2:1):"—"}</td>`});h+="</tr>"});t.innerHTML=h+="</tbody>"}
function updateMapSummary(){let cells=0,samples=0;state.map.flat().forEach(c=>{if(c.count)cells++;samples+=c.count});$("sampleCount").textContent=samples;$("filledCells").textContent=`${cells} / ${RPM_AXIS.length*TPS_AXIS.length}`}
function clearMap(){if(!confirm("ล้างข้อมูล MAP และ RAW ปัจจุบัน?"))return;state.map=createMap();state.raw=[];state.activeCell=[-1,-1];state.session=null;$("sessionName").textContent="ยังไม่เริ่ม";renderMap();updateMapSummary()}
function sid(){return state.session?.id||new Date().toISOString().replace(/[:.]/g,"-")}function downloadCsv(rows,name){const esc=v=>`"${String(v).replaceAll('"','""')}"`,csv=rows.map(r=>r.map(esc).join(",")).join("\n"),blob=new Blob(["\ufeff"+csv],{type:"text/csv;charset=utf-8"}),a=document.createElement("a");a.href=URL.createObjectURL(blob);a.download=name;a.click();setTimeout(()=>URL.revokeObjectURL(a.href),1000)}
function exportMapCsv(){const rows=[["rpm","tps","afr","stft","ltft","injection_ms","ignition_deg","samples"]];RPM_AXIS.forEach((rpm,ri)=>TPS_AXIS.forEach((tps,ti)=>{const c=state.map[ri][ti];if(c.count)rows.push([rpm,tps,fmt(avg(c,"afr"),3),fmt(avg(c,"stft"),3),fmt(avg(c,"ltft"),3),fmt(avg(c,"inj"),3),fmt(avg(c,"ign"),3),c.count])}));downloadCsv(rows,`sgauge-map-${sid()}.csv`)}
function exportRawCsv(){const hs=["time","seq","rpm","tps","afr","stft","ltft","injection_ms","ignition_deg","battery","ecu","model"],rows=[hs,...state.raw.map(r=>hs.map(h=>r[{injection_ms:"inj",ignition_deg:"ign",battery:"bat"}[h]||h]??""))];downloadCsv(rows,`sgauge-raw-${sid()}.csv`)}
function saveCurrentSession(){if(!state.session)return;const ss=JSON.parse(localStorage.getItem("sgaugeSessions")||"[]");ss.unshift({...state.session,map:state.map,raw:state.raw.slice(-5000)});localStorage.setItem("sgaugeSessions",JSON.stringify(ss.slice(0,10)));renderSessions()}
function renderSessions(){const e=$("sessionList"),ss=JSON.parse(localStorage.getItem("sgaugeSessions")||"[]");if(!ss.length){e.innerHTML="<div class='session-item'>ยังไม่มี Session</div>";return}e.innerHTML=ss.map((s,i)=>`<div class="session-item"><h3>${s.model||"UNKNOWN"} — ${s.id}</h3><div class="session-meta">เริ่ม: ${s.startedAt}<br>สิ้นสุด: ${s.endedAt||"-"}<br>Samples: ${s.samples||0}</div><div class="controls"><button onclick="loadSession(${i})">โหลด</button><button class="danger" onclick="deleteSession(${i})">ลบ</button></div></div>`).join("")}
window.loadSession=i=>{const s=JSON.parse(localStorage.getItem("sgaugeSessions")||"[]")[i];if(!s)return;state.map=s.map;state.raw=s.raw||[];state.session=s;$("sessionName").textContent=s.id;renderMap();updateMapSummary();toast("โหลด Session แล้ว")};window.deleteSession=i=>{const ss=JSON.parse(localStorage.getItem("sgaugeSessions")||"[]");ss.splice(i,1);localStorage.setItem("sgaugeSessions",JSON.stringify(ss));renderSessions()};
function startDemo(){stopDemo();state.connected=true;let seq=0,rpm=900,tps=1;state.demoTimer=setInterval(()=>{rpm=Math.max(800,Math.min(9000,rpm+(Math.random()-.45)*500));tps=Math.max(0,Math.min(72.5,tps+(Math.random()-.5)*7));applyPacket({seq:++seq,rpm,tps,afr:14.5+(Math.random()-.5)*1.2,stft:(Math.random()-.5)*8,ltft:(Math.random()-.5)*5,inj:1.5+tps/18+rpm/8000,ign:8+rpm/500+(Math.random()-.5)*3,bat:13.7+(Math.random()-.5)*.3,ecu:"ON",model:"DEMO"})},100);toast("เริ่มโหมดจำลอง")}function stopDemo(){if(state.demoTimer)clearInterval(state.demoTimer);state.demoTimer=null}
setInterval(()=>{const a=state.lastPacketAt?Date.now()-state.lastPacketAt:null;$("ageValue").textContent=a===null?"--":`${a} ms`},500);document.querySelectorAll(".tab").forEach(b=>b.onclick=()=>{document.querySelectorAll(".tab").forEach(x=>x.classList.remove("active"));document.querySelectorAll(".page").forEach(x=>x.classList.remove("active"));b.classList.add("active");$(`page-${b.dataset.page}`).classList.add("active")});
$("connectBtn").onclick=connectBle;$("disconnectBtn").onclick=disconnectBle;$("demoBtn").onclick=startDemo;$("saveSettingsBtn").onclick=saveSettings;$("mapMetric").onchange=renderMap;$("autoRecord").onchange=e=>state.autoRecord=e.target.checked;$("manualRecordBtn").onclick=()=>state.recording?stopSession(true):startSession();$("exportMapBtn").onclick=exportMapCsv;$("exportRawBtn").onclick=exportRawCsv;$("clearMapBtn").onclick=clearMap;$("refreshSessionsBtn").onclick=renderSessions;$("deleteAllSessionsBtn").onclick=()=>{if(confirm("ลบ Session ทั้งหมด?")){localStorage.removeItem("sgaugeSessions");renderSessions()}};loadSettings();renderMap();updateMapSummary();renderSessions();updateDashboard();connectServerStream();if("serviceWorker"in navigator&&location.protocol.startsWith("http"))navigator.serviceWorker.register("sw.js").catch(console.warn);
