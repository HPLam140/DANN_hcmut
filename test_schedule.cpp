// Standalone test on a laptop. Build this outside the Arduino sketch folder.
#include <cassert>
#include <cstdio>
#include "GatewayPacket/Schedule.h"
int main(){
  Schedule s;
  assert(!s.ready(0));
  unsigned sent=0;
  for (uint64_t seconds=0; seconds<=1200; ++seconds) {
    const auto t=seconds*1000;
    if (seconds%20==0) s.observe(t);
    if (s.ready(t)) {
      assert(seconds==sent*300U);
      s.queued(t);
      ++sent;
    }
    if (seconds==250) { // a dashboard request uses the immediate queue
      assert(s.next==300000);
    }
  }
  assert(sent==5);
  s.observe(1220000);
  assert(!s.ready(1500000));  // gateway must not repeat a stale reading
  s.observe(1503000);
  assert(s.ready(1503000));
  s.queued(1503000);
  assert(!s.ready(1803000));  // no second upload from one sample
  s.observe(0xfffffff0ULL);
  s.queued(0xfffffff0ULL);
  s.observe(0xfffffff0ULL+299000);
  assert(!s.ready(0xfffffff0ULL+299999));
  assert(s.ready(0xfffffff0ULL+300000));
  puts("PASS: startup, five-minute cadence, stale readings and 32-bit boundary");
}
