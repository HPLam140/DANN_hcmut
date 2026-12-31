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
    badFlags=0;
#if RADIOLIB_VERSION_MAJOR >= 8
    Serial.println("[RF] Gateway SPI TX/RX confirmation enabled");
#endif
    return listen();
  }
  enum class Tx { NotStarted, Unconfirmed, Done };
  Tx send(const farm::Packet& p) {
    if(!active)return Tx::NotStarted;
    uint8_t b[farm::maxBytes];
    const size_t length=farm::encode(p,b);
#if RADIOLIB_VERSION_MAJOR >= 8
    // Blocking transmit() waits on DIO1 alone and clears the IRQ on timeout.
    // Check the SX1262 status BEFORE finishTransmit(), even if GPIO26 stays low.
    int16_t rc=radio.standby();
    if(rc==RADIOLIB_ERR_NONE)rc=radio.startTransmit(b,length);
    if(rc!=RADIOLIB_ERR_NONE){
      listen();
      Serial.printf("[LoRa] TX start failed %d\n",rc);
      return Tx::NotStarted;
    }
    // A 16-byte SF9 poll takes about 165 ms. Bound even a dead SPI bus.
    const uint32_t started=millis();
    bool done=false,byPin=false;
    uint32_t flags=0;
    do {
      flags=radio.getIrqFlags();
      if(flags!=0xffffu && flags!=0xffffffffUL){
        if(flags & RADIOLIB_SX126X_IRQ_TIMEOUT)break;
        if(flags & RADIOLIB_SX126X_IRQ_TX_DONE){
          done=true;
          byPin=digitalRead(irq);
          break;
        }
      }
      delay(2);
    } while(uint32_t(millis()-started)<1500u);
    rc=radio.finishTransmit();
    // Arm RX before logging. The node may begin its ACK just 35 ms later.
    listen();
    if(rc!=RADIOLIB_ERR_NONE)Serial.printf("[LoRa] TX cleanup failed %d\n",rc);
    if(!done){
      Serial.printf("[LoRa] TX unconfirmed irq=0x%04lx, waiting for reply\n",(unsigned long)flags);
      return Tx::Unconfirmed;
    }
    if(!byPin)Serial.printf("[RF] TX done by SPI only, check DIO1 GPIO%d\n",irq);
    return Tx::Done;
#else
    int16_t rc=radio.transmit(b,length);
    listen();
    if(rc==RADIOLIB_ERR_NONE)return Tx::Done;
    Serial.printf("[LoRa] TX failed %d\n",rc);
    return rc==RADIOLIB_ERR_TX_TIMEOUT?Tx::Unconfirmed:Tx::NotStarted;
#endif
  }
  bool receive(uint8_t address,farm::Packet& out,bool afterWake=false) {
    if(!active)return false;
    // Read the radio before any RX restart. Reinitializing here would
    // discard a poll buffered while the processor was asleep.
    const bool asserted=digitalRead(irq);
#if RADIOLIB_VERSION_MAJOR >= 8
    // An open or stuck DIO1 can read high too. Require RxDone over SPI.
    {
      if(!afterWake && !asserted && millis()-lastCheck<50)return false;
      lastCheck=millis();
      const uint32_t flags=radio.getIrqFlags();
      if(flags==0xffff || flags==0xffffffffUL){
        if(++badFlags>=3){badFlags=0;active=false;}
        return false;
      }
      badFlags=0;
      // SX1262 GetIrqStatus bit 1 is RxDone. CRC errors go to readData.
      if(!(flags&0x0002u)){
        if(flags&0x0260u)listen();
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
