#include <Arduino.h>
#include <Wire.h>
#include <time.h>
#include <hd44780.h>
#include <hd44780ioClass/hd44780_I2Cexp.h>
#include "ButtonPanel.h"
#include "GatewayState.h"


namespace {
enum Page { Clock, Network, Storage, Server, Node, Led, DisplayTest, PageCount, Readings };
constexpr int buttonPins[]={32,17,16};
constexpr int blueLed=2;
hd44780_I2Cexp lcd;
ButtonPanel panel;
GatewayState s{};
Page page=Clock;
bool lcdOK=false, skipped=false, failed=false, target=true, dirty=true;
String previous[4];
uint32_t nextDraw=0, ticket=0;
Action lastAction=Action::Sample;
Status immediate=Status::Idle;
bool waitingWorker=false;
Sample selected{};
bool latest=true;

void row(int n,String line) {
  if (line.length()>20) line.remove(20);
  if (line==previous[n]) return;
  previous[n]=line;
  while (line.length()<20) line+=' ';
  lcd.setCursor(0,n);
  lcd.print(line);
}
void screen(const String& a,const String& b,const String& c,const String& d) {
  row(0,a); row(1,b); row(2,c); row(3,d);
}
const char* statusText(Status st) {
  switch (st) {
  case Status::Queued: return "Request queued";
  case Status::Waiting: return "Waiting for reply";
  case Status::SentError: return "TX failed / retry";
  case Status::NoRadio: return "Radio unavailable";
  case Status::Timeout: return "No reply / timeout";
  case Status::Fresh: return "Live reading arrived";
  case Status::SensorError: return "Sensor read error";
  case Status::LedOn: return "ACK LED ON";
  case Status::LedOff: return "ACK LED OFF";
  default: return "Ready";
  }
}
void drawBoot() {
  const char* skip="MODE skips to menu";
  switch (s.boot) {
  case Boot::Profile: screen("Smart farm gateway","Loading Wi-Fi...","Reading SD profile",skip); break;
  case Boot::WifiWait: screen("Connecting Wi-Fi",s.ssid[0]?s.ssid:"Loading profile...","Waiting for DHCP",skip); break;
  case Boot::WifiResult: screen(s.bootWifiOK?"Wi-Fi connected":"Wi-Fi offline",s.bootName,
                                s.bootWifiOK?s.bootIP:"Retry in background",skip); break;
  case Boot::SdCheck: screen("Gateway storage","Checking microSD...","Mount point /sd",skip); break;
  case Boot::SdResult: screen(s.card?"SD mounted":"SD unavailable",s.card?"Mount: /sd":"Retry in background",
                              s.card?"Folder: /readings":"RAM buffer: 8 slots",skip); break;
  case Boot::RadioInit: screen("Gateway LoRa","Starting M24...","Local radio test",skip); break;
  case Boot::NodeWait: screen("Gateway radio ready","Listening for node","Node 01",skip); break;
  case Boot::NodeResult: screen(s.radio?"Gateway radio ready":"Gateway radio failed",
                                s.nodeAtBoot?"Node 01 heard":"Node 01 not heard","Opening menu...",skip); break;
  default: break;
  }
}
String age(uint64_t seen) {
  uint64_t seconds=uptimeSeconds()-seen;
  if (seconds<60) return String((unsigned long)seconds)+"s";
  if (seconds<3600) return String((unsigned long)(seconds/60))+"m";
  if (seconds<86400) return String((unsigned long)(seconds/3600))+"h";
  return String((unsigned long)(seconds/86400))+"d";
}
void drawClock() {
  time_t t=time(nullptr);
  if (t<1609459200) {
    screen("Farm clock / UTC+7","Waiting for time",s.wifi?"NTP sync pending":"Wi-Fi offline","MODE next page");
    return;
  }
  t+=7*3600;
  struct tm local;
  gmtime_r(&t,&local);
  char day[21],clock[9];
  strftime(day,sizeof(day),"%a %d %b %Y",&local);
  strftime(clock,sizeof(clock),"%H:%M:%S",&local);
  screen("Farm clock / UTC+7",day,clock,"MODE next page");
}
Status actionStatus(bool sample) {
  if ((lastAction==Action::Sample)==sample && immediate!=Status::Idle) return immediate;
  return sample?s.liveStatus:s.ledStatus;
}
void older() {
  if (!s.count) return;
  unsigned i=0;
  if (!latest) {
    while (i<s.count && (s.samples[i].p.session!=selected.p.session ||
                         s.samples[i].p.sequence!=selected.p.sequence)) ++i;
  }
  unsigned index=i+1<s.count?i+1:0;
  selected=s.samples[index];
  latest=index==0;
}
void drawReadings() {
  Status result=actionStatus(true);
  const String controls="NEXT older  SET live";
  if (!s.count) {
    screen("Node 01 / readings","No readings yet",statusText(result),controls);
    return;
  }
  const Sample& sample=latest?s.samples[0]:selected;
  const auto& p=sample.p;
  if(p.soilPacket){
    const auto& x=p.probe;
    String title=String(x.confirmed?"Soil #":"TEST #")+p.sequence;
    if(result==Status::Queued || result==Status::Waiting || result==Status::SentError)
      title=statusText(result);
    if(!p.valid){
      String why=String("Probe: ")+soil::label(x.code);
      if(x.exception)why+=String(" ")+x.exception;
      screen(title,why,String(x.name())+" "+x.baud,controls);
    } else if((millis()/3500)%2==0) {
      screen(title,String("T ")+String(x.temp10()/10.,1)+"C  M "+String(x.w[0]/10.,1)+"%",
             String("EC ")+x.w[2]+" pH "+String(x.ph100()/100.,2),controls);
    } else {
      screen(title,String("N ")+x.w[4]+" P "+x.w[5],String("K ")+x.w[6]+" mg/kg",controls);
    }
    return;
  }
  String value=p.valid?String("T ")+String(p.temp10/10.0,1)+"C RH "+String(p.rh10/10.0,1)+"%":"DHT11 read error";
  String detail=String(latest?"Latest ":"History ")+age(sample.seen)+" ago";
  if (result!=Status::Idle && result!=Status::Fresh && result!=Status::SensorError) detail=statusText(result);
  screen(String("Node 01 #")+p.sequence,value,detail,controls);
}
void draw() {
  if (!lcdOK) return;
  if (!skipped && s.boot!=Boot::Done && !failed) { drawBoot(); return; }
  switch (page) {
  case Clock: drawClock(); break;
  case Network:
    screen(s.wifi?"Wi-Fi connected":"Wi-Fi offline",s.ssid[0]?s.ssid:"Loading profile",
           s.wifi?s.ip:"Awaiting DHCP",s.wifi?String("Signal ")+s.rssi+" dBm":"Retry in background");
    break;
  case Storage:
    screen(s.card?"SD mounted at /sd":"SD unavailable",s.card?String("Card ")+s.capacityMiB+" MiB":"Waiting for card",
           s.storage,String("RAM queue ")+s.queued+"/8"); break;
  case Server:
    screen("Farm server / HTTP",s.endpoint,
           s.wifi?s.serverMessage:"Wi-Fi offline",String("Confirmed: ")+s.uploads); break;
  case Node: {
    String link=!s.radio?"Radio unavailable":!s.lastNode?"No packet yet":
                uptimeSeconds()-s.lastNode<=65?"Node online":"Node stale";
    screen(!s.count?"Node 01":s.samples[0].p.soilPacket?"Node 01 / Soil 7":"Node 01 / DHT11",link,s.lastNode?String("Last heard ")+age(s.lastNode)+" ago":"Last heard: never",
           "SET view readings"); break;
  }
  case Readings: drawReadings(); break;
  case Led:
    if (s.count && s.samples[0].p.soilPacket) {screen("Soil node","LED not assigned","GPIO9 kept for BOOT","MODE next page");break;}
    screen("Node 01 / LED port 9",target?"Target ON":"Target OFF",statusText(actionStatus(false)),"NEXT change SET send"); break;
  case DisplayTest: screen("1 LCD2004 TEST     1","2 1234567890123456 2","3 ABCDEFGHIJKLMNOP 3","4 MODE to continue 4"); break;
  default: break;
  }
}
void issue(Action action) {
  if (waitingWorker || s.busy) return;
  lastAction=action;
  if (!s.radio || failed) { immediate=Status::NoRadio; return; }
  Request request{action,++ticket,millis()};
  waitingWorker=xQueueSend(requests,&request,0)==pdTRUE;
  immediate=waitingWorker?Status::Queued:Status::Timeout;
}
void press(int key) {
  dirty=true;
  if (!skipped && s.boot!=Boot::Done) {
    if (key==0) skipped=true;
    return;
  }
  if (key==0) {
    page=page==Readings?Node:Page((page+1)%PageCount);
    return;
  }
  if (page==Node && key==1) { latest=true; page=Readings; }
  else if (page==Readings && key==2) older();
  else if (page==Readings && key==1) { latest=true; issue(Action::Sample); }
  else if (page==Led && key==2) target=!target;
  else if (page==Led && key==1 && !(s.count && s.samples[0].p.soilPacket)) issue(target?Action::LedOn:Action::LedOff);
}
}

