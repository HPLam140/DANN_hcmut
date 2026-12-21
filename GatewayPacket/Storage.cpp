// Arduino-ESP32 3.3.12. Only gatewayWorker accesses the SD card.
// The default SPI object belongs to the LoRa radio on GPIO 18, 19, 23.
#include <Arduino.h>
#include <ArduinoJson.h>
#include <WiFi.h>


#include <Preferences.h>
#include <SPI.h>
#include <SD.h>
#include <esp_system.h>
#include <time.h>

#include "Storage.h"
#include "WifiProfiles.h"

#include <esp_timer.h>
#include "TbLink.h"
#include "TbPayload.h"
namespace { void resetScan(); }
constexpr char GATEWAY_ID[]="gw-01";
// Credentials come from SD or the last working profile in NVS.
constexpr int SD_CS = 33;
namespace {
constexpr int cardSck=13, cardMiso=34, cardMosi=4;
constexpr uint32_t cardHz=4000000;
SPIClass cardSPI(HSPI);
bool cardBusReady=false;

bool mountCard() {
  // Start HSPI before SD.begin(). Keep the same bus through all remounts.
  // GPIO34 is input only. It receives data from the SD module's DO/MISO.
  if (!cardBusReady) {
    pinMode(SD_CS,OUTPUT);
    digitalWrite(SD_CS,HIGH);
    if (!cardSPI.begin(cardSck,cardMiso,cardMosi,SD_CS)) {
      cardSPI.end();
      Serial.println("[SD] HSPI setup failed");
      return false;
    }
    cardBusReady=true;
    Serial.printf("[SD] HSPI SCK=%d MISO=%d MOSI=%d CS=%d\n",
                  cardSck,cardMiso,cardMosi,SD_CS);
    Serial.println("[LoRa] VSPI SCK=18 MI=19 MO=23 NSS=27");
  }
  digitalWrite(SD_CS,HIGH);
  return SD.begin(SD_CS,cardSPI,cardHz,"/sd",5,false);
}
} // namespace
constexpr uint32_t NET_WAIT = 15000, NET_PAUSE = 30000;
constexpr size_t RECORD_LIMIT = 2304, RAM_SLOTS = 8, LOG_SLOTS = 24;
Preferences prefs;
bool prefsReady, card, cardKnown, configMissingLogged;
FarmWifiProfiles sdProfiles;
String savedSsid, savedPass, currentSsid, currentPass;
size_t candidate;
uint32_t attemptAt, retryAt;
bool attempting, connected;
struct Record { String day, id, json; };
Record ram[RAM_SLOTS];
size_t ramHead, ramCount;
String logs[LOG_SLOTS];
size_t logHead, logCount;
unsigned long lostLogs;

