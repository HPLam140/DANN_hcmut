#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "Packet.h"

enum class Boot { Profile, WifiWait, WifiResult, SdCheck, SdResult, RadioInit, NodeWait, NodeResult, Done };
enum class Action { Sample, LedOn, LedOff };
enum class Status { Idle, Queued, Waiting, SentError, NoRadio, Timeout, Fresh, SensorError, LedOn, LedOff };
struct Request { Action action; uint32_t ticket, issued; };
struct Sample { farm::Packet p; uint64_t seen; };
constexpr unsigned historyLimit=12;
struct GatewayState {
  Boot boot;
  bool wifi, bootWifiOK, card, radio, nodeAtBoot, busy;
  char ssid[33], ip[16], bootName[33], bootIP[16], storage[21];
  int rssi;
  unsigned queued, count;
  uint32_t capacityMiB, uploads;
  char serverMessage[21],endpoint[22];
  uint64_t lastNode;
  uint32_t ticket;
  Status liveStatus, ledStatus;
  Sample samples[historyLimit]; // newest first
};
extern QueueHandle_t updates, requests;
uint64_t uptimeSeconds();
void gatewayWorker(void*);