void startGateway() {
  Serial.begin(115200);
  pinMode(blueLed,OUTPUT);
  for (int pin:buttonPins) pinMode(pin,INPUT_PULLUP);
  Wire.begin(21,22);
  lcdOK=lcd.begin(20,4)==0;
  Serial.println(lcdOK?"[LCD OK] 20x4":"[LCD FAIL] Check I2C wiring and backpack");
  if (lcdOK) { lcd.backlight(); lcd.clear(); drawBoot(); }
  updates=xQueueCreate(1,sizeof(GatewayState));
  requests=xQueueCreate(1,sizeof(Request));
  if (!updates || !requests || xTaskCreatePinnedToCore(gatewayWorker,"farmIO",12288,nullptr,1,nullptr,0)!=pdPASS) {
    failed=true; skipped=true;
    Serial.println("[FAIL] Gateway worker did not start");
    if (lcdOK) screen("Gateway start failed","I/O task unavailable","Press EN to restart","");
  }
}
void tickGateway() {
  if (failed) { delay(20); return; }
  if (xQueueReceive(updates,&s,0)==pdTRUE && waitingWorker && s.ticket==ticket) {
    waitingWorker=false;
    immediate=Status::Idle;
  }
  uint32_t now=millis();
  for (int i=0;i<3;++i)
    if (panel.sample(i,digitalRead(buttonPins[i])==LOW,now)>0) press(i);
  digitalWrite(blueLed,panel.led(now)?HIGH:LOW);
  if (dirty || int32_t(now-nextDraw)>=0) {
    draw();
    dirty=false;
    nextDraw=now+150;
  }
  delay(1);
}
