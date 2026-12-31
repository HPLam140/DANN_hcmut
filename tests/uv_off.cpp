#include <Arduino.h>
#define FARM_SEN0636 0
#include "../SoilNode/UvSensor.h"
#include <cassert>
int main(){
  farm::Packet p;
  p.kind=farm::Reply;
  p.powerMode=farm::Debug;
  uv::Session session;
  session.begin(p);
  session.take(p);
  assert(!session.pending(p) && !p.uvEnabled && p.uvAttempts==0);
  uint8_t bytes[farm::maxBytes];
  assert(farm::encode(p,bytes)==farm::airBytes);
}
