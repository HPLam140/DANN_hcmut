#include <Arduino.h>
#include <WiFi.h>
#include <SPI.h>
#include <esp_timer.h>
#include <esp_system.h>
#include "RadioLink.h"
#include "Storage.h"
#include "Poll.h"
#include "Endpoint.h"
#include "SoilJson.h"
#include "GatewayState.h"

QueueHandle_t updates=nullptr, requests=nullptr;
uint64_t uptimeSeconds() { return uint64_t(esp_timer_get_time())/1000000; }

namespace {
constexpr int sdCs=33, radioCs=27;
RadioLink radio(radioCs,26,14,25);
GatewayState state{};
uint32_t bootSince, retryRadioAt, deadline, session, nextId, nextPublish;
uint8_t attempts;
farm::Packet command{};
RemoteRequest activeRemote{};

bool dueAt(uint32_t t) { return int32_t(millis()-t)>=0; }
uint32_t elapsedBoot() { return millis()-bootSince; }
void publish() {
  state.radio=radio.ready();
  state.card=cardMounted();
  state.capacityMiB=cardCapacityMiB();
  state.queued=queuedReadings();
  state.uploads=serverCount();
  snprintf(state.endpoint,sizeof(state.endpoint),"%s:%u",farmHost.c_str(),unsigned(farmPort));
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
      bool ok=radio.begin();
      event(ok?"LoRa ready":"LoRa init failed");
      retryRadioAt=millis()+15000;
      stage(ok?Boot::NodeWait:Boot::NodeResult);
    }
    break;
  case Boot::NodeWait:
    if (state.lastNode || elapsedBoot()>=5000) {
      state.nodeAtBoot=state.lastNode!=0;
      stage(Boot::NodeResult);
    }
    break;
  case Boot::NodeResult:
    if (elapsedBoot()>=2200) stage(Boot::Done);
    break;
  default: break;
  }
}
void record(const farm::Packet& p, const char* remoteId) {
  for (unsigned i=0;i<state.count;++i)
    if (state.samples[i].p.sequence==p.sequence && state.samples[i].p.session==p.session) return;
  if (state.count<historyLimit) ++state.count;
  for (unsigned i=state.count-1;i>0;--i) state.samples[i]=state.samples[i-1];
  state.samples[0]={p,uptimeSeconds()};
  JsonDocument d;
  d["node_id"]="node-01"; d["node_boot"]=p.session; d["sequence"]=p.sequence;
  if (remoteId && remoteId[0]) d["request_id"]=remoteId;
  if (p.soilPacket) addSoil(d,p.probe); else d["sensor"]="DHT11";
  d["sensor_ok"]=p.valid; d["led_on"]=p.led;
  d["rssi_dbm"]=radio.rssi; d["snr_db"]=radio.snr;
  d["trigger"]=p.kind==farm::liveReading?"requested":"periodic";
  if (!p.soilPacket && p.valid) { d["temp_c"]=p.temp10/10.0; d["rh_pct"]=p.rh10/10.0; }
  else if(!p.soilPacket) { d["temp_c"]=nullptr; d["rh_pct"]=nullptr; }
  unsigned before=queuedReadings();
  bool kept=submitReading(d.as<JsonObjectConst>());
  if (!kept && remoteId) remoteFailed(remoteId);
  strlcpy(state.storage,!kept?"Storage failed":queuedReadings()>before?
          "Last queued in RAM":cardMounted()?"Last saved to SD":"Latest in RAM",sizeof(state.storage));
  Serial.printf("[RX] seq=%lu %s\n",(unsigned long)p.sequence,state.storage);
}
Status& feedback() { return command.kind==farm::readNow?state.liveStatus:state.ledStatus; }
void sendAttempt() {
  ++attempts;
  feedback()=radio.send(command)?Status::Waiting:Status::SentError;
  deadline=millis()+(command.kind==farm::readNow?6200:1400);
  publish();
}
void receive() {
  farm::Packet p{};
  if (!radio.receive(farm::gateway,p)) return;
  state.lastNode=uptimeSeconds();
  if (state.busy && farm::matches(p,command) && command.kind==farm::setLed) {
    state.ledStatus=p.led?Status::LedOn:Status::LedOff;
    state.busy=false;
    event(p.led?"ACK LED ON":"ACK LED OFF");
  }
  if (p.kind==farm::reading || p.kind==farm::liveReading) {
    bool matched=false;
    if (state.busy && command.kind==farm::readNow && p.kind==farm::liveReading &&
        p.requestSession==command.session && p.requestSequence==command.sequence) {
      state.busy=false;
      matched=true;
      state.liveStatus=p.valid?Status::Fresh:Status::SensorError;
    }
    record(p,matched?activeRemote.id:nullptr);
    if (matched) activeRemote={};
  }
  publish();
}
void commands() {
  Request request{};
  bool start=false;
  if (!state.busy) {
    if (state.boot==Boot::Done && takeRemote(activeRemote)) {
      request={Action::Sample,0,activeRemote.arrived};
      start=true;
    } else if (xQueueReceive(requests,&request,0)==pdTRUE) {
      activeRemote={};
      state.ticket=request.ticket;
      start=true;
    }
  }
  if (start) {
    command={request.action==Action::Sample?farm::readNow:farm::setLed, session,++nextId,
             request.action==Action::LedOn,false,0,0,0,0};
    if (!radio.ready()) feedback()=Status::NoRadio;
    else if (millis()-request.issued>(activeRemote.id[0]?35000U:5000U)) feedback()=Status::Timeout;
    else { state.busy=true; attempts=0; sendAttempt(); }
    if (!state.busy) { remoteFailed(activeRemote.id); activeRemote={}; }
    publish();
  }
  if (state.busy && dueAt(deadline)) {
    if (attempts<3 && radio.ready()) sendAttempt();
    else {
      feedback()=radio.ready()?Status::Timeout:Status::NoRadio;
      state.busy=false;
      remoteFailed(activeRemote.id); activeRemote={};
      event(command.kind==farm::readNow?"live_read_timeout":"led_ack_timeout");
      publish();
    }
  }
}
}
void gatewayWorker(void*) {
  pinMode(sdCs,OUTPUT); digitalWrite(sdCs,HIGH);
  pinMode(radioCs,OUTPUT); digitalWrite(radioCs,HIGH);
  SPI.begin(18,19,23);
  session=esp_random();
  strlcpy(state.storage,"Waiting for data",sizeof(state.storage));
  storageStart(); // SD supplies the preferred Wi-Fi profile.
  if (farmHost.length()) startPoll();
  stage(Boot::WifiWait);
  for (;;) {
    receive();
    commands();
    storageTick(state.busy);
    if (dueAt(nextPublish)) { wifiStatus(); publish(); }
    bootTick();
    if (state.boot==Boot::Done && !radio.ready() && dueAt(retryRadioAt)) {
      radio.begin();
      retryRadioAt=millis()+15000;
      publish();
    }
    vTaskDelay(1);
  }
}
