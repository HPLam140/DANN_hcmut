#include <Arduino.h>
#include <SPI.h>
#include <Preferences.h>
#include <esp_system.h>
#include "RadioLink.h"
#include "Modbus.h"
#include "NodeSettings.h"
#include "UvSensor.h"
#include <driver/gpio.h>
#include <esp_sleep.h>
#include <DHT.h>
#if RADIOLIB_VERSION_MAJOR < 8
#error Install RadioLib 8.x for the timer wake SPI check
#endif
#if !defined(CONFIG_IDF_TARGET_ESP32C3) || !ARDUINO_USB_CDC_ON_BOOT
#error Select the ESP32-C3 board and enable USB CDC On Boot
#endif

namespace {
constexpr int soilRX=20, soilTX=21; // SCM labels RXD and TXD respectively. Automatic direction.
constexpr uint32_t framing=SERIAL_8N1;
constexpr gpio_num_t DIO1=GPIO_NUM_3;
DHT airSensor(AIR_PIN,DHT11);
uint32_t wakes=0,lastAir=0;
bool useSleep=true,afterWake=false,usbGrace=true;
uint32_t usbUntil=0;
bool holdUSB=START_AWAKE;
bool sampling=false;
RadioLink linkRadio(7,3,10,1);
Preferences prefs;
bool havePrefs=false, paused=false, goodProfile=false;
uint32_t activeBaud=0, retryRadio=0, session=0, seq=0;
farm::Packet cached{};
soil::Frame cfg{};
String line;
bool due(uint32_t t){return int32_t(millis()-t)>=0;}
uint8_t powerMode(){
  if(!useSleep)return farm::Fallback;
  if(holdUSB || paused)return farm::Debug;
  if(usbGrace && due(usbUntil))usbGrace=false;
  return usbGrace?farm::SetupWindow:farm::Timer;
}
// Adafruit returns both fields from the same cached 40-bit frame.
// Each new attempt is spaced from the last one, even across polls.
bool readAir(float& t,float& rh){
  const uint32_t elapsed=millis()-lastAir;
  if(elapsed<AIR_INTERVAL_MS)delay(AIR_INTERVAL_MS-elapsed);
  lastAir=millis();
  rh=airSensor.readHumidity(true);
  t=airSensor.readTemperature();
  return isfinite(rh) && isfinite(t) && rh>=0 && rh<=100 && t>=0 && t<=50;
}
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
  if(sampling)return;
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
  if(sampling)return status;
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
  if(sampling)return s;
  if(goodProfile)Serial.printf("[%s %s] T=%.1f C Moisture=%.1f %% TDS_est=%.2f ppm pH=%.2f N/P/K=%u/%u/%u ppm\n",
    s.name(),s.confirmed?"USER VERIFIED":"UNVERIFIED",s.temp10()/10.,s.w[0]/10.,
    s.w[2]*farm::tdsFactor,s.ph100()/100.,unsigned(s.w[4]),unsigned(s.w[5]),unsigned(s.w[6]));
  else Serial.printf("[Probe] %s. No measurement values published.\n",soil::label(s.code));
  return s;
}
void reportProgress(const farm::Packet& reply){
  farm::Packet info=reply;info.kind=farm::Progress;
  const bool sent=linkRadio.send(info);
  if(reply.powerMode!=farm::Timer)
    Serial.printf("[Node TX] %s id=%08lx-%08lx local=%s valid=%u/%u\n",
       reply.attempts?"progress":"ACK",(unsigned long)reply.session,
       (unsigned long)reply.sequence,sent?"ok":"error",unsigned(reply.valid),unsigned(reply.goal));
}
void respond(const farm::Packet& request) {
  const uint32_t started=millis();
  if(!farm::match(cached,request)){
    farm::Packet reply=request;
    reply.kind=farm::Reply;
    reply.nodeBoot=session;
    reply.nodeSeq=++seq;
    reply.info=cfg;
    reply.powerMode=powerMode();
    reply.wakes=wakes;
    if(reply.powerMode!=farm::Timer)Serial.printf("[Poll] RX N%02u id=%08lx-%08lx goal=%u\n",unsigned(NODE_NUMBER),
         (unsigned long)request.session,(unsigned long)request.sequence,unsigned(reply.goal));
    // RX is logged before ACK so a stuck TX can be distinguished from silence.
    reportProgress(reply);
    uint32_t lastUpdate=millis();
    sampling=true; // Keep verbose USB register dumps out of the acquisition loop.
    farm::Average acc;
    uv::Session ultraviolet;ultraviolet.begin(reply);
    float t=0,rh=0,sumT=0,sumRH=0;
    // The first DHT11 frame after a long idle may be stale. Discard it.
    if(AIR_ENABLED)readAir(t,rh);
    for(unsigned round=0;round<reply.goal+farm::retrySamples;round++){
      if(reply.valid<reply.goal){
        if(reply.attempts)delay(farm::gapMs);
        acc.take(reply,sample());
      }
      if(AIR_ENABLED && reply.airValid<reply.goal){
        ++reply.airAttempts;
        if(readAir(t,rh)){
          sumT+=t;sumRH+=rh;++reply.airValid;
        }
      }
      // Space UV-only retries even if the DHT11 has already completed.
      if(round>=reply.goal && reply.valid==reply.goal && (!AIR_ENABLED || reply.airValid==reply.goal)
         && ultraviolet.pending(reply))delay(farm::gapMs);
      ultraviolet.take(reply);
      if(reply.valid==reply.goal && (!AIR_ENABLED || reply.airValid==reply.goal) && !ultraviolet.pending(reply))break;
      if(round+1<reply.goal+farm::retrySamples && millis()-lastUpdate>=10000){
        reportProgress(reply);lastUpdate=millis();
      }
    }
    if(reply.airValid==reply.goal){
      reply.airC=sumT/reply.goal;reply.rh=sumRH/reply.goal;
    }
    sampling=false;
    acc.finish(reply);
    cached=reply;
  } else if(powerMode()!=farm::Timer)
    Serial.printf("[Poll] RX retry id=%08lx-%08lx using cached result\n",
                  (unsigned long)request.session,(unsigned long)request.sequence);
  if(!linkRadio.ready())linkRadio.begin();
  const bool sent=linkRadio.send(cached);
  if(powerMode()==farm::Timer)return;
  Serial.printf("[Air] %s valid=%u/%u",farm::airStatus(cached),unsigned(cached.airValid),unsigned(cached.goal));
  if(cached.airValid==cached.goal)Serial.printf(" %.2f C %.2f %%RH",cached.airC,cached.rh);
  Serial.println();
  uv::report(cached);
  if(farm::complete(cached))
    Serial.printf("[NPK] %08lx-%08lx mean N/P/K=%.2f/%.2f/%.2f ppm\n",
                  (unsigned long)cached.session,(unsigned long)cached.sequence,
                  cached.mean[4],cached.mean[5],cached.mean[6]);
  Serial.printf("[Result] %08lx-%08lx elapsed=%lu ms\n",(unsigned long)cached.session,
    (unsigned long)cached.sequence,(unsigned long)(millis()-started));
  Serial.printf("[LoRa] N%02u %s poll=%08lx-%lu %s good=%u/%u attempts=%u status=%s\n",
    unsigned(NODE_NUMBER),sent?"TX":"TX failed",(unsigned long)cached.session,(unsigned long)cached.sequence,
    farm::source(cached.origin),unsigned(cached.valid),unsigned(cached.goal),unsigned(cached.attempts),
    soil::label(cached.info.code));
}
void idle(){
  if(powerMode()!=farm::Timer || !linkRadio.ready()){
    delay(2);return;
  }
  // Timer only. DIO1 remains connected for RadioLib TX and awake RX.
  // A wake never creates a measurement request.
  if(esp_sleep_enable_timer_wakeup(uint64_t(WAKE_MS)*1000ULL)!=ESP_OK ||
     esp_light_sleep_start()!=ESP_OK ||
     esp_sleep_get_wakeup_cause()!=ESP_SLEEP_WAKEUP_TIMER){
    useSleep=false;afterWake=true;
    Serial.println("[Sleep] timer error, staying awake until reset");
    return;
  }
  ++wakes;afterWake=true;
}
void help(){
  Serial.printf("N%02u | polled only | mode=%s wakes=%lu | awake / normal / air / sample\n",
    unsigned(NODE_NUMBER),farm::modeLabel(powerMode()),(unsigned long)wakes);
  Serial.printf("[LoRa] %s  [SCM] GPIO20 RXD / GPIO21 TXD, auto direction\n",linkRadio.ready()?"ready":"offline");
  Serial.printf("Profile %s %lu %u %u 8N1 | %s | %s\n",cfg.name(),(unsigned long)cfg.baud,
      unsigned(cfg.id),unsigned(cfg.fn),cfg.confirmed?"user verified":"UNVERIFIED",paused?"paused":"active");
  Serial.println("uv = live SEN0636 test and last poll summary");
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
  if(cmd=="awake"){holdUSB=true;help();return;}
  if(cmd=="normal" || cmd=="sleep"){holdUSB=false;usbGrace=false;help();return;}
  if(cmd=="air"){
    if(!AIR_ENABLED){Serial.println("[Air] disabled");return;}
    float t,h;readAir(t,h);
    if(readAir(t,h))Serial.printf("[Air] %.1f C %.1f %%RH\n",t,h);
    else Serial.println("[Air] no valid DHT11 frame on GPIO0");
    return;
  }
  if(cmd=="uv"){uv::diagnose(cached);return;}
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
  if(cmd=="resume"){paused=false;help();return;}
  if(cmd=="sample"){sample();return;}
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
    goodProfile=false;save();help();return;
  }
  help();
}
}

