#pragma once
#include "NodeSettings.h"
#include "Packet.h"
#if FARM_SEN0636
#include <Wire.h>
#include <DFRobot_UVIndex240370Sensor.h>
#endif

namespace uv {
#if FARM_SEN0636
// Guard the installed bus assignments, BOOT straps, native USB and flash.
// The present C3 with DHT11 has no unreserved I2C pair. Revisit this list
// together with the board pin map when porting to a redesigned node.
constexpr bool available(int pin){
  return FARM_UV_PINMAP_REVIEWED && pin>=0 && pin<SOC_GPIO_PIN_COUNT &&
         pin!=AIR_PIN && !(pin>=1 && pin<=21);
}
static_assert(FARM_UV_SDA!=FARM_UV_SCL && available(FARM_UV_SDA) && available(FARM_UV_SCL),
              "SEN0636 needs two reviewed free pins. See UV_EXPANSION.md");
static DFRobot_UVIndex240370Sensor sensor(&Wire);
static bool bus=false;
inline bool present(){
  Wire.beginTransmission(0x23);
  return Wire.endTransmission()==0;
}
inline bool start(){
  if(!bus){
    bus=Wire.begin(FARM_UV_SDA,FARM_UV_SCL,100000);
    if(!bus)return false;
    Wire.setTimeOut(40);
  }
  return present() && sensor.begin();
}
#endif
struct Session {
  bool online=false;
  uint32_t sumIndex=0,sumMv=0;
  void begin(farm::Packet& p){
#if FARM_SEN0636
    p.uvEnabled=true;
    online=start();
#else
    (void)p;
#endif
  }
  bool pending(const farm::Packet& p)const{return online && p.uvValid<p.goal;}
  void take(farm::Packet& p){
#if FARM_SEN0636
    if(!pending(p))return;
    ++p.uvAttempts;
    if(!present()){online=false;return;}
    const uint16_t mv=sensor.readUvOriginalData();
    const uint16_t idx=sensor.readUvIndexData();
    const uint16_t level=sensor.readRiskLevelData();
    if(!present() || level>4 || idx==UINT16_MAX || mv==UINT16_MAX)return;
    ++p.uvValid;sumIndex+=idx;sumMv+=mv;
    if(level>p.uvRisk)p.uvRisk=uint8_t(level);
    if(p.uvValid==p.goal){
      p.uvIndex=float(sumIndex)/p.goal;
      p.uvMv=float(sumMv)/p.goal;
    }
#else
    (void)p;
#endif
  }
};
}
