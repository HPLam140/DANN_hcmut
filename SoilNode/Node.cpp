#include <Arduino.h>
#include <SPI.h>
#include <Preferences.h>
#include <esp_system.h>
#include "RadioLink.h"
#include "Modbus.h"
#if !defined(CONFIG_IDF_TARGET_ESP32C3) || !ARDUINO_USB_CDC_ON_BOOT
#error Select ESP32C3 Dev Module and enable USB CDC On Boot
#endif

namespace {
constexpr int soilRX=20, soilTX=21; // SCM labels RXD and TXD respectively. Automatic direction.
constexpr uint32_t framing=SERIAL_8N1;
constexpr uint32_t samplePeriodMs=20000;
RadioLink linkRadio(7,3,10,1);
Preferences prefs;
bool havePrefs=false, paused=false, goodProfile=false;
uint32_t activeBaud=0, nextSample=0, retryRadio=0, session=0, seq=0;
farm::Packet cached{};
soil::Frame cfg{};
String line;
bool due(uint32_t t){return int32_t(millis()-t)>=0;}
bool openPort(uint32_t baud){
  if(baud!=activeBaud) {
    if(activeBaud)Serial1.end();
    Serial1.begin(baud,framing,soilRX,soilTX);
    activeBaud=baud;
  }
  delay(35);
  for(int i=0;i<256 && Serial1.available();++i)Serial1.read();
  return bool(Serial1);
}
void hexDump(const char* msg,const uint8_t* p,size_t n){
  Serial.print(msg);
  for(size_t i=0;i<n;i++)Serial.printf(" %02X",unsigned(p[i]));
  Serial.println();
}
uint8_t readWords(int baud,int id,int fn,int start,int count,uint16_t* words,uint8_t& ex){
  uint8_t q[8],b[80];ex=0;
  if(baud<1200 || baud>115200 || !probe::makeRequest(id,fn,start,count,q))return soil::BAD_FRAME;
  if(!openPort(baud))return soil::PORT;
  hexDump("TX:",q,8);
  if(Serial1.write(q,8)!=8)return soil::PORT;
  Serial1.flush(true);
  uint32_t beginAt=millis(), last=beginAt;
  size_t n=0;
  while(millis()-beginAt<1000 && n<sizeof b){
    int c=Serial1.read();
    if(c>=0){b[n++]=uint8_t(c);last=millis();}
    else if(n && millis()-last>=45)break;
    else delay(1);
  }
  hexDump("RX:",b,n);
  uint8_t status=probe::unpack(q,b,n,words,ex);
  if(status==soil::OK) {
    Serial.println("CRC OK");
    for(int i=0;i<count;i++)Serial.printf("reg[%d] = %u\n",start+i,unsigned(words[i]));
  } else if(ex) Serial.printf("Modbus exception 0x%02X at register %d\n",ex,start);
  else Serial.printf("[Probe] %s (offset %d)\n",soil::label(status),start);
  return status;
}
soil::Frame sample(){
  soil::Frame s=cfg;
  for(int i=0;i<(s.layout==1?4:1);i++) {
    auto a=soil::span(s.layout,i);
    s.code=readWords(s.baud,s.id,s.fn,a.reg,a.count,s.w+a.dst,s.exception);
    if(s.code)break;
  }
  if(!s.code && !s.plausible())s.code=soil::RANGE;
  goodProfile=s.code==soil::OK;
  if(goodProfile)Serial.printf("[%s %s] T=%.1f C Moisture=%.1f %% EC=%u uS/cm pH=%.2f N/P/K=%u/%u/%u mg/kg\n",
    s.name(),s.confirmed?"USER VERIFIED":"UNVERIFIED",s.temp10()/10.,s.w[0]/10.,
    unsigned(s.w[2]),s.ph100()/100.,unsigned(s.w[4]),unsigned(s.w[5]),unsigned(s.w[6]));
  else Serial.printf("[Probe] %s. No measurement values published.\n",soil::label(s.code));
  return s;
}
void transmit(const farm::Packet& p){
  bool ok=linkRadio.ready() && linkRadio.send(p);
  Serial.printf("[LoRa] %s #%lu %s\n",ok?"TX":"TX failed",(unsigned long)p.sequence,
                p.kind==farm::liveReading?"requested":"periodic");
}
void report(const farm::Packet* command){
  farm::Packet p{};
  p.kind=command?farm::liveReading:farm::reading;
  p.session=session;p.sequence=++seq;p.soilPacket=true;
  p.probe=sample();p.valid=p.probe.code==soil::OK;
  if(command) {
    p.requestSession=command->session;p.requestSequence=command->sequence;
    cached=p;
  }
  transmit(p);
}
void help(){
  Serial.printf("[LoRa] %s  [SCM] GPIO20 RXD / GPIO21 TXD, auto direction\n",linkRadio.ready()?"ready":"offline");
  Serial.printf("Profile %s %lu %u %u 8N1 | %s | %s\n",cfg.name(),(unsigned long)cfg.baud,
      unsigned(cfg.id),unsigned(cfg.fn),cfg.confirmed?"user verified":"UNVERIFIED",paused?"paused":"active");
  Serial.println("status | sample | pause | resume | read <baud> <id> <3 or 4> <offset> <count>");
  Serial.println("profile <block|split|block100> <baud> <id> <3 or 4> | confirm | unconfirm");
  Serial.println("check = read-only trials at ID in profile | loop = paused UART loopback, disconnect SCM first");
  Serial.println("Only confirm after checking the exact vendor register table and units.");
}
void save(){
  if(!havePrefs || prefs.putBytes("profile",&cfg,sizeof cfg)!=sizeof cfg)
    Serial.println("Cannot save profile. Settings are temporary.");
}
void process(String cmd){
  cmd.trim();if(!cmd.length())return;
  if(cmd=="status"){help();return;}
  if(cmd=="check"){
    Serial.println("Read-only check. Each trial reads one word. No probe settings are changed.");
    const int rates[]={9600,4800,2400};
    for(int baud:rates)for(int fn=3;fn<=4;fn++)for(int reg:{0,18}){
      uint16_t word;uint8_t ex=0;
      Serial.printf("Trial baud=%d id=%u fn=%d offset=%d\n",baud,unsigned(cfg.id),fn,reg);
      auto result=readWords(baud,cfg.id,fn,reg,1,&word,ex);
      if(result==soil::OK){
        Serial.println("Reply found. Verify the complete register table. Active profile unchanged.");
        return;
      }
    }
    Serial.println("No successful one-word read. Check any exceptions above, address, framing and hardware.");
    return;
  }
  if(cmd=="loop"){
    if(!paused){ Serial.println("Power down and disconnect SCM, jumper RX0 to TX0, then use pause and loop.");return; }
    const uint8_t pattern[]={0x55,0xaa,0x33,0xcc};
    bool ok=openPort(9600);
    Serial1.write(pattern,sizeof pattern);Serial1.flush(true);delay(40);
    for(auto v:pattern)if(Serial1.read()!=v)ok=false;
    Serial.println(ok?"[UART loop] PASS":"[UART loop] FAIL");return;
  }
  if(cmd=="pause"){paused=true;help();return;}
  if(cmd=="resume"){paused=false;nextSample=millis();help();return;}
  if(cmd=="sample"){if(paused)sample();else report(nullptr);return;}
  if(cmd=="confirm" || cmd=="unconfirm"){
    if(cmd=="confirm" && !goodProfile){Serial.println("A plausible sample is required first.");return;}
    cfg.confirmed=cmd=="confirm";save();help();return;
  }
  int baud,id,fn,reg,count;char extra,profile[16];
  if(sscanf(cmd.c_str(),"read %d %d %d %d %d %c",&baud,&id,&fn,&reg,&count,&extra)==5) {
    uint8_t ex=0,q[8];uint16_t words[32]={};
    if(baud<1200 || baud>115200 || !probe::makeRequest(id,fn,reg,count,q)){
      Serial.println("Invalid read. Use decimal values, count 1..32.");return;
    }
    readWords(baud,id,fn,reg,count,words,ex);return;
  }
  if(sscanf(cmd.c_str(),"profile %15s %d %d %d %c",profile,&baud,&id,&fn,&extra)==4) {
    int mode=!strcmp(profile,"block")?0:!strcmp(profile,"split")?1:!strcmp(profile,"block100")?2:-1;
    if(mode<0 || baud<1200 || baud>115200 || id<1 || id>247 || (fn!=3 && fn!=4)){help();return;}
    cfg={};cfg.layout=mode;cfg.baud=baud;cfg.id=id;cfg.fn=fn;
    goodProfile=false;save();help();nextSample=millis();return;
  }
  help();
}
}

