#pragma once
#include <Arduino.h>
struct RemoteRequest { char id[33];uint32_t arrived; char body[513]; };
bool takeRemote(RemoteRequest& request);
bool tbReply(const char* id,const char* answer);
bool tbStart(const char* host,const char* token,const char* root);
bool tbConnected();
const char* tbState();
int tbSend(const char* json);
bool tbAck(int id);
void tbReset();
