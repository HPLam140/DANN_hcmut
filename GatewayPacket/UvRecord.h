#pragma once
#include <ArduinoJson.h>
#include "Packet.h"

namespace farm {
// The main sensor_ok flag describes the soil probe only. A UV average
// remains useful if the soil or DHT11 sensor was unavailable this poll.
inline const char* writeUvRecord(JsonDocument& d,const Packet* reply){
  const char* status=reply?uvStatus(*reply):"no_result";
  d["uv_status"]=status;
  d["uv_count"]=reply && reply->uvEnabled?reply->uvValid:0;
  d["uv_attempts"]=reply && reply->uvEnabled?reply->uvAttempts:0;
  if(reply && reply->uvEnabled && reply->uvValid==reply->goal){
    d["uv_index"]=reply->uvIndex;
    d["uv_mv"]=reply->uvMv;
    d["uv_risk"]=reply->uvRisk;  // highest reported risk, not an average
  }
  return status;
}
}
