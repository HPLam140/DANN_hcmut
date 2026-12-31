#pragma once
#include <stdint.h>
#include <stddef.h>
enum { LOW, HIGH, OUTPUT_OPEN_DRAIN, INPUT_PULLUP };
inline void pinMode(int,int){}
inline void digitalWrite(int,int){}
inline int digitalRead(int){return HIGH;}
inline void delay(unsigned){}
inline void delayMicroseconds(unsigned){}
struct Console {
  template<class... Args> void printf(const char*,Args...){}
  void println(const char*){}
};
inline Console Serial;
