#include "../GatewayPacket/TbPayload.h"
#include "../GatewayPacket/UvRecord.h"
#include <cassert>
#include <iostream>
size_t fixture(uint8_t*,int);
void busTests();

static size_t maxRecord=0,maxPayload=0;
JsonDocument telemetry(JsonDocument& d){
  std::string raw,payload;
  serializeJson(d,raw);
  assert(!d.overflowed() && raw.size()<=2304);
  assert(tb::makePayload(raw.c_str(),"0123456789abcdef0123456789abcdef",payload));
  assert(payload.size()<1536);
  maxRecord=std::max(maxRecord,raw.size());maxPayload=std::max(maxPayload,payload.size());
  JsonDocument t;assert(!deserializeJson(t,payload));
  return t;
}
int main(){
  busTests();
  // A five-minute poll, its progress frame and its cached response must
  // share the same request ID. Other addresses or sequences must fail.
  {
    farm::Scheduler plan;plan.start(0);
    assert(plan.claim(999)==0 && plan.claim(1000)==1);
    assert(plan.claim(300999)==0 && plan.claim(301000)==1);
    farm::Packet poll,atNode,atGateway;
    poll.session=5;poll.sequence=42;
    uint8_t frame[farm::maxBytes];
    assert(farm::encode(poll,frame)==16);
    assert(!farm::decode(frame,16,2,atNode));
    assert(farm::decode(frame,16,1,atNode) && farm::samePoll(poll,atNode));
    atNode.kind=farm::Progress;
    assert(farm::encode(atNode,frame)==18);
    assert(farm::decode(frame,18,0,atGateway) && farm::samePoll(atGateway,poll));
    assert(!farm::match(atGateway,poll));
    atNode.kind=farm::Reply;
    assert(farm::match(atNode,poll));
    ++poll.sequence;
    assert(!farm::match(atNode,poll));
  }
  uint8_t bytes[farm::maxBytes]{};
  for(int i=0;i<=10;++i){
    const size_t n=fixture(bytes,i);
    assert(n==size_t(i==4?80:i==5?66:92));
    farm::Packet p;
    assert(farm::decode(bytes,n,0,p));
    assert(!farm::decode(bytes,n-1,0,p));
    if(i==0){
      assert(p.uvMv==1027 && p.uvIndex==3 && p.uvRisk==1);
      assert(p.mean[2]==1759 && p.mean[3]==7.5f);
      // Recorded Modbus response: 328, 805, 804 mg/kg = the same numbers in ppm.
      assert(p.mean[4]==328 && p.mean[5]==805 && p.mean[6]==804);
      assert(!farm::decode(bytes,n,2,p));
    }
    const bool received=i!=10;
    const bool good=received && farm::complete(p);
    JsonDocument d;
    d["node_id"]="node-01";d["sensor"]="SOIL7";d["format"]=3;
    d["reading_id"]="0123456789abcdef0123456789abcdef";d["received_at_utc"]="2026-12-29T10:00:00Z";
    d["sensor_ok"]=good;d["target_count"]=p.goal;d["sample_count"]=p.valid;
    d["poll_id"]="12345678-00000001";d["trigger"]="scheduled";d["sequence"]=p.nodeSeq;
    d["profile_verified"]=true;d["cal_version"]=1;d["radio_attempts"]=1;
    if(received){
      d["rssi_dbm"]=-105.5;d["snr_db"]=-8.25;d["air_count"]=p.airValid;
      d["air_status"]=farm::airStatus(p);d["air_temp_c"]=p.airC;d["rh_pct"]=p.rh;
    }
    // Include ancillary fields from a populated gateway record to check
    // space in the SD queue as well as the MQTT serialization.
    d["gateway_id"]="gw-01";d["tds_factor"]=farm::tdsFactor;
    d["probe_status"]=good?"ok":"no_reply";d["node_ack"]=received;
    d["progress_valid"]=p.valid;d["poll_ms"]=123456;d["radio_attempts"]=1;
    d["request_id"]="12345678901234567890123456789012";
    if(received){
      d["attempts"]=p.attempts;d["node_boot"]=4294967295u;d["wake_count"]=4294967295u;
      d["profile"]=p.info.name();d["modbus_exception"]=0;d["modbus_id"]=1;
      d["modbus_fn"]=3;d["baud"]=9600;d["node_mode"]=farm::modeLabel(p.powerMode);
      d["air_attempts"]=p.airAttempts;
    }
    if(good)d["ec_us_cm"]=p.mean[2];
    if(good)for(unsigned j=0;j<7;++j){
      d["coeff_milli"][j][0]=1000;d["coeff_milli"][j][1]=0;
      d[farm::columns[j]]=farm::corrected(j,p.mean[j],{});
      d["averages"][j]=farm::baseline(j,p.mean[j]);
    }
    farm::writeUvRecord(d,received?&p:nullptr);
    auto t=telemetry(d);
    assert(t["ts"].is<int64_t>());
    auto v=t["values"].as<JsonObjectConst>();
    const char *expected[]={"ok","incomplete","ok","ok","disabled","legacy","ok","ok","ok","no_data","no_result"};
    assert(v["N01_uv_status"]==expected[i]);
    const bool ok=!strcmp(expected[i],"ok");
    assert(v["N01_uv_ok"].is<bool>() && v["N01_uv_ok"]==ok);
    assert(v["N01_uv_index"].is<double>()==ok && v["N01_uv_risk"].is<int>()==ok &&
           v["N01_uv_mv"].is<double>()==ok);
    assert(v["N01_temp"].is<double>()==good);
    for(auto key:{"N01_n","N01_p","N01_k","N01_raw_n","N01_raw_p","N01_raw_k"})
      assert(v[key].is<double>()==good);
    assert(v["N01_air_temp"].is<double>()==(received && i!=5));
    if(received)assert(v["N01_rssi_dbm"]==-105.5 && v["N01_snr_db"]==-8.25);
    else assert(v["N01_rssi_dbm"].isNull());
    if(i==7)assert(v["N01_uv_index"]==0);
    if(i==0){
      assert(v["N01_uv_mv"]==1027 && v["N01_uv_index"]==3 && v["N01_uv_risk"]==1);
      assert(v["N01_n"]==328 && v["N01_p"]==805 && v["N01_k"]==804);
      assert(v["N01_raw_n"]==328 && v["N01_raw_p"]==805 && v["N01_raw_k"]==804);
      assert(fabs(v["N01_tds_ppm"].as<double>()-1125.76)<0.001);
      // A firmware upgrade may leave a mix of v2, v3 and ppm records on the SD card.
      JsonDocument pending=d;
      pending.remove("n_ppm");pending.remove("p_ppm");pending.remove("k_ppm");
      pending["n_mg_kg"]=328;pending["p_mg_kg"]=805;pending["k_mg_kg"]=804;
      auto prior=telemetry(pending);
      assert(prior.as<JsonVariantConst>()==t.as<JsonVariantConst>());
      pending["format"]=2;
      auto old2=telemetry(pending);
      assert(old2["values"]["N01_n"]==328 && old2["values"]["N01_p"]==805 &&
             old2["values"]["N01_k"]==804 && old2["values"]["N01_ec"]==1759);
      pending["format"]=3;
      pending["n_ppm"]=0;pending["p_ppm"]=0.25;pending["k_ppm"]=1999;
      auto mixed=telemetry(pending);
      assert(mixed["values"]["N01_n"]==0 && mixed["values"]["N01_p"]==0.25 &&
             mixed["values"]["N01_k"]==1999);
      std::string invalid,payload;
      pending["n_ppm"]=nullptr;
      serializeJson(pending,invalid);
      assert(!tb::makePayload(invalid.c_str(),"0123456789abcdef0123456789abcdef",payload));
      pending.remove("n_ppm");pending.remove("n_mg_kg");invalid.clear();
      serializeJson(pending,invalid);
      assert(!tb::makePayload(invalid.c_str(),"0123456789abcdef0123456789abcdef",payload));
      d["node_id"]="node-12";
      auto node12=telemetry(d);
      assert(node12["values"]["N12_uv_index"]==3 && node12["values"]["N01_uv_index"].isNull());
      assert(node12["values"]["N12_n"]==328 && node12["values"]["N12_p"]==805 &&
             node12["values"]["N12_k"]==804 && node12["values"]["N01_n"].isNull());
      d["node_id"]="node-01";
      d["uv_mv"]=4000;
      auto bad=telemetry(d);assert(bad["values"]["N01_uv_status"]=="invalid");
      assert(bad["values"]["N01_uv_mv"].isNull() && bad["values"]["N01_temp"].is<double>());
      d.remove("uv_status");d.remove("received_at_utc");
      auto old=telemetry(d);assert(old["N01_temp"].is<double>() && old["N01_uv_ok"].isNull());
      bytes[83]=5;assert(!farm::decode(bytes,n,0,p));
      bytes[83]=1;farm::put32(bytes+84,0x7fc00000);assert(!farm::decode(bytes,n,0,p));
      farm::put32(bytes+84,0x41a80000);assert(!farm::decode(bytes,n,0,p));
    }
  }
  std::cout<<"PASS: bus faults, Modbus, 11 reply/timeout cases, SD JSON and ThingsBoard payloads. Fixture maxima "
           <<maxRecord<<" / "<<maxPayload<<" bytes.\n";
}
