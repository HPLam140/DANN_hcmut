#pragma once
#include <stdint.h>
// One entry per node, in order 01..12. Zero disables a slot.
// 288/day = every 5 minutes. 96/day = 15 minutes. 24/day = hourly.
constexpr uint16_t SESSIONS_PER_DAY[12] = {288,0,0,0,0,0,0,0,0,0,0,0};
constexpr uint8_t VALID_SAMPLES = 5;       // 5..10
constexpr uint32_t START_GAP_MS = 15000;  // space the initial polls
constexpr bool validFarmPlan() {
  bool enabled=false;
  for(auto n:SESSIONS_PER_DAY){
    if(n && (n<10 || n>288))return false;
    if(n)enabled=true;
  }
  return enabled;
}
static_assert(validFarmPlan(),"Sessions/day must be 0 or 10..288");
static_assert(VALID_SAMPLES>=5 && VALID_SAMPLES<=10,"Choose 5..10 samples");
