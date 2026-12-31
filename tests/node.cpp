#include <cassert>
#include "../SoilNode/UvSensor.h"
#include "../SoilNode/Modbus.h"

size_t fixture(uint8_t* bytes,int scenario){
  farm::Packet p;
  p.node=1;p.session=22;p.sequence=33;p.nodeSeq=10;p.kind=farm::Reply;
  p.powerMode=farm::Debug;
  p.info.baud=9600;p.info.id=1;p.info.fn=3;
  if(scenario==6)p.goal=10;
  const uint8_t probeReply[]={1,3,14,1,55,0,253,6,223,0,75,1,72,3,37,3,36,170,89};
  uint8_t req[8];
  assert(probe::makeRequest(1,3,0,7,req));
  assert(probe::unpack(req,probeReply,sizeof probeReply,p.info.w,p.info.exception)==soil::OK);
  if(scenario==2)p.info.code=soil::SILENT;
  farm::Average avg;
  for(int i=0;i<p.goal+(scenario==2?2:0);++i)avg.take(p,p.info);
  avg.finish(p);
  p.airAttempts=p.airValid=p.goal;p.airC=26;p.rh=70;
  if(scenario==4)return farm::encode(p,bytes);
  if(scenario==5){p.powerMode=farm::Legacy;return farm::encode(p,bytes);}
  Wire=TestBus{};
  uv::Session session;
  if(scenario==3)Wire.present=false;
  session.begin(p);
  for(unsigned i=0;i<unsigned(p.goal)+farm::retrySamples && session.pending(p);++i){
    Wire.word[6]=1025+i;
    Wire.word[7]=i%5+1;
    Wire.word[8]=uv::expectedRisk(Wire.word[7]);
    if(scenario==1 && i>=4)Wire.present=false;
    if(scenario==3 && i==2)Wire.present=true;
    if(scenario==7)Wire.word[6]=Wire.word[7]=Wire.word[8]=0;
    if(scenario==8 && (i==3 || i==4))Wire.shortReads=2;
    if(scenario==9)Wire.present=false;
    session.take(p);
  }
  if(scenario==8 || scenario==3)assert(p.uvValid==5 && p.uvAttempts==7);
  if(scenario==9)assert(p.uvAttempts==3 && !p.uvValid);
  return farm::encode(p,bytes);
}
void busTests(){
  uv::Sample s;
  assert(uv::start());
  Wire.shortReads=1;
  assert(uv::sample(s) && s.mv==1025 && s.index==3 && s.risk==1);
  Wire.word[6]=3301;assert(!uv::sample(s) && uv::stats().last==uv::Range);
  Wire.word[6]=12;Wire.word[8]=4;
  assert(!uv::sample(s) && uv::stats().last==uv::Mismatch);
  Wire.word[7]=21;assert(!uv::sample(s));
  Wire.present=false;assert(!uv::start() && uv::stats().last==uv::NoAck);
  uv::releaseBus();
}