void startSoil(){
  Serial.begin(115200);delay(1000);
  session=esp_random();havePrefs=prefs.begin("soil-v3",false);
  cfg.baud=9600;cfg.id=1;cfg.fn=3;
  if(havePrefs && prefs.getBytesLength("profile")==sizeof cfg){
    soil::Frame tmp{};
    if(prefs.getBytes("profile",&tmp,sizeof tmp)==sizeof tmp &&
       tmp.id>=1 && tmp.id<=247 && tmp.layout<=2 && (tmp.fn==3 || tmp.fn==4) &&
       tmp.baud>=1200 && tmp.baud<=115200){
      cfg.id=tmp.id;cfg.layout=tmp.layout;cfg.fn=tmp.fn;cfg.baud=tmp.baud;cfg.confirmed=tmp.confirmed;
    }
  }
  SPI.begin(4,5,6,7);
  linkRadio.begin();retryRadio=millis()+15000;
  nextSample=millis()+5000;help();
}
void runSoil(){
  for(int n=0;n<96 && Serial.available();n++){
    char c=Serial.read();
    if(c=='\n'||c=='\r'){process(line);line="";}
    else if(line.length()<96)line+=c;
  }
  if(!linkRadio.ready() && due(retryRadio)){linkRadio.begin();retryRadio=millis()+15000;}
  farm::Packet command{};
  if(!paused && linkRadio.receive(farm::node,command) && command.kind==farm::readNow){
    delay(35);
    if(cached.kind==farm::liveReading && cached.requestSession==command.session &&
        cached.requestSequence==command.sequence)transmit(cached);
    else report(&command);
  }
  if(!paused && due(nextSample)){nextSample=millis()+samplePeriodMs;report(nullptr);}
  delay(2);
}
