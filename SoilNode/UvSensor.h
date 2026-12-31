#pragma once
#include "NodeSettings.h"
#include "Packet.h"
#if FARM_SEN0636
#include <Arduino.h>
#include <Wire.h>
#endif

// DFRobot Gravity SEN0636 (240-370 nm UV index), I2C mode, address 0x23.
// Self-contained driver. It reproduces the register protocol of the official
// DFRobot library (input registers 0x06 mV, 0x07 UV index, 0x08 risk level,
// 16-bit little-endian) so that every bus transfer is checked. No extra library.
namespace uv {
#if FARM_SEN0636
// Free header pins on the WeAct ESP32-C3 node with LoRa (1,3-7,10), soil UART
// (20,21), native USB (18,19) and flash (11-17) installed: GPIO2, GPIO8, GPIO9,
// and GPIO0 only when the DHT11 does not use it.
constexpr bool available(int pin){
  return FARM_UV_PINMAP_REVIEWED &&
         (pin==2 || pin==8 || pin==9 || pin==0) &&
         !(AIR_ENABLED && pin==AIR_PIN);
}
static_assert(FARM_UV_SDA!=FARM_UV_SCL && available(FARM_UV_SDA) && available(FARM_UV_SCL),
              "SEN0636 SDA/SCL must be two different free pins: 2, 8, 9 (or 0 without DHT11)");

constexpr uint8_t addr=0x23, regPid=0x00, regMv=0x06, regIndex=0x07, regRisk=0x08;
constexpr uint16_t pid=0x427C;
constexpr uint32_t busHz=50000;      // slow clock tolerates longer field cables
constexpr uint16_t busTimeoutMs=40;  // a stuck transfer never blocks the node
constexpr uint8_t tries=2;           // per sample, bus recovery in between

enum Error : uint8_t { None=0, NoBus, NoAck, Short, Range, Mismatch };
inline const char* errorLabel(uint8_t e){
  const char* n[]={"none","bus_init","no_ack","short_read","range","mismatch"};
  return e<=Mismatch?n[e]:"unknown";
}
struct Stats {
  uint32_t reads=0,good=0,noAck=0,shortRead=0,range=0,mismatch=0,recoveries=0,busFail=0;
  uint8_t last=None;
};
inline Stats& stats(){static Stats s;return s;}
inline bool& busUp(){static bool b=false;return b;}

inline void releaseBus(){
  if(busUp()){Wire.end();busUp()=false;}
}
// Free a sensor that holds SDA low after a brown-out or an interrupted
// transfer: up to nine SCL clocks, then a STOP. Pins end as pulled-up inputs.
inline void clearBus(){
  releaseBus();
  pinMode(FARM_UV_SDA,INPUT_PULLUP);
  pinMode(FARM_UV_SCL,OUTPUT_OPEN_DRAIN);
  digitalWrite(FARM_UV_SCL,HIGH);delayMicroseconds(10);
  for(int i=0;i<9 && digitalRead(FARM_UV_SDA)==LOW;i++){
    digitalWrite(FARM_UV_SCL,LOW);delayMicroseconds(10);
    digitalWrite(FARM_UV_SCL,HIGH);delayMicroseconds(10);
  }
  digitalWrite(FARM_UV_SCL,LOW);delayMicroseconds(10);
  pinMode(FARM_UV_SDA,OUTPUT_OPEN_DRAIN);
  digitalWrite(FARM_UV_SDA,LOW);delayMicroseconds(10);
  digitalWrite(FARM_UV_SCL,HIGH);delayMicroseconds(10);
  digitalWrite(FARM_UV_SDA,HIGH);delayMicroseconds(10);
  pinMode(FARM_UV_SDA,INPUT_PULLUP);
  pinMode(FARM_UV_SCL,INPUT_PULLUP);
  ++stats().recoveries;
}
inline bool openBus(){
  if(busUp())return true;
  if(!Wire.begin(FARM_UV_SDA,FARM_UV_SCL,busHz)){++stats().busFail;stats().last=NoBus;return false;}
  Wire.setTimeOut(busTimeoutMs);
  busUp()=true;
  return true;
}
inline bool ack(){
  if(!openBus())return false;
  Wire.beginTransmission(addr);
  return Wire.endTransmission()==0;
}
// One 16-bit input register. Returns None or an Error code.
inline uint8_t readWord(uint8_t reg,uint16_t& out){
  Wire.beginTransmission(addr);
  const bool written=Wire.write(reg)==1;
  if(Wire.endTransmission(true)!=0 || !written)return NoAck;
  if(Wire.requestFrom(addr,size_t(2))!=2){
    while(Wire.available())Wire.read();
    return Short;
  }
  const int lo=Wire.read(),hi=Wire.read();
  if(lo<0||hi<0)return Short;
  out=uint16_t(uint16_t(hi)<<8|uint16_t(lo)); // little-endian, as the DFRobot driver
  return None;
}
struct Sample { uint16_t mv=0,index=0,risk=0; };
// WHO bands: 0-2 low, 3-5 moderate, 6-7 high, 8-10 very high, 11+ extreme.
inline uint8_t expectedRisk(uint16_t i){return i<=2?0:i<=5?1:i<=7?2:i<=10?3:4;}
inline uint8_t readOnce(Sample& s){
  uint8_t e=readWord(regMv,s.mv);
  if(!e){delay(2);e=readWord(regIndex,s.index);}
  if(!e){delay(2);e=readWord(regRisk,s.risk);}
  if(e)return e;
  if(!farm::uvInRange(s.index,s.mv,s.risk))return Range;
  const int d=int(s.risk)-int(expectedRisk(s.index));
  if(d>1 || d<-1)return Mismatch; // torn or corrupted register set
  return None;
}
inline void count(uint8_t e){
  Stats& st=stats();++st.reads;st.last=e;
  switch(e){
    case None:++st.good;break;
    case NoAck:++st.noAck;break;
    case Short:++st.shortRead;break;
    case Range:++st.range;break;
    case Mismatch:++st.mismatch;break;
    default:break;
  }
}
// Up to `tries` reads. A bus fault (NACK or short read) clears and restarts
// the bus before the next try. Range and consistency errors are only retried.
inline bool sample(Sample& s){
  for(uint8_t t=0;t<tries;t++){
    if(t)delay(5);
    if(!openBus()){clearBus();continue;}
    const uint8_t e=readOnce(s);
    count(e);
    if(e==None)return true;
    if(e==NoAck || e==Short)clearBus();
  }
  return false;
}
// Fresh bus, address check, then one discarded priming sample.
inline bool start(){
  for(uint8_t t=0;t<3;t++){
    if(t){clearBus();delay(20);}
    if(!ack()){
      if(busUp()){++stats().noAck;stats().last=NoAck;}
      continue;
    }
    Sample s;
    const uint8_t e=readOnce(s);
    count(e);
    if(e==None){delay(5);return true;}
  }
  return false;
}
inline void report(const farm::Packet& p){
  const Stats& st=stats();
  Serial.printf("[UV] %s valid=%u/%u attempts=%u",farm::uvStatus(p),
    unsigned(p.uvValid),unsigned(p.goal),unsigned(p.uvAttempts));
  if(p.uvValid==p.goal)Serial.printf(" UVI=%.2f mV=%.1f max_risk=%u",p.uvIndex,p.uvMv,unsigned(p.uvRisk));
  Serial.printf(" | last=%s nack=%lu short=%lu range=%lu mismatch=%lu recover=%lu\n",
    errorLabel(st.last),(unsigned long)st.noAck,(unsigned long)st.shortRead,
    (unsigned long)st.range,(unsigned long)st.mismatch,(unsigned long)st.recoveries);
}
// Serial command "uv": live check at the bench, then the last poll summary.
inline void diagnose(const farm::Packet& last){
  Serial.printf("[SEN0636] I2C 0x%02X SDA=GPIO%d SCL=GPIO%d %lu Hz\n",
    addr,FARM_UV_SDA,FARM_UV_SCL,(unsigned long)busHz);
  const bool found=start();
  Serial.printf("[SEN0636] probe=%s\n",found?"ok":errorLabel(stats().last));
  if(!found)Serial.println("Check switch=I2C, D/R->SDA, C/T->SCL, VCC->3V3, GND");
  if(found){
    uint16_t id=0;
    if(readWord(regPid,id)==None)
      Serial.printf("[SEN0636] reg0=0x%04X %s\n",unsigned(id),id==pid?"(PID match)":"(info only)");
    for(int i=0;i<3;i++){
      if(i)delay(1000);
      Sample s;const uint8_t e=readOnce(s);count(e);
      Serial.printf("[SEN0636] #%d %s mV=%u UVI=%u risk=%u\n",i+1,errorLabel(e),
        unsigned(s.mv),unsigned(s.index),unsigned(s.risk));
    }
  }
  releaseBus();
  if(last.nodeSeq)report(last);
  else Serial.println("[UV] no poll session yet");
}
#else
inline void report(const farm::Packet&){}
inline void diagnose(const farm::Packet&){
  Serial.println("[SEN0636] disabled (FARM_SEN0636 0 in NodeSettings.h)");
}
#endif

struct Session {
  bool online=false;
  uint8_t misses=0;
  uint32_t sumIndex=0,sumMv=0;
  void begin(farm::Packet& p){
#if FARM_SEN0636
    p.uvEnabled=true;
    online=start();
#else
    (void)p;
#endif
  }
  // The gateway rejects uvAttempts above goal+retrySamples.
  bool room(const farm::Packet& p)const{return p.uvAttempts<p.goal+farm::retrySamples;}
  // An offline sensor can recover on the very next slot. Stop once the
  // remaining slots cannot yield a full average, even if they all succeed.
  bool pending(const farm::Packet& p)const{
    return p.uvEnabled && p.uvValid<p.goal && room(p) &&
           p.uvAttempts-p.uvValid<=farm::retrySamples;
  }
  void take(farm::Packet& p){
#if FARM_SEN0636
    if(!pending(p))return;
    ++p.uvAttempts;
    if(!online && !(online=start()))return; // bounded late re-probe
    Sample s;
    if(!sample(s)){
      if(++misses>=2)online=false;
      return;
    }
    misses=0;
    ++p.uvValid;sumIndex+=s.index;sumMv+=s.mv;
    if(s.risk>p.uvRisk)p.uvRisk=uint8_t(s.risk);
    if(p.uvValid==p.goal){
      p.uvIndex=float(sumIndex)/p.goal;
      p.uvMv=float(sumMv)/p.goal;
    }
#else
    (void)p;
#endif
  }
  ~Session(){
#if FARM_SEN0636
    releaseBus(); // pins idle between polls, fresh bus each session (light sleep safe)
#endif
  }
};
}
