#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include <cstring>

struct FarmWifiProfile {
  String ssid,password;
  bool matches(const String& name,const String& key) const {
    return ssid==name && password==key;
  }
};
struct FarmWifiProfiles {
  static constexpr size_t limit=5;
  size_t count=0;
  FarmWifiProfile entries[limit];

  bool contains(const String& name,const String& key) const {
    for(size_t i=0;i<count;++i) if(entries[i].matches(name,key))return true;
    return false;
  }
  bool equals(const FarmWifiProfiles& other) const {
    if(count!=other.count)return false;
    for(size_t i=0;i<count;++i)
      if(!entries[i].matches(other.entries[i].ssid,other.entries[i].password))return false;
    return true;
  }
  bool add(JsonObjectConst obj){
    if(!obj["ssid"].is<const char*>() || !obj["password"].is<const char*>())return false;
    const JsonString name=obj["ssid"].as<JsonString>();
    const JsonString key=obj["password"].as<JsonString>();
    if(!name.size() || name.size()>32 || key.size()>64 ||
       strlen(name.c_str())!=name.size() || strlen(key.c_str())!=key.size())return false;
    if(contains(name.c_str(),key.c_str()))return true;
    if(count>=limit)return false;
    auto& dest=entries[count];
    dest.ssid=name.c_str();dest.password=key.c_str();
    if(dest.ssid.length()!=name.size() || dest.password.length()!=key.size())return false;
    ++count;
    return true;
  }
  // Parse into a temporary object. Apply only a complete, valid list.
  bool parse(JsonObjectConst root){
    count=0;
    if(root.isNull())return false;
    if(!root["ssid"].isNull() || !root["password"].isNull()){
      if(!add(root))return false;
    }
    if(!root["networks"].isNull()){
      if(!root["networks"].is<JsonArrayConst>())return false;
      for(JsonVariantConst v:root["networks"].as<JsonArrayConst>()){
        if(!v.is<JsonObjectConst>() || !add(v.as<JsonObjectConst>()))return false;
      }
    }
    return count>0;
  }
};
