#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cassert>
#include <string>
inline uint32_t nowMs=0;
inline bool high=false;
inline uint32_t millis(){return nowMs;}
inline void delay(uint32_t t){nowMs+=t;}
inline bool digitalRead(int n){assert(n==26);return high;}
enum {OUTPUT,HIGH};
inline void pinMode(int,int){}
inline void digitalWrite(int,int){}
#define strlcpy mock_strlcpy
inline void mock_strlcpy(char* d,const char*s,size_t n){snprintf(d,n,"%s",s);}
struct String {
  String(const char* = ""){}
  String operator+(unsigned)const{return {};}
  void toCharArray(char*,size_t)const{}
};
struct Log {
  template<class... A> void printf(const char* fmt,A...args){std::printf(fmt,args...);}
  void println(const char* s=""){puts(s);}
};
inline Log Serial;
