#pragma once
#include "Probe.h"
#include "Soil.h"
#include <string.h>
namespace probe {
// Reject echoes, short replies and exceptions before decoding data.
inline uint8_t unpack(const uint8_t* q,const uint8_t* b,size_t n,uint16_t* words,uint8_t& ex) {
  ex=0;
  if(n>=8 && !memcmp(q,b,8)){b+=8;n-=8;}
  if(!n)return soil::SILENT;
  if(n<5)return soil::BAD_FRAME;
  if(crc(b,n))return soil::BAD_CRC;
  if(error(q,b,n))return soil::BAD_FRAME;
  if(b[1]&128){ex=b[2];return soil::EXCEPTION;}
  for(unsigned i=0;i<q[5];i++) words[i]=uint16_t(b[3+i*2])<<8 | b[4+i*2];
  return soil::OK;
}
}
