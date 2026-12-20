#pragma once
#include <Arduino.h>
struct RemoteRequest { char id[33]; uint32_t arrived; };
void startPoll();
bool takeRemote(RemoteRequest& request);
void remoteFailed(const char* id);
