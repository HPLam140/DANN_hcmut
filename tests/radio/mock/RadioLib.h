#pragma once
#include "SPI.h"
#define RADIOLIB_VERSION_MAJOR 8
#define RADIOLIB_ERR_NONE 0
#define RADIOLIB_SX126X_IRQ_TIMEOUT 0x0200
#define RADIOLIB_SX126X_IRQ_TX_DONE 0x0001
enum {MSBFIRST,SPI_MODE0};
struct SPISettings{SPISettings(int,int,int){}};
struct Module{Module(int cs,int irq,int rst,int busy,Bus&,SPISettings){
  assert(cs==27 && irq==26 && rst==14 && busy==25);
}};
enum class RadioLibTCXOVoltage_t { VoltageNone };
struct ConfigLoRa_t {unsigned frequency,bandwidth,spreadingFactor,codingRate,syncWord,preambleLength;int power;};
inline int startRc=0,rxRc=0,rxReads=0,readRc=0;
inline unsigned txFlags=1,rxFlags=0,txStart=0,len=0;
inline bool txActive=false;
inline uint8_t incoming[92]{};
struct SX1262 {
  SX1262(Module*){}
  RadioLibTCXOVoltage_t tcxoVoltage;
  int startReceive(){rxFlags=0;return rxRc;}
  int begin(ConfigLoRa_t c){assert(c.spreadingFactor==9 && c.frequency==921400000 && c.power==10);return 0;}
  int setDio2AsRfSwitch(bool){return 0;}
  int setRxBoostedGainMode(bool){return 0;}
  int standby(){return 0;}
  int startTransmit(const uint8_t*,size_t n){
    assert(n==16);txStart=millis();txActive=!startRc;return startRc;
  }
  int finishTransmit(){txActive=false;return 0;}
  unsigned getIrqFlags(){return txActive?(millis()-txStart>=165?txFlags:0):rxFlags;}
  size_t getPacketLength(){return len;}
  int readData(uint8_t* b,size_t n){assert(n==len && len<=92);++rxReads;memcpy(b,incoming,n);return readRc;}
  float getRSSI(){return -40;}
  float getSNR(){return 11.25;}
};