bool due(uint32_t now, uint32_t deadline) {
  return int32_t(now - deadline) >= 0;
}
bool clockValid() { return time(nullptr) > 1609459200; }
String stamp(bool day) {
  if (!clockValid()) return day ? "undated" : String("uptime_ms=") + millis();
  time_t t = time(nullptr);
  if (day) t += 7 * 3600;  // Vietnam farm date; event timestamps are UTC.
  struct tm utc;
  gmtime_r(&t, &utc);
  char buf[24];
  strftime(buf, sizeof(buf), day ? "%Y%m%d" : "%Y-%m-%dT%H:%M:%SZ", &utc);
  return String(buf);
}
void event(const String& msg) {
  String line = stamp(false) + " " + msg;
  Serial.println(line);
  if (logCount == LOG_SLOTS) {
    logHead = (logHead + 1) % LOG_SLOTS;
    --logCount;
    ++lostLogs;
  }
  logs[(logHead + logCount++) % LOG_SLOTS] = line;
}
bool mkdirIfMissing(const String& path) {
  return SD.exists(path.c_str()) || SD.mkdir(path.c_str());
}
void flushLogs() {
  if (!card || !logCount) return;
  if (!mkdirIfMissing("/logs")) return;
  File current = SD.open("/logs/gateway.log", FILE_READ);
  bool rotate = current && current.size() >= 128 * 1024;
  current.close();
  if (rotate) {
    if (SD.exists("/logs/previous.log")) SD.remove("/logs/previous.log");
    SD.rename("/logs/gateway.log", "/logs/previous.log");
  }
  File f = SD.open("/logs/gateway.log", FILE_APPEND);
  if (!f) return;
  if (lostLogs) {
    String note = stamp(false) + " dropped_old_debug_events=" + String(lostLogs) + "\n";
    if (f.print(note) != note.length()) return;
    lostLogs = 0;
  }
  while (logCount) {
    String line = logs[logHead] + "\n";
    if (f.print(line) != line.length()) break;
    logHead = (logHead + 1) % LOG_SLOTS;
    --logCount;
  }
  f.close();
}
bool profileValid(const String& ssid, const String& pass) {
  return ssid.length() && ssid.length() <= 32 && pass.length() <= 64;
}
bool readWifiPath(const char* path,FarmWifiProfiles& next) {
  File f=SD.open(path);
  if(!f || f.size()>4096)return false;
  JsonDocument d;
  if(deserializeJson(d,f))return false;
  f.close();
  return next.parse(d.as<JsonObjectConst>());
}
constexpr char CONFIG[] = "/config/wifi.json";
uint32_t capacityMiB;
uint32_t cardCapacityMiB() { return capacityMiB; }
void inspectCard() {
  // Probe the card physically before trusting cached filesystem metadata.
  static uint8_t sector[512];
  if (!card || !SD.readRAW(sector,0)) {
    resetScan();
    SD.end();
    bool wasMounted = card;
    card = mountCard();
    capacityMiB = card ? uint32_t(SD.cardSize() / (1024ULL * 1024)) : 0;
    if (!cardKnown || card != wasMounted) {
      event(card ? "sd_mounted" : "sd_unavailable");
    }
    cardKnown = true;
  }
  if (!card) { configMissingLogged=false; return; }  // Keep active SD credentials in RAM.
  if (!mkdirIfMissing("/tbreadings")) event("readings_directory_unavailable");
  FarmWifiProfiles next;
  if(readWifiPath(CONFIG,next)){
    configMissingLogged=false;
    if(!sdProfiles.equals(next)){
      sdProfiles=next;
      candidate=0;retryAt=millis();
      if(!sdProfiles.contains(currentSsid,currentPass)){
        WiFi.disconnect(false,false);attempting=connected=false;
      }
      event(String("sd_wifi_profiles=")+unsigned(sdProfiles.count));
    }
  }else{
    // Keep a previously validated list during a transient read failure.
    if(!configMissingLogged) event(sdProfiles.count ?
        "sd_wifi_invalid_using_ram":"sd_wifi_missing_or_invalid_using_flash");
    configMissingLogged=true;
  }
}
void rememberWorking() {
  if (!prefsReady || (currentSsid == savedSsid && currentPass == savedPass)) return;
  JsonDocument d; d["ssid"] = currentSsid; d["password"] = currentPass;
  String value; serializeJson(d, value);
  if (prefs.putString("lastgood", value)) {
    savedSsid = currentSsid; savedPass = currentPass;
  } else event("flash_backup_write_failed");
}
void networkTick() {
  uint32_t now = millis();
  if (WiFi.status() == WL_CONNECTED && uint32_t(WiFi.localIP())!=0) {
    if (!connected) {
      event(String("wifi_dhcp_ip=")+WiFi.localIP().toString());
      rememberWorking();
    }
    connected = true; attempting = false; return;
  }
  if (connected) { event("wifi_disconnected"); connected = false; candidate = 0; retryAt = now; }
  if (attempting) {
    if (now - attemptAt < NET_WAIT) return;
    WiFi.disconnect(false, false); attempting = false;
    event("wifi_attempt_timeout");
  }
  if (!due(now, retryAt)) return;
  while(candidate<=sdProfiles.count){
    const size_t i=candidate++;
    const bool flash=(i==sdProfiles.count);
    const String& s=flash?savedSsid:sdProfiles.entries[i].ssid;
    const String& p=flash?savedPass:sdProfiles.entries[i].password;
    if(!profileValid(s,p) || (flash && sdProfiles.contains(s,p)))continue;
    currentSsid=s;currentPass=p;
    WiFi.begin(s.c_str(),p.c_str());attempting=true;attemptAt=now;
    if(flash)event("wifi_try_flash");
    else event(String("wifi_try_sd_")+unsigned(i+1));
    return;
  }
  candidate = 0; retryAt = now + NET_PAUSE;
}
bool saveReading(const Record& r) {
  String dir = "/tbreadings/" + r.day;
  if (!card || !mkdirIfMissing("/tbreadings") || !mkdirIfMissing(dir) ||
      !mkdirIfMissing(dir + "/pending") || !mkdirIfMissing(dir + "/sent")) return false;
  String base = dir + "/pending/" + r.id;
  if (SD.exists((base+".json").c_str()) || SD.exists((dir+"/sent/"+r.id+".json").c_str())) return true;
  String tmp = base + ".tmp";
  File f = SD.open(tmp.c_str(), FILE_WRITE);
  if (!f) return false;
  bool wrote = f.print(r.json) == r.json.length();
  f.close();
  if (!wrote) return false;
  return SD.rename(tmp.c_str(), (base + ".json").c_str());
}
namespace {
String priorityPath, scheduledPath;
bool queueRecord(const Record& r, bool urgent) {
  if (saveReading(r)) {
    String& path=urgent?priorityPath:scheduledPath;
    path="/tbreadings/"+r.day+"/pending/"+r.id+".json";
    return true;
  }
  if (ramCount==RAM_SLOTS) { event("upload_queue_full id="+r.id); return false; }
  ram[(ramHead+ramCount++)%RAM_SLOTS]=r;
  event("reading_queued_in_ram id="+r.id);
  return true;
}
}
bool submitReading(JsonObjectConst values) {
  if (!values["node_id"].is<const char*>()) return false;
  JsonDocument d; d.set(values);
  uint8_t randomBytes[16]; esp_fill_random(randomBytes, sizeof(randomBytes));
  char id[33];
  for (int i=0;i<16;++i) snprintf(id+i*2,3,"%02x",randomBytes[i]);
  Record r; r.id=id; r.day=stamp(true);
  d["reading_id"]=r.id; d["gateway_id"]=GATEWAY_ID;
  if (clockValid()) d["received_at_utc"]=stamp(false);
  else { d["received_at_utc"]=nullptr; d["received_uptime_ms"]=millis(); }
  if (d.overflowed() || measureJson(d)>RECORD_LIMIT) { event("reading_oversize"); return false; }
  if(serializeJson(d,r.json)!=measureJson(d))return false;
  return queueRecord(r, !(values["trigger"]=="scheduled"));
}

