#pragma once
#include <stdint.h>
// Tap is emitted on release, never on the way into a long press.
class ButtonPanel {
  struct Key { bool raw=false,stable=false,held=false;uint32_t changed=0,down=0,repeat=0; };
  Key keys[3];
  uint8_t flashes=0;
  bool lit=false;
  uint32_t edge=0;
public:
  enum Event { None, Tap, Hold, Repeat };
  Event sample(unsigned i,bool pressed,uint32_t now){
    Key &k=keys[i];
    if(k.raw!=pressed){k.raw=pressed;k.changed=now;}
    if(k.stable!=pressed && now-k.changed>=35){
      k.stable=pressed;
      if(!pressed)return k.held?None:Tap;
      k.down=now;k.held=false;flashes=i+1;lit=false;edge=now;
    }
    if(k.stable && k.raw && !k.held && now-k.down>=700){
      k.held=true;k.repeat=now;return Hold;
    }
    if(i==2 && k.held && k.stable && k.raw && now-k.repeat>=240){
      k.repeat=now;return Repeat;
    }
    return None;
  }
  bool led(uint32_t now){
    if(!flashes || int32_t(now-edge)<0)return lit;
    lit=!lit;if(!lit)--flashes;edge=now+150;return lit;
  }
};
