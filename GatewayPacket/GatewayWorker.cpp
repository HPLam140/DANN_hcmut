#include <Arduino.h>
#include <WiFi.h>
#include <SPI.h>
#include <esp_timer.h>
#include <esp_system.h>
#include "RadioLink.h"
#include "Storage.h"
#include "TbLink.h"
#include <Preferences.h>
#include "GatewayState.h"
#include "UvRecord.h"

QueueHandle_t updates=nullptr, requests=nullptr;
uint64_t uptimeSeconds() { return uint64_t(esp_timer_get_time())/1000000; }

namespace {
constexpr int sdCs=33, radioCs=27;
RadioLink radio(radioCs,26,14,25);
GatewayState state{};
uint32_t bootSince, retryRadioAt, deadline, session, nextId, nextPublish;
uint8_t attempts;


bool dueAt(uint32_t t) { return int32_t(millis()-t)>=0; }
uint32_t elapsedBoot() { return millis()-bootSince; }
void publish() {
  state.radio=radio.ready();
  state.card=cardMounted();
  state.capacityMiB=cardCapacityMiB();
  state.queued=queuedReadings();
  state.uploads=serverCount();
  strlcpy(state.endpoint,tbState(),sizeof(state.endpoint));
  strlcpy(state.serverMessage,serverStatus(),sizeof(state.serverMessage));
  xQueueOverwrite(updates,&state);
  nextPublish=millis()+200;
}
void stage(Boot b) {
  state.boot=b;
  bootSince=millis();
  publish();
}
void wifiStatus() {
  state.wifi=WiFi.status()==WL_CONNECTED && uint32_t(WiFi.localIP())!=0;
  String name=state.wifi?WiFi.SSID():wifiTarget();
  name.toCharArray(state.ssid,sizeof(state.ssid));
  WiFi.localIP().toString().toCharArray(state.ip,sizeof(state.ip));
  state.rssi=state.wifi?WiFi.RSSI():0;
}
void bootTick() {
  switch (state.boot) {
  case Boot::WifiWait:
    if ((state.wifi && elapsedBoot()>=700) || elapsedBoot()>=18000) {
      state.bootWifiOK=state.wifi;
      strlcpy(state.bootName,state.ssid,sizeof(state.bootName));
      strlcpy(state.bootIP,state.ip,sizeof(state.bootIP));
      stage(Boot::WifiResult);
    }
    break;
  case Boot::WifiResult:
    if (elapsedBoot()>=3000) stage(Boot::SdCheck);
    break;
  case Boot::SdCheck:
    if (elapsedBoot()>=450) { inspectCard(); stage(Boot::SdResult); }
    break;
  case Boot::SdResult:
    if (elapsedBoot()>=2200) stage(Boot::RadioInit);
    break;
  case Boot::RadioInit:
    if (elapsedBoot()>=350) {
      bool ok=radio.begin(true);
      event(ok?"LoRa ready":"LoRa init failed");
      retryRadioAt=millis()+15000;
      stage(Boot::NodeResult);
    }
    break;
  case Boot::NodeResult:
    if (elapsedBoot()>=2200) stage(Boot::Done);
    break;
  default: break;
  }
}
Preferences calibration;
bool flash=false;
farm::Scheduler schedule;
struct Job {farm::Packet p{};char rpc[33]{};};
Job active{},waiting{};
farm::Profile frozen;
struct Result {char poll[22]{},status[24]{},airStatus[16]{},uvStatus[16]{};uint8_t node=0,count=0,uvCount=0;};
Result results[16];
unsigned pos=0;
uint32_t resumeAt=0,startedAt=0;
bool anyTx=false,anyStarted=false;
uint8_t reportedAttempts=0;
const char* failReason(){
  if(state.confirmedPoll)return "result_timeout";
  if(anyStarted && !radio.ready())return "radio_rx_error";
  if(anyTx)return "no_node_ack";
  return anyStarted?"tx_unconfirmed":"radio_tx_error";
}
uint64_t ms64(){return uint64_t(esp_timer_get_time())/1000;}
void keyFor(char* key,unsigned node){snprintf(key,9,"node%02u",node);}
void loadProfiles(){
  flash=calibration.begin("farmcal3",false);
  if(!flash){event("calibration_flash_offline");return;}
  for(unsigned n=1;n<=farm::maxNodes;n++){
    char key[9];keyFor(key,n);
    if(!calibration.getBytesLength(key))continue;
    farm::Profile tmp{};
    if(calibration.getBytes(key,&tmp,sizeof tmp)==sizeof tmp && tmp.valid())state.profiles[n-1]=tmp;
    else event(String("invalid_calibration_defaults node=")+n);
  }
}
const char* saveProfile(unsigned n,unsigned j,uint32_t expected,farm::Pair value){
  if(!farm::validNode(n))return "invalid";
  farm::Profile& current=state.profiles[n-1];
  farm::Profile next;
  const char* err=farm::propose(next,current,expected,j,value);
  if(err)return err;
  char key[9];keyFor(key,n);
  if(!flash || calibration.putBytes(key,&next,sizeof next)!=sizeof next)return "flash_error";
  current=next;
  Serial.printf("[Cal] N%02u %s v%lu saved\n",n,farm::keys[j],(unsigned long)current.version);
  publish();return nullptr;
}
void namePoll(const farm::Packet& p,char* id){
  snprintf(id,22,"%08lx-%08lx",(unsigned long)p.session,(unsigned long)p.sequence);
}
Job job(uint8_t n,uint8_t source,const char* rpc=""){
  Job j;j.p.node=n;j.p.origin=source;j.p.goal=VALID_SAMPLES;j.p.session=session;
  if(++nextId==0)++nextId;
  j.p.sequence=nextId;strlcpy(j.rpc,rpc,sizeof j.rpc);return j;
}
const char* queueManual(unsigned n,uint8_t origin,const char* rpc=""){
  if(!farm::validNode(n)||!SESSIONS_PER_DAY[n-1])return "disabled";
  if(!radio.ready()||state.boot!=Boot::Done)return "radio_offline";
  if(state.waitingNode)return "busy";
  waiting=job(n,origin,rpc);
  state.waitingNode=n;
  return nullptr;
}
void notify(const char* msg){strlcpy(state.notice,msg,sizeof state.notice);}
void panelTick(){
  Request req;
  if(xQueueReceive(requests,&req,0)!=pdTRUE)return;
  // Publish the new ticket only after the save has completed.
  const char* err=nullptr;
  if(req.action==Action::Save)err=saveProfile(req.node,req.field,req.version,req.value);
  else err=queueManual(req.node,farm::Panel);
  state.ticket=req.ticket;notify(err?err:(req.action==Action::Save?"Calibration saved":"Request queued"));
  publish();
}
void statusOf(unsigned n,const char* id,JsonDocument& out){
  char key[22];
  if(state.waitingNode==n){namePoll(waiting.p,key);if(!strcmp(id,key)){out["state"]="queued";return;}}
  if(state.busyNode==n){namePoll(active.p,key);if(!strcmp(id,key)){out["state"]=state.confirmedPoll?"measuring":"queued";out["count"]=state.completed;return;}}
  for(const Result& r:results)if(r.node==n&&!strcmp(id,r.poll)){
    out["state"]=r.status;out["count"]=r.count;out["air"]=r.airStatus;
    out["uv_status"]=r.uvStatus;out["uv_count"]=r.uvCount;return;
  }
  out["state"]="unknown";
}
void rpcTick(){
  RemoteRequest r{};
  if(!takeRemote(r))return;
  JsonDocument d,out;
  const char* err=nullptr;
  if(millis()-r.arrived>9000)err="expired";
  else if(deserializeJson(d,static_cast<const char*>(r.body)))err="bad_json";
  const char* method=d["method"]|"";
  JsonObjectConst a=d["params"].as<JsonObjectConst>();
  const int n=a["node"].is<int>()?a["node"].as<int>():0;
  if(!err && (!farm::validNode(n)||!SESSIONS_PER_DAY[n-1]))err="disabled";
  if(!err){
    out["node"]=n;
    if(!strcmp(method,"readNow")){
      // Deduplicate the dashboard's nonce across MQTT redelivery.
      static char previous[49]{},previousPoll[22]{};
      static unsigned previousNode=0;
      const char* nonce=a["nonce"]|"";
      if(!*nonce||strlen(nonce)>48)err="invalid_nonce";
      else if(previousNode==unsigned(n) && !strcmp(previous,nonce)){
        out["poll"]=previousPoll;out["duplicate"]=true;
      }else{
        err=queueManual(n,farm::Dashboard,r.id);
        if(!err){
          strlcpy(previous,nonce,sizeof previous);previousNode=n;
          namePoll(waiting.p,previousPoll);out["poll"]=previousPoll;
          Serial.printf("[TB] readNow queued N%02d poll=%s\n",n,previousPoll);
        }
      }
    }else if(!strcmp(method,"getResult")){
      statusOf(n,a["poll"]|"",out);
    }else if(!strcmp(method,"getCalibration")||!strcmp(method,"setCorrection")){
      if(!strcmp(method,"setCorrection")){
        if(!a["index"].is<unsigned>()||!a["version"].is<uint32_t>()||
           !a["gain"].is<int32_t>()||!a["offset"].is<int32_t>())err="invalid";
        else err=saveProfile(n,a["index"].as<unsigned>(),a["version"].as<uint32_t>(),
               farm::Pair{a["gain"].as<int32_t>(),a["offset"].as<int32_t>()});
      }
      if(!err){
        const auto& profile=state.profiles[n-1];
        out["version"]=profile.version;
        out["daily"]=SESSIONS_PER_DAY[n-1];out["goal"]=VALID_SAMPLES;
        auto list=out["pairs"].to<JsonArray>();
        for(auto value:profile.coeff){auto pair=list.add<JsonArray>();pair.add(value.gain);pair.add(value.offset);}
        auto& last=state.latest[n-1];
        if(last.ok){
          auto means=out["raw"].to<JsonArray>();
          for(float v:last.raw)means.add(v);
        }
      }
    }else err="unknown_method";
  }
  out["accepted"]=err==nullptr;
  if(err)out["reason"]=err;
  std::string json;serializeJson(out,json);tbReply(r.id,json.c_str());
}
void finish(const farm::Packet* reply){
  const auto& p=active.p;
  const bool good=reply&&farm::complete(*reply);
  const char* status=!reply?failReason():good?(reply->info.confirmed?"ok":"unverified"):soil::label(reply->info.code);
  Result& result=results[pos++%16];
  namePoll(p,result.poll);result.node=p.node;result.count=reply?reply->valid:0;
  Latest& last=state.latest[p.node-1];last={};
  last.seen=uptimeSeconds();last.sequence=p.sequence;last.origin=p.origin;
  last.valid=result.count;last.goal=p.goal;last.ok=good;last.version=frozen.version;
  strlcpy(last.status,status,sizeof last.status);
  JsonDocument d;
  char id[16];snprintf(id,sizeof id,"node-%02u",unsigned(p.node));
  d["format"]=3;d["node_id"]=id;d["sensor"]="SOIL7";d["trigger"]=farm::source(p.origin);
  d["poll_id"]=result.poll;d["sample_count"]=result.count;d["target_count"]=p.goal;
  d["sensor_ok"]=good;d["probe_status"]=good?"ok":status;
  d["profile_verified"]=reply&&reply->info.confirmed;d["cal_version"]=frozen.version;
  d["tds_factor"]=farm::tdsFactor;d["radio_attempts"]=attempts;
  const char* air=reply?farm::airStatus(*reply):"no_result";
  strlcpy(last.airStatus,air,sizeof last.airStatus);
  strlcpy(result.airStatus,air,sizeof result.airStatus);
  d["air_status"]=air;
  d["air_count"]=reply?reply->airValid:0;
  if(reply){
    last.mode=reply->powerMode;last.wakes=reply->wakes;last.airCount=reply->airValid;
    d["air_attempts"]=reply->airAttempts;
    d["node_mode"]=farm::modeLabel(last.mode);
    if(last.mode!=farm::Legacy)d["wake_count"]=last.wakes;
    if(reply->airValid==p.goal){
      d["air_temp_c"]=last.airC=reply->airC;
      d["rh_pct"]=last.rh=reply->rh;
    }
    Serial.printf("[Node] N%02u mode=%s wakes=%lu air=%s %u/%u\n",
      unsigned(p.node),farm::modeLabel(last.mode),(unsigned long)last.wakes,
      air,unsigned(last.airCount),unsigned(p.goal));
  }
  const char* uvState=farm::writeUvRecord(d,reply);
  strlcpy(last.uvStatus,uvState,sizeof last.uvStatus);
  strlcpy(result.uvStatus,uvState,sizeof result.uvStatus);
  result.uvCount=last.uvCount=reply && reply->uvEnabled?reply->uvValid:0;
  if(reply && reply->uvEnabled && reply->uvValid==p.goal){
    last.uvIndex=reply->uvIndex;last.uvMv=reply->uvMv;last.uvRisk=reply->uvRisk;
  }
  Serial.printf("[UV] N%02u %s %s valid=%u/%u",unsigned(p.node),result.poll,
                uvState,unsigned(last.uvCount),unsigned(p.goal));
  if(last.uvCount==p.goal)Serial.printf(" UVI=%.2f mV=%.1f max_risk=%u",
                last.uvIndex,last.uvMv,unsigned(last.uvRisk));
  Serial.println();
  d["node_ack"]=state.confirmedPoll;
  d["progress_valid"]=state.completed;
  d["poll_ms"]=uint32_t(millis()-startedAt);
  if(active.rpc[0])d["request_id"]=active.rpc;
  if(reply){
    Serial.printf("[RF] N%02u reply RSSI=%.1f dBm SNR=%.2f dB tries=%u\n",
                  unsigned(p.node),radio.rssi,radio.snr,unsigned(attempts));
    const auto& info=reply->info;
    d["sequence"]=reply->nodeSeq;d["node_boot"]=reply->nodeBoot;
    d["attempts"]=reply->attempts;d["rssi_dbm"]=radio.rssi;d["snr_db"]=radio.snr;
    d["profile"]=info.name();d["modbus_exception"]=info.exception;d["modbus_id"]=info.id;
    d["modbus_fn"]=info.fn;d["baud"]=info.baud;
  }else d["sequence"]=0;
  if(good){
    JsonArray averages=d["averages"].to<JsonArray>();
    JsonArray coefficients=d["coeff_milli"].to<JsonArray>();
    d["ec_us_cm"]=reply->mean[2]; // measured EC before correction
    for(unsigned j=0;j<farm::fields;j++){
      farm::Pair c=frozen.coeff[j];
      last.raw[j]=farm::baseline(j,reply->mean[j]);averages.add(last.raw[j]);
      last.corrected[j]=farm::corrected(j,reply->mean[j],c);
      d[farm::columns[j]]=last.corrected[j];
      auto pair=coefficients.add<JsonArray>();pair.add(c.gain);pair.add(c.offset);
    }
    Serial.printf("[NPK] N%02u %s ppm avg=%.2f/%.2f/%.2f out=%.2f/%.2f/%.2f\n",
                  unsigned(p.node),result.poll,last.raw[4],last.raw[5],last.raw[6],
                  last.corrected[4],last.corrected[5],last.corrected[6]);
  }
  for(int k=11;k>0;k--)state.history[k]=state.history[k-1];
  state.history[0].node=p.node;state.history[0].reading=last;
  const bool kept=!d.overflowed()&&submitReading(d.as<JsonObjectConst>());
  strlcpy(state.storage,!kept?"Storage failed":queuedReadings()?"RAM queue active":"Saved to SD",sizeof state.storage);
  strlcpy(result.status,kept?status:"storage_error",sizeof result.status);
  Serial.printf("[Poll] N%02u %s %s %s valid=%u/%u %s\n",unsigned(p.node),result.poll,
        farm::source(p.origin),result.status,unsigned(last.valid),unsigned(p.goal),state.storage);
  state.busyNode=0;resumeAt=millis()+300;publish();
}
void transmit(){
  ++attempts;state.attempt=attempts;
  const RadioLink::Tx tx=radio.send(active.p);
  const bool done=tx==RadioLink::Tx::Done;
  anyTx=anyTx||done;
  anyStarted=anyStarted||tx!=RadioLink::Tx::NotStarted;
  // Missing TxDone does not prove that the node missed the poll. Keep
  // listening for a matching ACK, progress or final response in that case.
  // Use a short backoff only if no transmission could be started at all.
  const uint32_t wait=!anyStarted?2000UL:attempts==1?7000UL:
                      state.confirmedPoll?12000UL:farm::deadlineMs(active.p.goal);
  const char* label=done?"sent":tx==RadioLink::Tx::Unconfirmed?"TX unconfirmed":"TX start failed";
  deadline=millis()+wait;
  Serial.printf("[Poll] N%02u %08lx-%08lx try=%u %s budget=%lu ms\n",unsigned(active.p.node),
     (unsigned long)active.p.session,(unsigned long)active.p.sequence,unsigned(attempts),
     label,(unsigned long)wait);
}
void radioTick(){
  farm::Packet reply;
  if(radio.receive(farm::gateway,reply)){
    if(!state.busyNode || !farm::samePoll(reply,active.p)){
      Serial.printf("[RF] unrelated or late reply N%02u poll=%08lx-%08lx\n",
         unsigned(reply.node),(unsigned long)reply.session,(unsigned long)reply.sequence);
    }else if(farm::match(reply,active.p)){
      finish(&reply);return;
    }else if(reply.kind==farm::Progress &&
             (!state.confirmedPoll || (reply.attempts>reportedAttempts && reply.valid>=state.completed))){
      state.confirmedPoll=true;
      state.completed=reply.valid;
      reportedAttempts=reply.attempts;
      const uint32_t now=millis();
      // Extend only for fresh progress. Never shorten the current deadline.
      // An absolute ceiling keeps a stalled node from starving other nodes.
      const uint32_t total=uint32_t(now-startedAt);
      const uint32_t available=total<145000UL?145000UL-total:0;
      const uint32_t wanted=farm::deadlineMs(active.p.goal)+18000UL;
      const uint32_t target=now+(wanted<available?wanted:available);
      if(int32_t(target-deadline)>0)deadline=target;
      Serial.printf("[Poll] NODE ACK N%02u valid=%u/%u attempts=%u elapsed=%lu ms\n",
        unsigned(reply.node),unsigned(reply.valid),unsigned(reply.goal),
        unsigned(reply.attempts),(unsigned long)total);
      publish();
    }
  }
  if(state.busyNode){
    if(dueAt(deadline)){
      if(attempts<2 && radio.ready())transmit();else finish(nullptr);
    }
    return;
  }
  if(!radio.ready()||!dueAt(resumeAt))return;
  static bool preferManual=true;
  uint8_t due=(state.waitingNode&&preferManual)?0:schedule.claim(ms64());
  if(due){active=job(due,farm::Scheduled);preferManual=true;}
  else if(state.waitingNode){active=waiting;state.waitingNode=0;preferManual=false;}
  else return;
  state.busyNode=active.p.node;
  state.confirmedPoll=false;state.completed=0;reportedAttempts=0;
  anyTx=false;anyStarted=false;startedAt=millis();
  frozen=state.profiles[state.busyNode-1];attempts=0;transmit();publish();
}
}
void gatewayWorker(void*){
  pinMode(sdCs,OUTPUT);digitalWrite(sdCs,HIGH);
  pinMode(radioCs,OUTPUT);digitalWrite(radioCs,HIGH);
  SPI.begin(18,19,23);session=esp_random()|1u;
  storageStart();loadProfiles();stage(Boot::WifiWait);
  bool planned=false;
  for(;;){
    if(dueAt(nextPublish)){wifiStatus();publish();}
    bootTick();
    if(state.boot==Boot::Done){
      if(!planned){schedule.start(ms64());planned=true;}
      if(!radio.ready() && dueAt(retryRadioAt)){radio.begin(true);retryRadioAt=millis()+15000;}
      panelTick();radioTick();
    }
    rpcTick();
    // Keep Wi-Fi alive but defer SD maintenance while awaiting radio frames.
    storageTick(state.busyNode!=0);
    vTaskDelay(1);
  }
}
