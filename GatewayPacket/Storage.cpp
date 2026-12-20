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
#include "Schedule.h"
#include <esp_timer.h>
#include <HTTPClient.h>
#include "Endpoint.h"
#if __has_include("ServerConfig.h")
#include "ServerConfig.h"
#endif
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
constexpr size_t RECORD_LIMIT = 1536, RAM_SLOTS = 8, LOG_SLOTS = 24;
Preferences prefs;
bool prefsReady, card, cardKnown, configMissingLogged;
String sdSsid, sdPass, savedSsid, savedPass, currentSsid, currentPass;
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
bool readWifiPath(const char* path,String& ssid, String& pass) {
  File f = SD.open(path);
  if (!f || f.size() > 1024) return false;
  JsonDocument d;
  if (deserializeJson(d, f) || !d["ssid"].is<const char*>() ||
      !d["password"].is<const char*>()) return false;
  ssid = d["ssid"].as<String>(); pass = d["password"].as<String>();
  return profileValid(ssid, pass);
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
  if (!mkdirIfMissing("/readings")) event("readings_directory_unavailable");
  String s, p;
  if (readWifiPath(CONFIG,s,p)) {
    configMissingLogged=false;
    if (s != sdSsid || p != sdPass) {
      sdSsid = s; sdPass = p;
      candidate = 0; retryAt = millis();
      if (s != currentSsid || p != currentPass) {
        WiFi.disconnect(false, false); attempting = connected = false;
      }
      event("sd_wifi_config_loaded");
    }
  } else {
    if (sdSsid.length() && currentSsid==sdSsid && currentPass==sdPass) {
      WiFi.disconnect(false,false); attempting=connected=false;
      retryAt=millis(); candidate=0;
    }
    sdSsid=""; sdPass="";
    if (!configMissingLogged) event("sd_wifi_missing_or_invalid_using_flash");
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
  constexpr size_t count = 2;
  while (candidate < count) {
    size_t i = candidate++;
    String s = i == 0 ? sdSsid : savedSsid;
    String p = i == 0 ? sdPass : savedPass;
    if (!profileValid(s,p) || (i && s == sdSsid && p == sdPass)) continue;
    currentSsid = s; currentPass = p;
    WiFi.begin(s.c_str(),p.c_str()); attempting = true; attemptAt = now;
    event(i == 0 ? "wifi_try_sd" : "wifi_try_flash"); return;
  }
  candidate = 0; retryAt = now + NET_PAUSE;
}
bool saveReading(const Record& r) {
  String dir = "/readings/" + r.day;
  if (!card || !mkdirIfMissing("/readings") || !mkdirIfMissing(dir) ||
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
Schedule schedule;
Record latest;
String priorityPath, scheduledPath;
uint64_t retrySchedule=0;
uint64_t monotonicMs() { return uint64_t(esp_timer_get_time())/1000; }

bool queueRecord(const Record& r, bool urgent) {
  if (saveReading(r)) {
    String& path=urgent?priorityPath:scheduledPath;
    path="/readings/"+r.day+"/pending/"+r.id+".json";
    return true;
  }
  if (ramCount==RAM_SLOTS) { event("upload_queue_full id="+r.id); return false; }
  ram[(ramHead+ramCount++)%RAM_SLOTS]=r;
  event("reading_queued_in_ram id="+r.id);
  return true;
}
bool queueScheduled(uint64_t now) {
  if (!queueRecord(latest,false)) { retrySchedule=now+2000; return false; }
  schedule.queued(now);
  Serial.printf("[Schedule] queued %s, next in 300 s\n",latest.id.c_str());
  latest=Record{};
  return true;
}
void scheduledTick() {
  const uint64_t now=monotonicMs();
  if (now>=retrySchedule && schedule.ready(now)) queueScheduled(now);
}
bool logLocal(const Record& r) {
  String dir="/readings/"+r.day;
  if (!card || !mkdirIfMissing(dir)) return false;
  File f=SD.open((dir+"/local.jsonl").c_str(),FILE_APPEND);
  if (!f) return false;
  const String line=r.json+"\n";
  bool ok=f.print(line)==line.length();
  f.close();
  return ok;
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
  if (measureJson(d)>RECORD_LIMIT) { event("reading_oversize"); return false; }
  serializeJson(d,r.json);
  if (values["trigger"]=="requested") return queueRecord(r,true);
  const uint64_t now=monotonicMs();
  latest=r;
  schedule.observe(now);
  if (schedule.ready(now)) return queueScheduled(now);
  if (card && !logLocal(r)) { event("local_log_failed id="+r.id); return false; }
  return true;
}

// The I/O worker is the only task that touches the SD card, RAM queue and LCD state.
// Transfer ownership of a single bounded buffer through two one-slot queues.
namespace {
QueueHandle_t jobs=nullptr, replies=nullptr;
char body[RECORD_LIMIT+1], ackId[33];
bool sending=false, fromRam=false;
String sourceFile;
File days, pending;
uint32_t nextScan=0, nextTry=0, confirmed=0;
const char* report="Waiting for data";

void resetScan() {
  pending.close();
  days.close();
}
int sendBody() {
  WiFiClient client;
  HTTPClient http;
  http.setConnectTimeout(1800);
  http.setTimeout(3000);
  http.setReuse(false);
  if (!http.begin(client, farmHost,farmPort, "/api/v1/readings")) return -1;
  http.addHeader("Content-Type","application/json");
  http.addHeader("Authorization",String("Bearer ")+farmKey);
  int code=http.POST((uint8_t*)body,strlen(body));
  if (code==200 || code==201) {
    JsonDocument d;
    if (http.getSize()<1 || http.getSize()>256 || deserializeJson(d,http.getString()) ||
        strcmp(d["reading_id"] | "",ackId) ||
        strcmp(d["status"] | "",code==201?"saved":"duplicate")) code=-100;
  }
  http.end();
  return code;
}
void networkWorker(void*) {
  uint8_t go;
  for (;;) {
    if (xQueueReceive(jobs,&go,portMAX_DELAY)==pdTRUE) {
      int code=sendBody();
      xQueueSend(replies,&code,portMAX_DELAY);
    }
  }
}
void uploadStart() {
  jobs=xQueueCreate(1,sizeof(uint8_t));
  replies=xQueueCreate(1,sizeof(int));
  if (!jobs || !replies || xTaskCreate(networkWorker,"farmPOST",10240,nullptr,1,nullptr)!=pdPASS) {
    jobs=nullptr;
    report="Uploader failed";
    event("http_task_failed");
  }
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
  if (!days) days=SD.open("/readings");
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
  if (deserializeJson(d,body) || id!=(d["reading_id"] | "")) return false;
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
  if (!jobs) return;
  if (sending) {
    int code;
    if (xQueueReceive(replies,&code,0)!=pdTRUE) return;
    sending=false;
    if (code==201 || code==200) {
      bool ok=false;
      if (fromRam) {
        if (ramCount && ram[ramHead].id==ackId) { removeHead(); ok=true; }
      } else ok=archiveFile();
      if (ok) ++confirmed;
      report=ok?"Last upload OK":"Check SD archive";
      event(String("http_ack ")+code+" id="+ackId+(ok?"":" archive_failed"));
      nextTry=now+(ok?250:3000);
    } else {
      report=code==401?"Check upload key":code==409?"ID conflict":
             code==400?"Bad reading":"Retry in 5 s";
      event(String("http_error ")+code+" id="+ackId);
      nextTry=now+5000;
    }
    return;
  }
  if (!connected || !due(now,nextTry)) return;
  nextTry=now+80;
  fromRam=ramCount>0;
  if (fromRam) {
    const Record& r=ram[ramHead];
    r.json.toCharArray(body,sizeof(body));
    r.id.toCharArray(ackId,sizeof(ackId));
  } else if (!card || (!priorityPath.length() && !scheduledPath.length() && !due(now,nextScan)) || !nextFile()) return;
  uint8_t go=1;
  sending=xQueueSend(jobs,&go,0)==pdTRUE;
  if (sending) report="Uploading...";
}
}
const char* serverStatus() { return report; }
uint32_t serverCount() { return confirmed; }

String farmHost, farmKey;
uint16_t farmPort=8000;
static bool configureEndpoint(){
  if(card && SD.exists("/config/server.json")){
    File f=SD.open("/config/server.json");
    JsonDocument d;
    if(!f || f.size()>512 || deserializeJson(d,f))return false;
    farmHost=d["host"] | "";
    farmPort=d["port"] | 0;
    farmKey=d["key"] | "";
  } else {
#if __has_include("ServerConfig.h")
    farmHost=FARM_HOST;farmPort=FARM_PORT;farmKey=FARM_KEY;
#else
    return false;
#endif
  }
  IPAddress ip;
  if(!ip.fromString(farmHost) || farmPort!=8000 || farmKey.length()!=48)return false;
  if(!(ip[0]==10 || (ip[0]==172 && ip[1]>=16 && ip[1]<=31) || (ip[0]==192 && ip[1]==168)))return false;
  for(size_t i=0;i<48;i++)if(!isxdigit((unsigned char)farmKey[i]))return false;
  return true;
}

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
  if(configureEndpoint()){
    event("server="+farmHost+":"+farmPort);
    uploadStart();
  } else {
    farmHost="";farmKey="";
    report="Check server.json";
    event("Server disabled: use /config/server.json or build with ServerConfig.h");
  }
  flushLogs();
}
void storageTick(bool busy) {
  networkTick();
  if (busy) return; // Avoid SD latency while timing a downlink ACK.
  const uint32_t now=millis();
  static uint32_t check=0, flush=0;
  if (now-check>=10000) { check=now; inspectCard(); }
  scheduledTick();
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
