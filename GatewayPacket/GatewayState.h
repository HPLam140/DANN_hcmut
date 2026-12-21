#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "FarmLogic.h"
enum class Boot { Profile, WifiWait, WifiResult, SdCheck, SdResult, RadioInit, NodeResult, Done };
enum class Action { Sample, Save };
struct Request {
  Action action=Action::Sample;
  uint32_t ticket=0,issued=0;
  uint8_t node=1,field=0;
  farm::Pair value{};
  uint32_t version=0;
};
struct Latest {
  uint64_t seen=0;
  uint32_t sequence=0,version=0;
  float raw[7]{},corrected[7]{};
  uint8_t valid=0,goal=0,origin=0;
  bool ok=false;
  uint8_t airCount=0,mode=0;
  uint32_t wakes=0;
  float airC=0,rh=0;
  char airStatus[16]{},uvStatus[16]{};
  float uvIndex=0,uvMv=0;
  uint8_t uvRisk=0,uvCount=0;
  char status[21]{};
};
struct HistoryItem { uint8_t node=0; Latest reading{}; };
struct GatewayState {
  Boot boot;
  bool wifi,bootWifiOK,card,radio;
  char ssid[33],ip[16],bootName[33],bootIP[16],storage[21];
  int rssi;
  unsigned queued;
  uint32_t capacityMiB,uploads;
  char serverMessage[21],endpoint[22],notice[21];
  uint32_t ticket;
  uint8_t busyNode=0,waitingNode=0;
  bool confirmedPoll=false;
  uint8_t completed=0,attempt=0;
  HistoryItem history[12]{};
  Latest latest[farm::maxNodes]{};
  farm::Profile profiles[farm::maxNodes]{};
};
extern QueueHandle_t updates,requests;
uint64_t uptimeSeconds();
void gatewayWorker(void*);
