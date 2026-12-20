#pragma once
#include <stdint.h>
#include <stddef.h>
#include "Soil.h"

// Fixed wire layout, little endian. No compiler padding goes on air.
namespace farm {
constexpr uint8_t gateway = 1, node = 2, ledPort = 9;
enum Kind : uint8_t { reading = 1, setLed = 2, ack = 3, readNow = 4, liveReading = 5 };
constexpr size_t bytes = 20;
constexpr size_t liveBytes = bytes + 8;
struct Packet {
  Kind kind;
  uint32_t session, sequence;
  bool led, valid;
  int16_t temp10;
  uint16_t rh10;
  uint32_t requestSession, requestSequence; // live reply echoes the request
  bool soilPacket;
  soil::Frame probe;
};
inline void put32(uint8_t* b, uint32_t v) {
  for (int i=0; i<4; ++i) b[i] = uint8_t(v >> (8*i));
}
inline uint32_t get32(const uint8_t* b) {
  uint32_t v=0;
  for (int i=0; i<4; ++i) v |= uint32_t(b[i]) << (8*i);
  return v;
}
inline size_t encodeLegacy(const Packet& p, uint8_t* b) {
  b[0]='F'; b[1]='G'; b[2]=1; b[3]=p.kind;
  bool command = p.kind==setLed || p.kind==readNow;
  b[4]=command ? gateway : node;
  b[5]=command ? node : gateway;
  b[6]=(p.kind==setLed || p.kind==ack) ? ledPort : 0;
  b[7]=uint8_t(p.led) | (uint8_t(p.valid)<<1);
  put32(b+8,p.session); put32(b+12,p.sequence);
  b[16]=uint8_t(p.temp10); b[17]=uint8_t(uint16_t(p.temp10)>>8);
  b[18]=uint8_t(p.rh10); b[19]=uint8_t(p.rh10>>8);
  if (p.kind != liveReading) return bytes;
  put32(b+20,p.requestSession); put32(b+24,p.requestSequence);
  return liveBytes;
}
inline bool decodeLegacy(const uint8_t* b, size_t len, uint8_t destination, Packet& p) {
  if ((len!=bytes && len!=liveBytes) || b[0]!='F' || b[1]!='G' || b[2]!=1 ||
      b[3]<reading || b[3]>liveReading || b[5]!=destination) return false;
  bool live=b[3]==liveReading;
  if (len!=(live?liveBytes:bytes)) return false;
  bool command=b[3]==setLed || b[3]==readNow, sample=b[3]==reading || live;
  if (b[4]!=(command?gateway:node) || b[5]!=(command?node:gateway) ||
      b[6]!=((b[3]==ack || b[3]==setLed)?ledPort:0) || (b[7] & (sample?0xfc:0xfe))) return false;
  p.requestSession=live?get32(b+20):0; p.requestSequence=live?get32(b+24):0;
  p.kind=Kind(b[3]); p.led=b[7]&1; p.valid=b[7]&2;
  p.session=get32(b+8); p.sequence=get32(b+12);
  p.temp10=int16_t(uint16_t(b[16]) | uint16_t(b[17])<<8);
  p.rh10=uint16_t(b[18]) | uint16_t(b[19])<<8;
  return p.sequence && (!p.valid || (p.rh10<=1000 && p.temp10>=-400 && p.temp10<=800));
}
constexpr size_t maxBytes=47;
inline void put16(uint8_t* p,uint16_t x){p[0]=uint8_t(x);p[1]=uint8_t(x>>8);}
inline uint16_t get16(const uint8_t* p){return uint16_t(p[0])|(uint16_t(p[1])<<8);}
inline size_t encode(const Packet& p,uint8_t* b) {
  if (!p.soilPacket) return encodeLegacy(p,b);
  // Version 2 applies only to samples. Existing v1 commands remain unchanged.
  encodeLegacy(p,b);
  b[2]=2;
  const auto& s=p.probe;
  for(int i=0;i<7;i++) put16(b+16+2*i,s.w[i]);
  put32(b+30,s.baud);b[34]=s.id;b[35]=s.fn;
  b[36]=s.layout|(s.confirmed?0x80:0);b[37]=s.code;b[38]=s.exception;
  if(p.kind!=liveReading)return 39;
  put32(b+39,p.requestSession);put32(b+43,p.requestSequence);return maxBytes;
}
inline bool decode(const uint8_t* b,size_t len,uint8_t destination,Packet& p) {
  p={};
  if(len<3)return false;
  if(b[2]==1)return decodeLegacy(b,len,destination,p);
  if((len!=39 && len!=maxBytes) || b[2]!=2 || b[0]!='F' || b[1]!='G' ||
     destination!=gateway || b[4]!=node || b[5]!=gateway || b[6] || (b[7]&0xfc) ||
     b[3]!=(len==39?reading:liveReading))return false;
  p.soilPacket=true; p.kind=Kind(b[3]);p.led=b[7]&1;p.valid=b[7]&2;
  p.session=get32(b+8);p.sequence=get32(b+12);
  auto& s=p.probe;
  for(int i=0;i<7;i++)s.w[i]=get16(b+16+2*i);
  s.baud=get32(b+30);s.id=b[34];s.fn=b[35];s.layout=b[36]&127;
  s.confirmed=b[36]&128;s.code=b[37];s.exception=b[38];
  if(p.kind==liveReading) {
    p.requestSession=get32(b+39);p.requestSequence=get32(b+43);
    if(!p.requestSequence)return false;
  }
  return p.sequence && s.sane() && p.valid==(s.code==soil::OK);
}
inline bool matches(const Packet& p, const Packet& pending) {
  return p.kind==ack && p.session==pending.session &&
         p.sequence==pending.sequence && p.led==pending.led;
}
}