void startSoil(){
  Serial.begin(115200);delay(1000);
  Serial.printf("[FarmTB] Boot N%02u, starting radio\n",unsigned(NODE_NUMBER));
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
  if(AIR_ENABLED)airSensor.begin();
  usbUntil=millis()+USB_SETUP_MS;
  Serial.println("[FarmTB] B.3 Awake | idle sleep off | normal enables timer until reset");
  help();
}
void runSoil(){
  for(int n=0;n<96 && Serial.available();n++){
    char c=Serial.read();
    if(c!='\n' && c!='\r'){usbGrace=true;usbUntil=millis()+USB_SETUP_MS;}
    if(c=='\n'||c=='\r'){process(line);line="";}
    else if(line.length()<96)line+=c;
  }
  if(!linkRadio.ready() && due(retryRadio)){linkRadio.begin();retryRadio=millis()+15000;}
  farm::Packet request{};
  const bool forceCheck=afterWake;
  afterWake=false;
  if(linkRadio.receive(NODE_NUMBER,request,forceCheck) && !paused){
    if(powerMode()!=farm::Timer)
      Serial.printf("[RF] poll RSSI=%.1f dBm SNR=%.2f dB\n",linkRadio.rssi,linkRadio.snr);
    delay(35);respond(request);
  }
  static uint32_t heartbeat=0;
  if(powerMode()!=farm::Timer && millis()-heartbeat>=3000){
    heartbeat=millis();
    Serial.printf("[Alive] N%02u radio=%s mode=%s DIO1=%d sessions=%lu uptime=%lus\n",
        unsigned(NODE_NUMBER),linkRadio.ready()?"ready":"offline",
        paused?"paused":farm::modeLabel(powerMode()),digitalRead(DIO1),
        (unsigned long)seq,(unsigned long)(millis()/1000));
  }
  idle();
}