// The I/O worker owns all file handles. ESP-MQTT copies each message into
// its outbox. Archive exactly one source record on a matching QoS 1 PUBACK.
namespace {
String broker, token, caPem;
char body[RECORD_LIMIT+1], ackId[33];
bool sending=false, fromRam=false, configured=false, started=false;
String sourceFile;
File days, pending;
uint32_t nextScan=0, nextTry=0, confirmed=0, sendAt=0, retryStart=0;
int messageId=-1;
const char* report="Waiting for data";

void resetScan() {
  pending.close();
  days.close();
}
bool validId(const String& id) {
  if (id.length()!=32) return false;
  for (int i=0;i<32;++i) if (!isxdigit((unsigned char)id[i])) return false;
  return true;
}
bool loadRecord(const String& file);
// Advance one directory entry per step. Keep malformed files for manual inspection.
bool nextFile() {
  if (priorityPath.length()) {
    String path=priorityPath;
    priorityPath="";
    if (loadRecord(path)) return true;
  }
  if (scheduledPath.length()) {
    String path=scheduledPath;
    scheduledPath="";
    if (loadRecord(path)) return true;
  }
  if (!days) days=SD.open("/tbreadings");
  if (!days) { nextScan=millis()+3000; return false; }
  if (!pending) {
    bool directory=false;
    String day=days.getNextFileName(&directory);
    if (!day.length()) { resetScan(); nextScan=millis()+2000; return false; }
    if (directory && SD.exists((day+"/pending").c_str())) pending=SD.open((day+"/pending").c_str());
    return false;
  }
  String file=pending.getNextFileName();
  if (!file.length()) { pending.close(); return false; }
  return loadRecord(file);
}
bool loadRecord(const String& file) {
  if (!file.endsWith(".json")) return false;
  String id=file.substring(file.lastIndexOf('/')+1,file.length()-5);
  if (!validId(id)) return false;
  File f=SD.open(file.c_str(),FILE_READ);
  if (!f || !f.size() || f.size()>RECORD_LIMIT) return false;
  size_t n=f.size();
  if (f.read((uint8_t*)body,n)!=n) return false;
  body[n]=0;
  JsonDocument d;
  if (deserializeJson(d,static_cast<const char*>(body)) || id!=(d["reading_id"] | "")) return false;
  sourceFile=file;
  id.toCharArray(ackId,sizeof(ackId));
  return true;
}
void removeHead() {
  ram[ramHead]=Record{};
  ramHead=(ramHead+1)%RAM_SLOTS;
  --ramCount;
}
bool archiveFile() {
  if (!card) return false;
  String dir=sourceFile.substring(0,sourceFile.lastIndexOf("/pending/"))+"/sent";
  String dest=dir+"/"+ackId+".json";
  if (!mkdirIfMissing(dir) || SD.exists(dest.c_str())) return false;
  // The card might have changed while the Wi-Fi request was in progress.
  File f=SD.open(sourceFile.c_str());
  if (!f || f.size()!=strlen(body)) return false;
  String check=f.readString();
  f.close();
  return check==body && SD.rename(sourceFile.c_str(),dest.c_str());
}
void uploadTick(uint32_t now) {
  if (!configured) return;
  if (!started) {
    if(!connected || !due(now,retryStart)) return;
    if(!clockValid()) { report="Waiting for NTP"; return; }
    started=tbStart(broker.c_str(),token.c_str(),caPem.c_str());
    if(!started) { report="MQTT init failed"; retryStart=now+15000; return; }
    report="Waiting for data";
  }
  if (sending) {
    if (tbAck(messageId)) {
      sending=false;
      bool ok=false;
      if (fromRam) {
        if (ramCount && ram[ramHead].id==ackId) { removeHead(); ok=true; }
      } else ok=archiveFile();
      if(ok) ++confirmed;
      report=ok?"Last PUBACK OK":"Check SD archive";
      event(String("tb_puback id=")+ackId+(ok?"":" archive_failed"));
      nextTry=now+(ok?1200:10000);
    } else if(now-sendAt>=90000 && connected) {
      // Clear an expired or unacknowledged outbox before retrying from SD.
      tbReset();
      sending=started=false;
      report="PUBACK timeout";
      retryStart=millis()+15000;
      event("tb_ack_timeout");
    }
    return;
  }
  if (!connected || !tbConnected() || !due(now,nextTry)) return;
  nextTry=now+80;
  fromRam=ramCount>0;
  if (fromRam) {
    const Record& r=ram[ramHead];
    r.json.toCharArray(body,sizeof(body));
    r.id.toCharArray(ackId,sizeof(ackId));
  } else if (!card || (!priorityPath.length() && !scheduledPath.length() && !due(now,nextScan)) || !nextFile()) return;
  std::string payload;
  if(!tb::makePayload(body,ackId,payload)) {
    report="Check queued record";
    event(String("tb_bad_record id=")+ackId);
    nextTry=now+5000;
    return;
  }
  messageId=tbSend(payload.c_str());
  sending=messageId>0;
  sendAt=now;
  report=sending?"Waiting for PUBACK":"MQTT retry";
  if(!sending) nextTry=now+5000;
}
bool configureEndpoint() {
  if(!card) return false;
  File f=SD.open("/config/thingsboard.json",FILE_READ);
  JsonDocument d;
  if(!f || !f.size() || f.size()>512 || deserializeJson(d,f)) return false;
  f.close();
  broker=d["host"] | "";
  token=d["token"] | "";
  if((broker!="mqtt.thingsboard.cloud" && broker!="mqtt.eu.thingsboard.cloud") ||
     token.length()<8 || token.length()>128 || token=="REPLACE_ME") return false;
  for(size_t i=0;i<token.length();i++) if(token[i]<33 || token[i]>126) return false;
  File cert=SD.open("/config/tb-cloud-root-ca.pem",FILE_READ);
  if(!cert || !cert.size() || cert.size()>16384) return false;
  caPem=cert.readString();
  return caPem.indexOf("-----BEGIN CERTIFICATE-----")>=0 &&
         caPem.indexOf("-----END CERTIFICATE-----")>=0;
}
}
const char* serverStatus() { return report; }
uint32_t serverCount() { return confirmed; }

