#pragma once
#include <stdint.h>
#include <stddef.h>

namespace probe {
inline uint16_t crc(const uint8_t *p,size_t n) {
  uint16_t reg=0xffff;
  for(size_t i=0;i<n;i++){
    reg^=p[i];
    for(int j=0;j<8;j++) reg=(reg&1)?uint16_t((reg>>1)^0xa001):uint16_t(reg>>1);
  }
  return reg;
}
inline bool makeRequest(int id,int fn,int start,int count,uint8_t* b) {
  if(id<1||id>247||(fn!=3&&fn!=4)||start<0||start>65535||count<1||count>32||start+count>65536) return false;
  b[0]=id;b[1]=fn;b[2]=start>>8;b[3]=start&255;b[4]=0;b[5]=count;
  uint16_t code=crc(b,6); b[6]=code&255;b[7]=code>>8;
  return true;
}
inline const char *error(const uint8_t *q,const uint8_t *b,size_t n) {
  if(!n) return "No response. Check power, direction, A/B identification, address and baud.";
  if(n<5) return "Short response.";
  if(crc(b,n)) return "Bad CRC. Check framing, wiring or local echo.";
  if(b[0]!=q[0]) return "Unexpected device address.";
  if(b[1]==(q[1]|0x80) && n==5) return nullptr;
  if(b[1]!=q[1] || b[2]!=2*q[5] || n!=size_t(b[2])+5) return "Unexpected function or length.";
  return nullptr;
}
}
