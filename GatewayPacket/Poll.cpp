#include "Poll.h"
#include "Endpoint.h"
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

namespace {
QueueHandle_t incoming=nullptr, failures=nullptr;
constexpr uint32_t interval=10000;

bool validCommand(const char* id) {
  if (!id || strlen(id)!=32) return false;
  for (unsigned i=0;i<32;i++) if (!isxdigit((unsigned char)id[i])) return false;
  return true;
}

// This task never accesses the radio, the card or LCD. A repeated poll response
// cannot start another radio transaction for the same request during this boot.
void pollWorker(void*) {
  RemoteRequest last{}, failure{};
  for (;;) {
    uint32_t start=millis();
    xQueueReceive(failures,&failure,0);
    if (WiFi.status()==WL_CONNECTED) {
      WiFiClient socket;
      HTTPClient http;
      http.setConnectTimeout(1800);
      http.setTimeout(3000);
      http.setReuse(false);
      if (http.begin(socket,farmHost,farmPort,"/api/v1/poll")) {
        http.addHeader("Authorization",String("Bearer ")+farmKey);
        http.addHeader("Content-Type","application/json");
        JsonDocument d;
        d["gateway_id"]="gw-01";
        if (failure.id[0]) d["failed_id"]=failure.id;
        String payload;
        serializeJson(d,payload);
        int code=http.POST(payload);
        if (code==200 && http.getSize()>0 && http.getSize()<512) {
          JsonDocument reply;
          if (!deserializeJson(reply,http.getString())) {
            failure.id[0]=0;
            const char* id=reply["request_id"] | "";
            if (reply["command"]=="READ_NOW" && validCommand(id) && strcmp(id,last.id)) {
              RemoteRequest job{};
              strlcpy(job.id,id,sizeof(job.id));
              job.arrived=millis();
              if (xQueueSend(incoming,&job,0)==pdTRUE) {
                last=job;
                Serial.printf("[Server] READ_NOW %.8s\n",id);
              }
            }
          }
        } else Serial.printf("[Server] poll HTTP %d\n",code);
        http.end();
      }
    }
    uint32_t elapsed=millis()-start;
    vTaskDelay(pdMS_TO_TICKS(elapsed<interval?interval-elapsed:100));
  }
}
}
void startPoll() {
  incoming=xQueueCreate(1,sizeof(RemoteRequest));
  failures=xQueueCreate(1,sizeof(RemoteRequest));
  if (!incoming || !failures || xTaskCreate(pollWorker,"farmPoll",9216,nullptr,1,nullptr)!=pdPASS) {
    incoming=nullptr;
    Serial.println("[Server] poll task unavailable");
  }
}
bool takeRemote(RemoteRequest& req) {
  return incoming && xQueueReceive(incoming,&req,0)==pdTRUE;
}
void remoteFailed(const char* id) {
  if (!failures || !id || !id[0]) return;
  RemoteRequest failed{};
  strlcpy(failed.id,id,sizeof(failed.id));
  xQueueOverwrite(failures,&failed);
}
