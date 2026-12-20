#pragma once
#include <stdint.h>

// Each debounced press starts its own feedback. A new press supersedes any
// unfinished flashes so the LED reflects the button the user just pressed.
class ButtonPanel {
  struct Button { bool raw=false, stable=false; uint32_t changed=0; };
  Button inputs[3];
  uint8_t flashes=0;
  bool lit=false;
  uint32_t edge=0;
public:
  int sample(uint8_t index,bool pressed,uint32_t now) {
    Button& b=inputs[index];
    if (b.raw!=pressed) { b.raw=pressed; b.changed=now; }
    if (b.stable==pressed || now-b.changed<35) return 0;
    b.stable=pressed;
    if (!pressed) return 0;
    flashes=index+1;
    lit=false;
    edge=now;
    return 1;
  }
  bool led(uint32_t now) {
    if (!flashes || int32_t(now-edge)<0) return lit;
    lit=!lit;
    if (!lit) --flashes;
    edge=now+150;
    return lit;
  }
};
