#pragma once
#include <Arduino.h>
#include <RadioLib.h>
#include "Packet.h"

// Construct with this board's SPI instance; the caller owns SPI.begin().
class RadioLink {
  const int irq;
  Module pins;
  SX1262 radio;
  bool active=false;
  uint32_t lastCheck=0;
  uint8_t badFlags=0;
  bool listen() {
    int16_t rc=radio.startReceive();
    active=rc==RADIOLIB_ERR_NONE;
    if (!active) Serial.printf("[LoRa] RX start failed %d\n",rc);
    return active;
  }
public:
  float rssi=0, snr=0;
  RadioLink(int cs,int dio1,int rst,int busy):
    irq(dio1),pins(cs,dio1,rst,busy,SPI,SPISettings(2000000,MSBFIRST,SPI_MODE0)),radio(&pins) {}
  bool ready() const { return active; }
  bool begin() {
#if RADIOLIB_VERSION_MAJOR >= 8
    ConfigLoRa_t config{};
    config.frequency = 921400000UL;  // Hz
    config.bandwidth = 125000UL;     // Hz
    config.spreadingFactor = 7;
    config.codingRate = 5;           // 4/5
    config.syncWord = 0x12;
    config.power = 2;                // dBm
    config.preambleLength = 8;
    radio.tcxoVoltage = RadioLibTCXOVoltage_t::VoltageNone;  // Ra-01SH crystal
    int16_t rc = radio.begin(config);
#else
    // RadioLib 7.x uses MHz and kHz in its positional initialization API.
    int16_t rc = radio.begin(921.4, 125.0, 7, 5, 0x12, 2, 8, 0.0);
#endif
    if (rc==0) rc=radio.setDio2AsRfSwitch(true);
    if (rc!=0) { active=false; Serial.printf("[LoRa] init failed %d\n",rc); return false; }
    return listen();
  }
  bool send(const farm::Packet& p) {
    if (!active) return false;
    uint8_t b[farm::maxBytes]; size_t length=farm::encode(p,b);
    int16_t rc=radio.transmit(b,length);
    if (rc!=0) Serial.printf("[LoRa] TX failed %d\n",rc);
    bool rx=listen();
    return rc==0 && rx;
  }
  bool receive(uint8_t address,farm::Packet& out,bool afterWake=false) {
    if(!active)return false;
    // Read the radio before any RX restart. Reinitializing here would
    // discard a poll buffered while the processor was asleep.
    const bool asserted=digitalRead(irq);
#if RADIOLIB_VERSION_MAJOR >= 8
    if(afterWake || !asserted){
      if(!afterWake && millis()-lastCheck<100)return false;
      lastCheck=millis();
      const uint32_t flags=radio.getIrqFlags();
      if(flags==0xffff || flags==0xffffffffUL){
        if(++badFlags>=3){badFlags=0;active=false;}
        return false;
      }
      badFlags=0;
      // SX1262 GetIrqStatus bit 1 is RxDone. CRC errors go to readData.
      if(!(flags&0x0002u)){
        if(asserted || (flags&0x0260u))listen();
        return false;
      }
      if(!asserted && !afterWake)Serial.printf("[RF] RX by SPI only, check DIO1 GPIO%d\n",irq);
    }
#else
    if(!asserted)return false;
#endif
    uint8_t b[farm::maxBytes];
    size_t len=radio.getPacketLength();
    int16_t rc=radio.readData(b,len > sizeof(b) ? sizeof(b) : (len ? len : 1));
    if (rc==0) { rssi=radio.getRSSI(); snr=radio.getSNR(); }
    listen();
    if(rc!=0){
      Serial.printf("[RF] read error %d len=%u\n",rc,unsigned(len));return false;
    }
    if(!farm::decode(b,len,address,out)){
      if(len>=6 && len<=sizeof b && b[0]=='F' && b[1]=='G' && b[5]!=address)return false;
      Serial.printf("[RF] rejected frame len=%u version=%d kind=%d\n",
        unsigned(len),len>=3?int(b[2]):-1,len>=4?int(b[3]):-1);
      return false;
    }
    return true;
  }
};
