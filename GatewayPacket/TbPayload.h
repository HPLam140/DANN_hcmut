#pragma once
#include <ArduinoJson.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <string>
#include "FarmLogic.h"

namespace tb {
constexpr char topic[] = "v1/devices/me/telemetry";
constexpr char rpcPrefix[] = "v1/devices/me/rpc/request/";
constexpr char rpcFilter[] = "v1/devices/me/rpc/request/+";

// Convert the existing YYYY-MM-DDThh:mm:ssZ gateway timestamp, without relying
// on the laptop timezone or availability of timegm in embedded C libraries.
inline bool epochMs(const char* s, int64_t &out) {
  int year, month, day, hour, minute, second;
  if (!s || strlen(s)!=20 || s[19]!='Z' ||
      sscanf(s,"%4d-%2d-%2dT%2d:%2d:%2dZ",&year,&month,&day,&hour,&minute,&second)!=6 ||
      year<2021 || year>2099 || month<1 || month>12 || day<1 ||
      hour<0 || hour>23 || minute<0 || minute>59 || second<0 || second>59) return false;
  int days=0;
  for(int y=1970;y<year;++y) days+=365+(y%4==0);
  int lengths[]={31,28+(year%4==0),31,30,31,30,31,31,30,31,30,31};
  if(day>lengths[month-1]) return false;
  for(int i=1;i<month;++i) days+=lengths[i-1];
  out=(((int64_t(days+day-1)*24+hour)*60+minute)*60+second)*1000;
  return true;
}

inline bool makePayload(const char* raw, const char* expected, std::string& out) {
  out.clear();
  JsonDocument record, result;
  if (deserializeJson(record, raw) ||
      strcmp(record["reading_id"] | "",expected) ||

      !record["sensor_ok"].is<bool>()) return false;
  const char* node=record["node_id"] | "";
  if(strlen(node)!=7 || strncmp(node,"node-",5) || node[5]<'0' ||node[5]>'9'||node[6]<'0'||node[6]>'9')return false;
  unsigned number=(node[5]-'0')*10+node[6]-'0';
  if(!farm::validNode(number))return false;
  const bool soil=record["sensor"]=="SOIL7";
  if (!soil && record["sensor"]!="DHT11") return false;
  const bool good=record["sensor_ok"].as<bool>();
  const bool dated=!record["received_at_utc"].isNull();
  JsonObject v;
  if (dated) {
    int64_t timestamp;
    if (!epochMs(record["received_at_utc"] | "",timestamp)) return false;
    result["ts"]=timestamp;
    v=result["values"].to<JsonObject>();
  } else {
    v=result.to<JsonObject>();
  }
  const char* status = good ? (soil && !(record["profile_verified"] | false) ? "unverified":"ok")
                            : (record["probe_status"] | "sensor_error");
  std::string quality=status;
  if (!dated) quality+="_undated";
  if(record["format"]==3){
    if(!soil)return false;
    char prefix[10];snprintf(prefix,sizeof(prefix),"N%02u_",number);
    const std::string root(prefix);
    v[root+"status"]=quality;
    v[root+"source"]=record["trigger"];
    v[root+"poll"]=record["poll_id"];
    v[root+"seq"]=record["sequence"];
    v[root+"count"]=record["sample_count"];
    v[root+"cal"]=record["cal_version"];
    if(record["uv_status"].is<const char*>()){
      v[root+"uv_status"]=record["uv_status"];
      if(record["uv_count"].is<int>())v[root+"uv_count"]=record["uv_count"];
      const int goal=record["target_count"] | 0;
      const int attempts=record["uv_attempts"] | -1;
      if(attempts>=0)v[root+"uv_attempts"]=attempts;
      // Older SD records may not carry attempts. A malformed UV section
      // must never produce a false zero or drop the soil and air channels.
      const bool uvOk=record["uv_status"]=="ok" && farm::validCount(goal) &&
          record["uv_count"].is<int>() && record["uv_count"].as<int>()==goal &&
          (record["uv_attempts"].isNull() || (attempts>=goal && attempts<=goal+farm::retrySamples)) &&
          record["uv_index"].is<double>() && record["uv_mv"].is<double>() && record["uv_risk"].is<int>() &&
          farm::uvInRange(record["uv_index"].as<float>(),record["uv_mv"].as<float>(),record["uv_risk"].as<int>());
      v[root+"uv_ok"]=uvOk;
      if(!uvOk && record["uv_status"]=="ok")v[root+"uv_status"]="invalid";
      if(uvOk){
        v[root+"uv_index"]=record["uv_index"];
        v[root+"uv_mv"]=record["uv_mv"];
        v[root+"uv_risk"]=record["uv_risk"];
      }
    }
    // RSSI and SNR describe the final node reply as received at the gateway.
    if(record["rssi_dbm"].is<double>())v[root+"rssi_dbm"]=record["rssi_dbm"];
    if(record["snr_db"].is<double>())v[root+"snr_db"]=record["snr_db"];
    if(record["radio_attempts"].is<int>())v[root+"radio_attempts"]=record["radio_attempts"];
    // Pre-upgrade SD records lack these keys. Preserve their original data.
    if(record["air_status"].is<const char*>()){
      v[root+"air_status"]=record["air_status"];
      v[root+"air_count"]=record["air_count"];
      if(!record["node_mode"].isNull())v[root+"mode"]=record["node_mode"];
      if(!record["wake_count"].isNull())v[root+"wakes"]=record["wake_count"];
      if(record["air_status"]=="ok" && record["air_temp_c"].is<double>() &&
          record["rh_pct"].is<double>() && record["air_count"].as<int>()==record["target_count"].as<int>()){
        v[root+"air_temp"]=record["air_temp_c"];
        v[root+"rh"]=record["rh_pct"];
      }
    }
    if(good){
      JsonObjectConst row=record.as<JsonObjectConst>();
      for(unsigned j=0;j<farm::fields;++j){
        // Older v3 files in the SD queue used mass-based mg/kg field names.
        // Read them without rescaling. A present but invalid new value must fail.
        const char* key=farm::columns[j];
        if(j>=4 && j<=6 && row[key].isUnbound()){
          static constexpr const char* legacyNpk[]={"n_mg_kg","p_mg_kg","k_mg_kg"};
          key=legacyNpk[j-4];
        }
        JsonVariantConst val=row[key];
        auto rawMean=row["averages"][j];
        if(!val.is<double>() || !rawMean.is<double>())return false;
        v[root+farm::keys[j]]=val.as<double>();
        v[root+"raw_"+farm::keys[j]]=rawMean.as<double>();
      }
    }
    if(result.overflowed())return false;
    serializeJson(result,out);
    return !out.empty() && out.size()<1536;
  }
  // Keep existing v2 SD backlog readable.
  if(number!=1)return false;
  v["N01_status"]=quality.c_str();
  if(good) {
    const char* src[]={"soil_temp_c","moisture_pct","ec_us_cm","ph","n_mg_kg","p_mg_kg","k_mg_kg",
                       "temp_c","rh_pct"};
    const char* dst[]={"N01_temp","N01_moisture","N01_ec","N01_ph","N01_n","N01_p","N01_k",
                       "N01_air_temp","N01_rh"};
    for (int i=soil?0:7; i<(soil?7:9); ++i) {
      if(!record[src[i]].is<double>()) return false;
      v[dst[i]]=record[src[i]];
    }
  }
  if (result.overflowed()) return false;
  serializeJson(result,out);
  return !out.empty() && out.size()<512;
}

inline bool rpcId(const char* bytes, size_t count, char (&id)[33]) {
  const size_t offset=sizeof(rpcPrefix)-1;
  if (!bytes || count<=offset || count>offset+32 || memcmp(bytes,rpcPrefix,offset)) return false;
  for (size_t i=offset;i<count;i++) if (bytes[i]<'0'||bytes[i]>'9') return false;
  memcpy(id,bytes+offset,count-offset);
  id[count-offset]=0;
  return true;
}
}
