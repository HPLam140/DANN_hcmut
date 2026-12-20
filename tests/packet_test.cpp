// Build on the host with ArduinoJson 7 in your include path.
#include "../SoilNode/Modbus.h"
#include "../GatewayPacket/Packet.h"
#include "../GatewayPacket/SoilJson.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

void putCrc(uint8_t* bytes,int n) {
  unsigned crc=probe::crc(bytes,n);
  bytes[n]=crc&255;bytes[n+1]=crc>>8;
}
void printSample(farm::Packet& p) {
  uint8_t b[farm::maxBytes]={};
  size_t n=farm::encode(p,b);
  farm::Packet x{};
  assert(!farm::decode(b,n-1,farm::gateway,x));
  assert(!farm::decode(b,n,farm::node,x));
  assert(farm::decode(b,n,farm::gateway,x));
  assert(x.sequence==p.sequence && x.valid==p.valid && x.probe.code==p.probe.code);
  assert(x.requestSequence==p.requestSequence && x.requestSession==p.requestSession);
  assert(memcmp(x.probe.w,p.probe.w,sizeof p.probe.w)==0);
  JsonDocument d;
  addSoil(d,x.probe);
  d["sensor_ok"]=x.valid;
  std::string out;
  serializeJson(d,out);
  puts(out.c_str());
}
int main(){
  static_assert(farm::maxBytes>=47);
  farm::Packet cmd{farm::readNow,987,11,false,false,0,0,0,0};
  uint8_t buf[80]={};
  auto n=farm::encode(cmd,buf);
  farm::Packet rx{};
  assert(n==20 && farm::decode(buf,n,farm::node,rx) && rx.kind==farm::readNow && !rx.soilPacket);
  farm::Packet old{farm::liveReading,10,11,false,true,-25,672,66,2};
  n=farm::encode(old,buf);
  assert(n==28 && farm::decode(buf,n,farm::gateway,rx) && !rx.soilPacket && rx.temp10==-25 && rx.rh10==672);
  uint8_t q[8],ex=0;
  assert(!probe::makeRequest(1,6,0,1,q)); // never write
  assert(probe::makeRequest(1,3,0,7,q));
  const uint8_t known[]={1,3,0,0,0,7,4,8};
  assert(memcmp(q,known,8)==0);
  uint8_t f[19]={1,3,14,1,0xa4,0xff,0xe7,3,0x52,0,67,0,35,0,52,0,90};
  putCrc(f,17);
  farm::Packet p{};
  p.kind=farm::reading;p.sequence=1;p.session=3;p.soilPacket=true;
  auto& s=p.probe;s.id=1;s.baud=9600;s.fn=3;
  assert(probe::unpack(q,f,sizeof f,s.w,ex)==soil::OK);
  assert(s.temp10()==-25 && s.ph100()==670 && s.plausible());
  p.valid=true;
  printSample(p);
  memcpy(buf,q,8);memcpy(buf+8,f,19);
  assert(probe::unpack(q,buf,27,s.w,ex)==soil::OK);
  assert(probe::unpack(q,buf,8,s.w,ex)==soil::SILENT);
  f[9]^=1;assert(probe::unpack(q,f,sizeof f,s.w,ex)==soil::BAD_CRC);f[9]^=1;
  assert(probe::unpack(q,f,3,s.w,ex)==soil::BAD_FRAME);
  uint8_t error[]={1,0x83,2,0,0};putCrc(error,3);
  assert(probe::unpack(q,error,5,s.w,ex)==soil::EXCEPTION && ex==2);
  p.kind=farm::liveReading;p.requestSession=cmd.session;p.requestSequence=cmd.sequence;
  s.layout=1;s.w[3]=670;s.confirmed=true;
  int total=0;
  for(int i=0;i<4;i++){auto a=soil::span(1,i);assert(a.dst+a.count<=7);total+=a.count;}
  assert(total==7 && soil::span(1,3).reg==30);
  printSample(p);
  p.valid=false;s.code=soil::EXCEPTION;s.exception=2;printSample(p);
  s.code=soil::SILENT;s.exception=0;printSample(p);
  s.w[0]=65000;s.code=soil::RANGE;printSample(p);
  s.layout=2;s.w[0]=441;s.code=soil::OK;p.valid=true;printSample(p);
  n=farm::encode(p,buf);buf[36]=3;assert(!farm::decode(buf,n,farm::gateway,rx));
}
