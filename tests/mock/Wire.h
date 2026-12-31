#pragma once
#include <cassert>
#include "Arduino.h"
// SEN0636 register fixture. Force short reads, disconnections, and NACKs.
struct TestBus {
  bool present=true;
  unsigned shortReads=0;
  int reg=-1,remaining=0;
  uint16_t word[9]={0x427c,0,0,0,0,0,1025,3,1};
  bool begin(int sda,int scl,uint32_t hz){assert(sda==2 && scl==8 && hz==50000);return true;}
  void setTimeOut(unsigned){}
  void end(){}
  void beginTransmission(int addr){assert(addr==0x23);reg=-1;}
  size_t write(uint8_t r){reg=r;return 1;}
  int endTransmission(bool stop=true){assert(stop);return present?0:2;}
  int requestFrom(int addr,size_t n){
    assert(addr==0x23 && n==2 && (reg==0 || (reg>=6 && reg<=8)));
    remaining=2;
    if(shortReads){--shortReads;remaining=1;}
    return remaining;
  }
  int available(){return remaining;}
  int read(){assert(remaining>0);return (--remaining)?(word[reg]&255):(word[reg]>>8);}
};
inline TestBus Wire;