void storageStart() {
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);
  prefsReady=prefs.begin("farmgw",false);
  if (prefsReady) {
    JsonDocument d;
    if (!deserializeJson(d,prefs.getString("lastgood","{}"))) {
      savedSsid=d["ssid"] | ""; savedPass=d["password"] | "";
    }
  }
  configTime(0,0,"pool.ntp.org","time.google.com");
  event("gateway_started");
  inspectCard();
  configured=configureEndpoint();
  if(configured) event("tb_host="+broker);
  else {
    report="Check TB config";
    event("TB disabled. Check /config/thingsboard.json and /config/tb-cloud-root-ca.pem, then reboot");
  }
  flushLogs();
}
void storageTick(bool busy) {
  networkTick();
  if (busy) return; // Avoid SD writes during the LoRa exchange.
  const uint32_t now=millis();
  static uint32_t check=0, flush=0;
  if (now-check>=10000) { check=now; inspectCard(); }

  uploadTick(now);
  if (now-flush<1000) return;
  flush=now;
  if (ramCount && card && !(sending && fromRam) && saveReading(ram[ramHead])) {
    removeHead();
  }
  flushLogs();
}
bool cardMounted() { return card; }
unsigned queuedReadings() { return ramCount; }

const String& wifiTarget() { return currentSsid; }
