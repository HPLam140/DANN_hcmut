#pragma once
#include "Soil.h"
#include <ArduinoJson.h>
inline void addSoil(JsonDocument& d,const soil::Frame& s) {
  d["sensor"]="SOIL7";
  d["profile"]=s.name();
  d["profile_verified"]=s.confirmed;
  d["probe_status"]=soil::label(s.code);
  d["modbus_exception"]=s.exception;
  d["modbus_id"]=s.id;d["modbus_fn"]=s.fn;d["baud"]=s.baud;
  if(s.code==soil::OK || s.code==soil::RANGE) {
    JsonArray raw=d["raw_words"].to<JsonArray>();
    for(auto w:s.w)raw.add(w);
  } else d["raw_words"]=nullptr;
  if(s.code==soil::OK){
    d["soil_temp_c"]=s.temp10()/10.0;
    d["moisture_pct"]=s.w[0]/10.0;
    d["ec_us_cm"]=s.w[2]; d["ph"]=s.ph100()/100.0;
    d["n_mg_kg"]=s.w[4];d["p_mg_kg"]=s.w[5];d["k_mg_kg"]=s.w[6];
  } else {
    const char* keys[]={"soil_temp_c","moisture_pct","ec_us_cm","ph","n_mg_kg","p_mg_kg","k_mg_kg"};
    for(const char* k:keys)d[k]=nullptr;
  }
}
