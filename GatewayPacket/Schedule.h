#pragma once
#include <stdint.h>

// Only regular sensor packets enter this timer. Time is monotonic, independent of NTP.
struct Schedule {
  static constexpr uint64_t interval = 300000;
  static constexpr uint64_t maxAge = 45000;
  uint64_t next = 0, seen = 0;
  bool fresh = false;

  void observe(uint64_t now) { seen=now; fresh=true; }
  bool ready(uint64_t now) const {
    return fresh && now>=next && now-seen<=maxAge;
  }
  void queued(uint64_t now) { next=now+interval; fresh=false; }
};
