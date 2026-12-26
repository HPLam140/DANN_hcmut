#pragma once
#include <stdint.h>
constexpr uint8_t NODE_NUMBER = 1; // Each node needs a unique number, 1..12.
constexpr bool START_AWAKE = true; // true = DEBUG until "normal" or "sleep"
constexpr uint32_t USB_SETUP_MS = 120000; // used when START_AWAKE is false
constexpr uint32_t WAKE_MS = 2000; // RTC timer. Keep LoRa in continuous RX.
constexpr uint8_t AIR_PIN = 0; // DHT11 DATA, pulled up to 3.3 V
constexpr bool AIR_ENABLED = true; // false skips DHT acquisition on soil-only nodes
constexpr uint32_t AIR_INTERVAL_MS = 2500;
static_assert(NODE_NUMBER>=1 && NODE_NUMBER<=12,"Use a unique node number 1..12");
static_assert(WAKE_MS>=250 && WAKE_MS<=3000,"Choose a 250..3000 ms wake interval");
static_assert(AIR_INTERVAL_MS>=2500 && AIR_INTERVAL_MS<=3000,"DHT11 needs separate conversions");

// DFRobot Gravity SEN0636 UV sensor, I2C mode (board switch = I2C), address 0x23.
// WeAct ESP32-C3 wiring: VCC->3V3, GND->GND, D/R (SDA)->GPIO2, C/T (SCL)->GPIO8.
// No extra library. Set FARM_SEN0636 to 0 to remove all UV code and I2C traffic.
#ifndef FARM_SEN0636
#define FARM_SEN0636 1
#endif
#ifndef FARM_UV_SDA
#define FARM_UV_SDA 2
#endif
#ifndef FARM_UV_SCL
#define FARM_UV_SCL 8
#endif
// Confirms the two pins above were checked against the board pin map.
#ifndef FARM_UV_PINMAP_REVIEWED
#define FARM_UV_PINMAP_REVIEWED 1
#endif
