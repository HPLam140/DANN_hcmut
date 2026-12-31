#pragma once
#include <Arduino.h>
#include <RadioLib.h>
#include "Packet.h"

// Both sketches need the same modulation settings. TX is conducted power,
// not ERP. Check antenna gain and feed loss before changing this value.
namespace farmRF {
constexpr int8_t txDbm=10;
constexpr uint8_t sf=9;
constexpr uint8_t cr=5;  // 4/5
constexpr uint16_t preamble=8;
constexpr uint32_t hz=921400000UL, bw=125000UL;
constexpr uint8_t sync=0x12;
}

// Construct with this board's SPI instance; the caller owns SPI.begin().
class RadioLink {
  const int irq;
  Module pins;
  SX1262 radio;
  bool active=false;
  uint32_t lastCheck=0;
  uint8_t badFlags=0;
  uint32_t lastFault=0,faultCount=0;
  void rxFault(const char* reason,bool dio,uint32_t flags,int length=-1,int rc=0){
    ++faultCount;
    if(faultCount>1 && millis()-lastFault<1000)return;
    lastFault=millis();
    Serial.printf("[RFdiag] %s DIO1=%d irq=0x%04lx len=%d rc=%d total=%lu\n",
      reason,int(dio),(unsigned long)flags,length,rc,(unsigned long)faultCount);
  }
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
  bool begin(bool boostRx=false) {
#if RADIOLIB_VERSION_MAJOR >= 8
    ConfigLoRa_t config{};
    config.frequency = farmRF::hz;
    config.bandwidth = farmRF::bw;
    config.spreadingFactor = farmRF::sf;
    config.codingRate = farmRF::cr;
    config.syncWord = farmRF::sync;
    config.power = farmRF::txDbm;
    config.preambleLength = farmRF::preamble;
    radio.tcxoVoltage = RadioLibTCXOVoltage_t::VoltageNone;  // Ra-01SH crystal
    int16_t rc = radio.begin(config);
#else
    // RadioLib 7.x uses MHz and kHz in its positional initialization API.
    int16_t rc = radio.begin(farmRF::hz/1e6f, farmRF::bw/1e3f, farmRF::sf, farmRF::cr,
                           farmRF::sync, farmRF::txDbm, farmRF::preamble, 0.0);
#endif
    if (rc==0) rc=radio.setDio2AsRfSwitch(true);
    if (rc!=0) { active=false; Serial.printf("[LoRa] init failed %d\n",rc); return false; }
    // Enable higher RX current only on the externally powered gateway.
    if(boostRx){
      rc=radio.setRxBoostedGainMode(true);
      if(rc!=0)Serial.printf("[LoRa] RX boost failed %d, using default gain\n",rc);
    }
    Serial.printf("[LoRa] %.3f MHz SF%u BW%lu CR4/%u TX=%d dBm RX=%s\n",
      farmRF::hz/1e6,unsigned(farmRF::sf),(unsigned long)farmRF::bw,unsigned(farmRF::cr),
      int(farmRF::txDbm),boostRx && !rc?"boost":"default");
    Serial.println("[RFdiag] N01 IRQ check enabled");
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
    // Node diagnostic build, RadioLib 8. Sample the IRQ register on
    // DIO1 too. Never restart for a pin edge alone during an in-flight RX.
    const uint32_t now=millis();
    if(!afterWake && !asserted && now-lastCheck<100)return false;
    lastCheck=now;
    const uint32_t flags=radio.getIrqFlags();
    if(flags==0xffffu || flags==0xffffffffUL){
      rxFault("irq_all_ones",asserted,flags);
      if(++badFlags>=3){
        badFlags=0;active=false;
        Serial.println("[RFdiag] invalid IRQ x3, waiting for radio reinit");
      }
      return false;
    }
    badFlags=0;
    if(!(flags & 0x0002u)){ // SX1262 RxDone
      if(flags & 0x0260u){ // timeout, header error, CRC error
        listen();
        rxFault("rx_error_no_done",asserted,flags);
      }else if(asserted){
        rxFault("dio_without_done",asserted,flags);
      }
      return false;
    }
    const size_t len=radio.getPacketLength();
    // Only 16-byte gateway requests are valid at this node. Do not read
    // arbitrary RX buffer contents after an invalid length. startReceive
    // clears the SX1262 IRQ flags in RadioLib 8.
    if(len!=farm::pollBytes){
      listen();
      rxFault("unexpected_length",asserted,flags,int(len));
      return false;
    }
    uint8_t b[farm::pollBytes]={};
    const int16_t rc=radio.readData(b,sizeof b);
    if(rc==0){rssi=radio.getRSSI();snr=radio.getSNR();}
    listen();
    if(rc!=0){
      rxFault("read_error",asserted,flags,int(len),rc);
      return false;
    }
    if(!asserted && !afterWake)Serial.printf("[RF] RX by SPI only, check DIO1 GPIO%d\n",irq);
    if(!farm::decode(b,len,address,out)){
      if(len>=6 && len<=sizeof b && b[0]=='F' && b[1]=='G' && b[5]!=address)return false;
      Serial.printf("[RF] rejected frame len=%u version=%d kind=%d\n",
        unsigned(len),len>=3?int(b[2]):-1,len>=4?int(b[3]):-1);
      return false;
    }
    return true;
  }
};
