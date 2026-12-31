// Compile the gateway's actual poll state machine against simulated board I/O.
#include "GatewayWorker.cpp"
#include "TbPayload.h"
JsonDocument lastRecord;
unsigned saved=0;
bool submitReading(JsonObjectConst d){lastRecord.set(d);saved++;return true;}
void event(const String&){}
bool cardMounted(){return true;}
unsigned queuedReadings(){return 0;}
void storageStart(){}
void storageTick(bool){}
void inspectCard(){}
const String& wifiTarget(){static String s;return s;}
uint32_t cardCapacityMiB(){return 0;}
const char* serverStatus(){return "mock";}
uint32_t serverCount(){return 0;}
bool takeRemote(RemoteRequest&){return false;}
bool tbReply(const char*,const char*){return true;}
const char* tbState(){return "mock";}

void newPoll(){
  assert(!state.busyNode);
  delay(500);
  assert(!queueManual(1,farm::Panel));
  radioTick();
  assert(state.busyNode==1);
}
void inject(farm::Packet p){
  len=farm::encode(p,incoming);rxFlags=2;radioTick();
}
farm::Packet finalFrame(){
  farm::Packet p=active.p;p.kind=farm::Reply;p.nodeSeq=1;p.nodeBoot=123;
  p.attempts=p.valid=p.goal;p.info.baud=9600;p.info.id=1;p.info.fn=3;p.info.confirmed=true;
  p.mean[4]=328.f;p.mean[5]=805.f;p.mean[6]=804.f;
  p.mean[3]=7.5f;p.mean[2]=1759.f;p.powerMode=farm::Debug;
  p.airValid=p.airAttempts=p.goal;p.airC=28.1f;p.rh=47.86f;
  p.uvEnabled=true;p.uvAttempts=p.uvValid=p.goal;
  return p;
}
int main(){
  session=0xe7491ffbu;state.boot=Boot::Done;
  state.profiles[0].coeff[4]=farm::Pair{1250,-2000};
  assert(radio.begin(true));
  // DIO1 low throughout. SPI reports TxDone, then ACK and final frame.
  schedule.start(0);nowMs=1000;radioTick();assert(active.p.origin==farm::Scheduled);assert(anyTx && nowMs-txStart>=165 && nowMs-txStart<200);
  auto ack=active.p;ack.kind=farm::Progress;
  delay(230);inject(ack);assert(state.confirmedPoll);
  delay(10000);ack.attempts=ack.valid=4;inject(ack);
  assert(state.completed==4 && !saved);
  delay(3020);auto previous=finalFrame();inject(previous);
  assert(saved==1 && !state.busyNode && lastRecord["sample_count"]==5);
  assert(lastRecord["poll_id"]=="e7491ffb-00000001" && lastRecord["probe_status"]=="ok");
  assert(lastRecord["n_ppm"]==408 && lastRecord["p_ppm"]==805 && lastRecord["k_ppm"]==804);
  assert(lastRecord["n_mg_kg"].isNull() && lastRecord["p_mg_kg"].isNull() && lastRecord["k_mg_kg"].isNull());
  assert(lastRecord["averages"][4]==328 && lastRecord["averages"][5]==805 && lastRecord["averages"][6]==804);
  assert(lastRecord["coeff_milli"][4][0]==1250 && lastRecord["coeff_milli"][4][1]==-2000);
  lastRecord["reading_id"]="rid";lastRecord["received_at_utc"]="2026-12-29T11:55:26Z";
  std::string raw,json;serializeJson(lastRecord,raw);
  assert(tb::makePayload(raw.c_str(),"rid",json));
  JsonDocument t;assert(!deserializeJson(t,json));
  assert(t["values"]["N01_status"]=="ok" && t["values"]["N01_uv_ok"]==true);
  assert(t["values"]["N01_count"]==5 && t["values"]["N01_uv_index"]==0);
  assert(t["values"]["N01_raw_n"]==328 && t["values"]["N01_n"]==408 &&
         t["values"]["N01_p"]==805 && t["values"]["N01_k"]==804);
  // Indeterminate transmission twice, no ACK. Late valid data must win.
  txFlags=0;newPoll();assert(!anyTx && anyStarted);
  delay(7001);radioTick();assert(attempts==2);
  delay(1000);inject(previous);assert(saved==1 && state.busyNode);
  delay(2250);inject(finalFrame());assert(saved==2 && lastRecord["sensor_ok"]==true);
  // All ones on SPI is not TxDone even with a stuck-high DIO1.
  high=true;txFlags=0xffff;newPoll();assert(!anyTx);
  int before=rxReads;radioTick();assert(rxReads==before);
  nowMs=deadline;radioTick();nowMs=deadline;radioTick();
  assert(saved==3 && lastRecord["probe_status"]=="tx_unconfirmed");
  assert(lastRecord["n_ppm"].isNull() && lastRecord["p_ppm"].isNull() && lastRecord["k_ppm"].isNull());
  // Definitive start failures still use the short timeout.
  high=false;startRc=-705;newPoll();assert(deadline-nowMs==2000);
  nowMs=deadline;radioTick();nowMs=deadline;radioTick();
  assert(saved==4 && lastRecord["probe_status"]=="radio_tx_error");
  // Real TxDone, no node response.
  startRc=0;txFlags=1;newPoll();
  nowMs=deadline;radioTick();nowMs=deadline;radioTick();
  assert(saved==5 && lastRecord["probe_status"]=="no_node_ack");
  // An RX restart failure must be distinct from a TX start failure.
  rxRc=-705;newPoll();nowMs=deadline;radioTick();
  assert(saved==6 && lastRecord["probe_status"]=="radio_rx_error");
  rxRc=0;assert(radio.begin(true));
  // Healthy DIO1 and a CRC error followed by a clean reply.
  high=true;newPoll();assert(anyTx);
  delay(300);readRc=-7;inject(finalFrame());assert(saved==6 && state.busyNode);
  delay(13000);readRc=0;inject(finalFrame());
  assert(saved==7 && lastRecord["sensor_ok"]==true);
  // Hardware timeout flag and millisecond rollover.
  nowMs=0xffffffc0u;txFlags=0x200;
  assert(radio.send(active.p)==RadioLink::Tx::Unconfirmed);
  assert(nowMs-txStart>=165 && nowMs-txStart<200);
  puts("Gateway regression checks passed");
}
