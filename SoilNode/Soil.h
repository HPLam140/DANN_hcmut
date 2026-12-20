#pragma once
#include <stdint.h>
namespace soil {
enum Code : uint8_t { OK=0, SILENT, BAD_CRC, BAD_FRAME, EXCEPTION, RANGE, PORT };
inline const char* label(uint8_t e) {
  const char* names[]={"ok","no_reply","crc","frame","exception","range","uart"};
  return e<=PORT?names[e]:"unknown";
}
// Canonical raw order: moisture, signed temperature, EC, pH, N, P, K.
// Preserve the full 16-bit words including negative temperatures.
struct Frame {
  uint16_t w[7];
  uint32_t baud;
  uint8_t id,fn,layout,code,exception;
  bool confirmed;
  int temp10() const {return w[1]<32768?int(w[1]):int(w[1])-65536;}
  int ph100() const {return int(w[3])*(layout==0?10:1);}
  const char* name() const {return layout==0?"block":layout==1?"split":"block100";}
  bool plausible() const {
    return w[0]<=1000 && temp10()>=-400 && temp10()<=800 && w[2]<=20000 &&
      ph100()>=300 && ph100()<=900 && w[4]<=1999 && w[5]<=1999 && w[6]<=1999;
  }
  bool sane() const {
    return layout<=2 && code<=PORT && baud>=1200 && baud<=115200 && id && id<=247 &&
      (fn==3 || fn==4) && (code!=OK || plausible()) && (code==EXCEPTION || !exception);
  }
};
struct Span {uint16_t reg; uint8_t count, dst;};
inline Span span(uint8_t layout,int i) {
  const Span separate[]={{18,2,0},{21,1,2},{6,1,3},{30,3,4}};
  return layout==1?separate[i]:Span{0,7,0};
}
}
