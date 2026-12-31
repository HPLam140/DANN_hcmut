#pragma once
#include "Soil.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
// FarmTB poll protocol v3. Address 0 belongs to the gateway. No broadcasts.
namespace farm {
constexpr double tdsFactor=0.64;
constexpr uint8_t gateway=0, maxNodes=12, fields=7;
constexpr size_t pollBytes=16, legacyBytes=66, airBytes=80, maxBytes=92;
constexpr uint8_t retrySamples=2;
// SEN0636 limits used by both endpoints. UVI 20 is our plausibility cap.
constexpr uint16_t uvMaxMv=3300, uvMaxIndex=20, uvMaxRisk=4;
inline bool uvInRange(float index,float mv,int risk){
  return isfinite(index) && index>=0 && index<=uvMaxIndex &&
         isfinite(mv) && mv>=0 && mv<=uvMaxMv && risk>=0 && risk<=uvMaxRisk;
}
constexpr uint32_t gapMs=1000;
enum Kind : uint8_t { Poll=1, Reply=2, Progress=3 };
enum Origin : uint8_t { Scheduled=1, Dashboard=2, Panel=3 };
inline const char* source(uint8_t origin){
  return origin==Scheduled?"scheduled":(origin==Panel?"lcd":"dashboard");
}
inline bool validNode(int n){return n>=1 && n<=maxNodes;}
inline bool validCount(int n){return n>=5 && n<=10;}
enum PowerMode : uint8_t { Legacy=0, Debug=1, SetupWindow=2, Timer=3, Fallback=4 };
inline const char* modeLabel(uint8_t m){
  switch(m){
    case Debug:return "debug";
    case SetupWindow:return "startup";
    case Timer:return "timer";
    case Fallback:return "fallback";
    default:return "legacy";
  }
}
struct Packet {
  uint8_t kind=Poll,node=1,origin=Scheduled,goal=5;
  uint32_t session=0,sequence=0; // gateway boot nonce and poll number
  uint32_t nodeBoot=0,nodeSeq=0;
  uint8_t valid=0,attempts=0;
  soil::Frame info{};
  // Averages in physical units. Float bits are serialized as little-endian uint32.
  float mean[fields]{};
  uint8_t airValid=0,airAttempts=0,powerMode=Legacy;
  uint32_t wakes=0;
  float airC=0,rh=0;
  bool uvEnabled=false;
  uint8_t uvValid=0,uvAttempts=0,uvRisk=0;
  float uvIndex=0,uvMv=0;
};
static_assert(sizeof(float)==4,"32-bit floats required");
inline bool samePoll(const Packet&a,const Packet&b){
  return a.node==b.node && a.sequence==b.sequence && a.session==b.session &&
         a.origin==b.origin && a.goal==b.goal;
}
inline bool match(const Packet& r,const Packet& p){
  return r.kind==Reply && p.kind==Poll && samePoll(r,p);
}
inline bool complete(const Packet& p){return p.valid==p.goal && p.info.code==soil::OK;}
inline const char* airStatus(const Packet& p){
  if(p.powerMode==Legacy)return "legacy";
  if(!p.airAttempts)return "disabled";
  return p.airValid==p.goal?"ok":p.airValid?"incomplete":"no_data";
}
inline const char* uvStatus(const Packet& p){
  if(p.powerMode==Legacy)return "legacy";
  if(!p.uvEnabled)return "disabled";
  return p.uvValid==p.goal?"ok":p.uvValid?"incomplete":"no_data";
}
inline uint32_t deadlineMs(uint8_t goal){
  // Worst case per attempt is four split Modbus reads plus sensor spacing.
  // Includes timer wake, DHT priming and spacing. The actual reads overlap.
  return 9500UL + uint32_t(goal+retrySamples)*(4600UL+3000UL);
}
struct Average {
  int32_t sum[fields]{};
  void take(Packet& p,const soil::Frame& s){
    ++p.attempts;
    if(s.code!=soil::OK || !s.plausible()){
      p.info.code=s.code?s.code:uint8_t(soil::RANGE);
      p.info.exception=s.exception;
      return;
    }
    const int32_t a[fields]={s.w[0],s.temp10(),s.w[2],s.ph100(),s.w[4],s.w[5],s.w[6]};
    for(unsigned j=0;j<fields;j++)sum[j]+=a[j];
    ++p.valid;
  }
  void finish(Packet& p) const {
    if(p.valid!=p.goal){
      if(p.info.code==soil::OK)p.info.code=soil::RANGE;
      return;
    }
    const int scale[fields]={10,10,1,100,1,1,1};
    for(unsigned j=0;j<fields;j++)p.mean[j]=float(sum[j])/(p.valid*scale[j]);
    p.info.code=soil::OK;
    p.info.exception=0;
  }
};
inline void put32(uint8_t* b,uint32_t v){
  for(unsigned i=0;i<4;i++)b[i]=uint8_t(v>>(8*i));
}
inline uint32_t get32(const uint8_t* b){
  return uint32_t(b[0])|(uint32_t(b[1])<<8)|(uint32_t(b[2])<<16)|(uint32_t(b[3])<<24);
}
inline size_t encode(const Packet& p,uint8_t* b){
  b[0]='F'; b[1]='G'; b[2]=3; b[3]=p.kind;
  b[4]=p.kind==Poll?gateway:p.node; b[5]=p.kind==Poll?p.node:gateway;
  b[6]=p.origin; b[7]=p.goal;
  put32(b+8,p.session);put32(b+12,p.sequence);
  if(p.kind==Poll)return pollBytes;
  if(p.kind==Progress){
    b[16]=p.valid;b[17]=p.attempts;return 18;
  }
  put32(b+16,p.nodeBoot);put32(b+20,p.nodeSeq);
  b[24]=p.valid;b[25]=p.attempts;b[26]=p.info.code;b[27]=p.info.exception;
  b[28]=p.info.layout;b[29]=p.info.confirmed?1:0;
  b[30]=p.info.id;b[31]=p.info.fn;
  put32(b+32,p.info.baud);
  for(int j=0;j<fields;j++){
    uint32_t f;memcpy(&f,p.mean+j,4);put32(b+36+4*j,f);
  }
  // A legacy reply remains readable by the updated gateway.
  if(p.powerMode==Legacy){b[64]=0;b[65]=0;return legacyBytes;}
  b[64]=p.airValid;b[65]=p.airAttempts;b[66]=p.powerMode;b[67]=1;
  put32(b+68,p.wakes);
  uint32_t t,h;memcpy(&t,&p.airC,4);memcpy(&h,&p.rh,4);
  put32(b+72,t);put32(b+76,h);
  if(!p.uvEnabled)return airBytes;
  b[80]=1;b[81]=p.uvValid;b[82]=p.uvAttempts;
  b[83]=p.uvValid==p.goal?p.uvRisk:0;
  memcpy(&t,&p.uvIndex,4);memcpy(&h,&p.uvMv,4);
  put32(b+84,t);put32(b+88,h);
  return maxBytes;
}
inline bool decode(const uint8_t* b,size_t len,uint8_t destination,Packet& p){
  if((len!=pollBytes && len!=18 && len!=legacyBytes && len!=airBytes && len!=maxBytes) || b[0]!='F'||b[1]!='G'||b[2]!=3 ||
     b[5]!=destination || b[6]<Scheduled || b[6]>Panel || !validCount(b[7]))return false;
  const bool request=destination!=gateway;
  if(request ? (len!=pollBytes || b[3]!=Poll || b[4]!=gateway || !validNode(destination))
             : (!validNode(b[4]) || !(((len==maxBytes||len==airBytes||len==legacyBytes) && b[3]==Reply) || (len==18 && b[3]==Progress))))return false;
  p=Packet{};
  p.kind=b[3];p.node=request?destination:b[4];p.origin=b[6];p.goal=b[7];
  p.session=get32(b+8);p.sequence=get32(b+12);
  if(!p.sequence||!p.session)return false;
  if(request)return true;
  if(p.kind==Progress){
    p.valid=b[16];p.attempts=b[17];
    return p.valid<=p.goal && p.valid<=p.attempts && p.attempts<=p.goal+retrySamples;
  }
  p.nodeBoot=get32(b+16);p.nodeSeq=get32(b+20);
  p.valid=b[24];p.attempts=b[25];p.info.code=b[26];p.info.exception=b[27];
  p.info.layout=b[28];p.info.confirmed=b[29]!=0;p.info.id=b[30];p.info.fn=b[31];
  p.info.baud=get32(b+32);
  if(!p.nodeSeq || p.valid>p.goal || p.attempts<p.goal ||
     p.attempts>p.goal+retrySamples || p.info.code>soil::PORT ||
     (p.valid==p.goal)!=(p.info.code==soil::OK) || p.info.layout>2 ||
     b[29]>1||!p.info.id||p.info.id>247||(p.info.fn!=3&&p.info.fn!=4)||
     p.info.baud<1200||p.info.baud>115200)return false;
  if(len==legacyBytes){
    if(b[64]||b[65])return false;
  }else{
    p.airValid=b[64];p.airAttempts=b[65];p.powerMode=b[66];p.wakes=get32(b+68);
    if(b[67]!=1 || p.powerMode<Debug || p.powerMode>Fallback ||
       p.airValid>p.goal || p.airValid>p.airAttempts || p.airAttempts>p.goal+retrySamples)return false;
    uint32_t t=get32(b+72),h=get32(b+76);
    memcpy(&p.airC,&t,4);memcpy(&p.rh,&h,4);
    if(!isfinite(p.airC)||!isfinite(p.rh)||p.airC<0||p.airC>50||p.rh<0||p.rh>100||
       (p.airValid<p.goal && (t||h)))return false;
  }
  if(len==maxBytes){
    p.uvEnabled=true;p.uvValid=b[81];p.uvAttempts=b[82];p.uvRisk=b[83];
    uint32_t u=get32(b+84),v=get32(b+88);
    memcpy(&p.uvIndex,&u,4);memcpy(&p.uvMv,&v,4);
    if(b[80]!=1 || p.uvValid>p.goal || p.uvValid>p.uvAttempts ||
       p.uvAttempts>p.goal+retrySamples ||
       !uvInRange(p.uvIndex,p.uvMv,p.uvRisk) ||
       (p.uvValid<p.goal && (u||v||p.uvRisk)))return false;
  }
  const float low[fields]={0,-40,0,3,0,0,0},high[fields]={100,80,20000,9,1999,1999,1999};
  for(int j=0;j<fields;j++){
    uint32_t f=get32(b+36+4*j);memcpy(p.mean+j,&f,4);
    if(!isfinite(p.mean[j]) || (complete(p)&&(p.mean[j]<low[j]||p.mean[j]>high[j])))return false;
  }
  return true;
}
}
