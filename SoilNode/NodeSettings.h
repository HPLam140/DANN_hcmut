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

// Optional DFRobot Gravity SEN0636. No pin assignment, extra library or I2C
// traffic by default. See UV_EXPANSION.md before enabling on revised hardware.
#ifndef FARM_SEN0636
#define FARM_SEN0636 0
#endif
#ifndef FARM_UV_SDA
#define FARM_UV_SDA -1
#endif
#ifndef FARM_UV_SCL
#define FARM_UV_SCL -1
#endif
// Only for a revised board with two verified I2C pins. Never use guessed pins.
#ifndef FARM_UV_PINMAP_REVIEWED
#define FARM_UV_PINMAP_REVIEWED 0
#endif
