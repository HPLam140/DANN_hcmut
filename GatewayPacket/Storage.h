#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
void event(const String& msg);
bool submitReading(JsonObjectConst values);
bool cardMounted();
unsigned queuedReadings();
void storageStart();
void storageTick(bool busy);

void inspectCard();
const String& wifiTarget();
uint32_t cardCapacityMiB();
const char* serverStatus();
uint32_t serverCount();
