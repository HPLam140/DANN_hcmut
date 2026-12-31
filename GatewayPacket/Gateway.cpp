#include <Arduino.h>
#include <Wire.h>
#include <time.h>
#include <hd44780.h>
#include <hd44780ioClass/hd44780_I2Cexp.h>
#include "GatewayState.h"
#include "ButtonPanel.h"

namespace {
constexpr int buttonPins[]={32,17,16},ledPin=2;
hd44780_I2Cexp lcd;
ButtonPanel panel;
GatewayState view{};
enum Page { Home, Readings, AirPage, Calibration, Network, Storage, Cloud, Clock, DisplayTest, UVPage, Pages, Edit };
Page page=Home;
uint8_t node=1,field=0;
farm::Editor edit;
Latest historical{};
bool browsing=false;
String old[4],message;
uint32_t nextDraw=0, ticket=0, until=0;
bool screenOK=false,failed=false,pending=false,dirty=true;
void row(int n,String line){
  if(line.length()>20)line.remove(20);
  if(line==old[n])return;
  old[n]=line;while(line.length()<20)line+=' ';
  lcd.setCursor(0,n);lcd.print(line);
}
void screen(String a,String b,String c,String d){
  row(0,a);row(1,b);row(2,c);
  row(3,int32_t(millis()-until)<0 && message.length()?message:d);
}
void note(String msg){message=msg;until=millis()+3200;dirty=true;}
String label(){return String(node<10?"N0":"N")+unsigned(node);}
String decimal(int32_t v){return String(v/1000.,3);}
String value(double v){return String(v,2);}
void clockScreen(){
  time_t t=time(nullptr);if(t<1609459200){screen("Farm clock / UTC+7","Waiting for NTP","","MODE next");return;}
  t+=7*3600;struct tm local;gmtime_r(&t,&local);
  char date[21],clock[9];strftime(date,sizeof date,"%a %d %b %Y",&local);
  strftime(clock,sizeof clock,"%H:%M:%S",&local);
  screen("Farm clock / UTC+7",date,clock,"MODE next");
}
void draw(){
  if(!screenOK)return;
  if(view.boot!=Boot::Done){screen("FarmTB  Mode B",view.wifi?"Wi-Fi connected":"Starting network...",view.card?"SD mounted":"Checking storage",view.radio?"Radio ready":"Starting radio");return;}
  const auto& l=(browsing && page==Readings)?historical:view.latest[node-1];const auto& p=view.profiles[node-1];
  const auto c=p.coeff[field];
  const String state=view.busyNode==node?(view.confirmedPoll?"Measuring...":"Waiting for ACK"):view.waitingNode==node?"Queued":
    !l.sequence?"Waiting":l.status;
  switch(page){
    case Home:
      screen(label()+" "+state,String(SESSIONS_PER_DAY[node-1])+"/day  "+unsigned(VALID_SAMPLES)+" samples",
             view.busyNode==node?(view.confirmedPoll?String("Last ACK ")+unsigned(view.completed)+"/"+unsigned(VALID_SAMPLES):String("Poll attempt ")+unsigned(view.attempt)):
             l.sequence?String(farm::source(l.origin))+" "+unsigned(l.valid)+"/"+unsigned(l.goal):String("Gateway polling"),
             "NEXT node   SET read");break;
    case Readings:
      screen(label()+" "+farm::captions[field],l.ok?String("Avg ")+value(l.raw[field]):String(l.status),
          l.ok?String("Out ")+value(l.corrected[field]):"No valid average",
          browsing?String("Past #")+l.sequence+" hold >":"NEXT field  SET read");break;
    case AirPage:
      screen(label()+" Air "+(l.sequence?l.airStatus:"waiting"),
         l.goal && l.airCount==l.goal?String("C ")+value(l.airC)+" RH "+value(l.rh)+"%":
            String("Valid ")+unsigned(l.airCount)+"/"+unsigned(l.goal),
         l.mode?String(farm::modeLabel(l.mode))+" wakes "+l.wakes:String("No wake data"),
         "MODE next   SET read");break;
    case Calibration:
      screen(label()+" "+farm::captions[field]+" v"+p.version,String("Gain ")+decimal(c.gain),
        String("Offset ")+decimal(c.offset),"NEXT field  SET edit");break;
    case Edit:
      if(edit.stage<2){
        screen(label()+" "+farm::captions[field],String(edit.stage?"Offset ":"Gain ")+decimal(edit.stage?edit.value.offset:edit.value.gain),
          String("Step ")+decimal(edit.step()),(millis()/2400)%2?"Hold MODE = reset":"NEXT + / hold -");
      }else screen(label()+" Save changes?",String("G")+decimal(edit.value.gain)+" B"+decimal(edit.value.offset),
        l.ok?String("New ")+value(edit.value.apply(l.raw[field])):String("No preview"),"SET save MODE cancel");
      break;
    case Network:screen(view.wifi?"Wi-Fi connected":"Wi-Fi offline",view.ssid,view.ip,String(view.rssi)+" dBm");break;
    case Storage:screen(view.card?"SD mounted":"SD unavailable",String(view.capacityMiB)+" MiB",view.storage,String("RAM queue ")+view.queued+"/8");break;
    case Cloud:screen("ThingsBoard MQTT",view.endpoint,view.serverMessage,String("PUBACK ")+view.uploads);break;
    case Clock:clockScreen();break;
    case UVPage:
      screen(label()+" UV "+(l.sequence?l.uvStatus:"waiting"),
             l.goal && l.uvCount==l.goal?String("UVI ")+value(l.uvIndex)+" Max risk "+unsigned(l.uvRisk):String("No UV average"),
             String("Valid ")+unsigned(l.uvCount)+"/"+unsigned(l.goal)+
               (l.goal && l.uvCount==l.goal?String(" ")+String(l.uvMv,1)+"mV":String("")),
             "MODE home   SET read");break;
    case DisplayTest:screen("LCD 2004 / Mode B","12345678901234567890","MODE SET NEXT","MODE next");break;
    default:break;
  }
}
void issue(bool save){
  if(pending){note("Wait for gateway");return;}
  Request r;r.ticket=++ticket;r.node=node;r.issued=millis();
  if(save){r.action=Action::Save;r.value=edit.value;r.version=edit.version;r.field=edit.field;}
  pending=xQueueSend(requests,&r,0)==pdTRUE;
  if(!pending)note("Busy - try again");
  else if(save)page=Calibration;
}
void press(int key,ButtonPanel::Event kind){
  dirty=true;until=0;message="";
  if(view.boot!=Boot::Done)return;
  const bool tap=kind==ButtonPanel::Tap;
  if(page==Edit){
    if(key==0){
      if(tap || edit.stage==2){page=Calibration;note("Edit cancelled");}
      else {edit.reset();note("Default in draft");}
    }else if(key==1){
      if(!tap){if(edit.stage<2)edit.cycle();return;}
      if(edit.stage==2)issue(true);else {++edit.stage;edit.stepIndex=1;}
    }else edit.change(tap?1:-1);
    return;
  }
  if(page==Readings && key==2 && kind==ButtonPanel::Hold){
    const uint32_t current=browsing?historical.sequence:view.latest[node-1].sequence;
    for(const auto& h:view.history){
      if(h.node==node && h.reading.sequence<current){
        historical=h.reading;browsing=true;return;
      }
    }
    browsing=false;note("Latest session");return;
  }
  if(!tap)return;
  if(key==0){browsing=false;page=Page((page+1)%Pages);return;}
  if(key==2 && page==Home){
    for(int i=0;i<12;i++){node=node%12+1;if(SESSIONS_PER_DAY[node-1])break;}
  }else if(key==2&&(page==Readings||page==Calibration))field=(field+1)%7;
  else if(key==1&&page==Calibration){edit.begin(node,field,view.profiles[node-1]);page=Edit;}
  else if(key==1&&(page==Home||page==Readings||page==AirPage||page==UVPage)){browsing=false;issue(false);}
}
}
void startGateway(){
  Serial.begin(115200);pinMode(ledPin,OUTPUT);
  for(int pin:buttonPins)pinMode(pin,INPUT_PULLUP);
  for(int i=0;i<12;i++)if(SESSIONS_PER_DAY[i]){node=i+1;break;}
  Wire.begin(21,22);screenOK=lcd.begin(20,4)==0;
  if(screenOK){lcd.backlight();lcd.clear();draw();}
  updates=xQueueCreate(1,sizeof(GatewayState));requests=xQueueCreate(2,sizeof(Request));
  if(!updates||!requests||xTaskCreatePinnedToCore(gatewayWorker,"farmIO",16384,nullptr,1,nullptr,0)!=pdPASS){
    failed=true;Serial.println("[FAIL] Worker setup");if(screenOK)screen("Gateway start failed","Press EN","","");
  }
}
void tickGateway(){
  if(failed){delay(20);return;}
  if(xQueueReceive(updates,&view,0)==pdTRUE && pending && view.ticket==ticket){
    pending=false;note(view.notice);
  }
  uint32_t now=millis();
  for(int i=0;i<3;i++){
    auto k=panel.sample(i,digitalRead(buttonPins[i])==LOW,now);
    if(k!=ButtonPanel::None)press(i,k);
  }
  digitalWrite(ledPin,panel.led(now)?HIGH:LOW);
  if(dirty||int32_t(now-nextDraw)>=0){draw();dirty=false;nextDraw=now+150;}
  delay(1);
}
