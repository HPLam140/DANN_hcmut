#pragma once
#include <Arduino.h>
// Initialized once by storageStart before networking tasks are started.
extern String farmHost, farmKey;
extern uint16_t farmPort;
