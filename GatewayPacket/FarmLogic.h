#pragma once
#include "Packet.h"
#include "FarmSettings.h"

namespace farm {
// Keep the existing ThingsBoard series. N, P and K are expressed in ppm by mass.
// Each probe unit previously reported as 1 mg/kg is 1 ppm. Only EC uses tdsFactor.
constexpr const char* keys[fields]={"moisture","temp","tds_ppm","ph","n","p","k"};
constexpr const char* captions[fields]={"Moisture","Temp C","TDS ppm","pH","N ppm","P ppm","K ppm"};
constexpr const char* columns[fields]={"moisture_pct","soil_temp_c","tds_ppm","ph","n_ppm","p_ppm","k_ppm"};
constexpr int32_t maxOffset[fields]={100000,100000,20000000,14000,5000000,5000000,5000000};
struct Pair {
  int32_t gain=1000, offset=0; // thousandths
  bool valid(unsigned j) const {
    return j<fields && gain>=1 && gain<=5000 && offset>=-maxOffset[j] && offset<=maxOffset[j];
  }
  double apply(double raw)const{return (gain*raw+offset)/1000.0;}
};
struct Profile {
  uint32_t version=1;
  Pair coeff[fields]{};
  bool valid()const{
    if(!version)return false;
    for(unsigned j=0;j<fields;j++)if(!coeff[j].valid(j))return false;
    return true;
  }
};
inline const char* propose(Profile& out, const Profile& current,uint32_t version,unsigned field,Pair value){
  if(version!=current.version)return "conflict";
  if(!value.valid(field))return "invalid";
  if(current.version==UINT32_MAX)return "version_limit";
  out=current;out.coeff[field]=value;++out.version;return nullptr;
}
struct Scheduler {
  uint64_t next[maxNodes]{};
  uint32_t period[maxNodes]{};
  unsigned cursor=0;
  void start(uint64_t now, const uint16_t* plan=SESSIONS_PER_DAY){
    unsigned slot=0;
    for(unsigned i=0;i<maxNodes;i++){
      period[i]=plan[i]?86400000UL/plan[i]:0;
      next[i]=period[i]?now+1000+uint64_t(slot++)*START_GAP_MS:0;
    }
  }
  uint8_t claim(uint64_t now){
    for(unsigned k=0;k<maxNodes;k++){
      unsigned i=(cursor+k)%maxNodes;
      if(period[i] && now>=next[i]){
        // Skip missed intervals. A reboot starts a new cycle.
        next[i]+=((now-next[i])/period[i]+1)*period[i];
        cursor=(i+1)%maxNodes;
        return i+1;
      }
    }
    return 0;
  }
};
struct Editor {
  Pair value{};
  uint32_t version=0;
  uint8_t node=1,field=0,stage=0,stepIndex=1;
  void begin(uint8_t n,uint8_t j,const Profile& p){
    value=p.coeff[j];version=p.version;node=n;field=j;stage=0;stepIndex=1;
  }
  int step()const{constexpr int steps[]={1,10,100,1000,10000,100000};return steps[stepIndex];}
  void cycle(){stepIndex=(stepIndex+1)%(stage?6:4);}
  void reset(){if(stage==0)value.gain=1000;else if(stage==1)value.offset=0;}
  void change(int direction){
    if(stage>1)return;
    const int low=stage?-maxOffset[field]:1,high=stage?maxOffset[field]:5000;
    int32_t& current=stage?value.offset:value.gain;
    const int v=current+direction*step();
    current=v<low?low:(v>high?high:v);
  }
};
}

namespace farm {
inline double baseline(unsigned j,double mean){return j==2?mean*tdsFactor:mean;}
inline double corrected(unsigned j,double mean,Pair c){
  if(j==2){
    // Offset entered on the LCD and dashboard is in ppm.
    const double ec=(mean*c.gain+c.offset/tdsFactor)/1000.;
    return ec*tdsFactor;
  }
  return c.apply(mean);
}
}
