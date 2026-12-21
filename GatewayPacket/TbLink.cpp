// ESP-IDF 5.x ESP-MQTT, included in the target Arduino-ESP32 3.x core.
// No SD, SPI or radio calls are made in the MQTT task.
#include "TbLink.h"
#include "TbPayload.h"
#include <mqtt_client.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <atomic>

namespace {
esp_mqtt_client_handle_t client=nullptr;
QueueHandle_t acks=nullptr, requestsIn=nullptr;
std::atomic<bool> online{false};
std::atomic<bool> subscribed{false};
bool respond(const char* id,const char* reply){
  if(!client || !online.load())return false;
  char topic[80];
  snprintf(topic,sizeof(topic),"v1/devices/me/rpc/response/%s",id);
  return esp_mqtt_client_enqueue(client,topic,reply,0,0,0,true)>=0;
}
void receiveCommand(esp_mqtt_event_handle_t e) {
  RemoteRequest r{};
  if(!e->topic || !e->data || e->current_data_offset!=0 || e->data_len<=0 ||
     e->data_len>512 || e->data_len!=e->total_data_len ||
     !tb::rpcId(e->topic,e->topic_len,r.id))return;
  r.arrived=millis();
  memcpy(r.body,e->data,e->data_len);
  if(xQueueSend(requestsIn,&r,0)!=pdTRUE)
    respond(r.id,R"({"accepted":false,"reason":"busy"})");
}
void onEvent(void*, esp_event_base_t, int32_t id, void* raw) {
  auto e=static_cast<esp_mqtt_event_handle_t>(raw);
  switch(id) {
    case MQTT_EVENT_CONNECTED:
      online.store(true);
      Serial.println("[TB] MQTT connected");
      if (esp_mqtt_client_subscribe(e->client,tb::rpcFilter,1)<0)
        Serial.println("[TB] RPC subscribe failed");
      break;
    case MQTT_EVENT_SUBSCRIBED:
      subscribed.store(true);
      Serial.println("[TB] RPC subscribed");
      break;
    case MQTT_EVENT_ERROR:
      Serial.println("[TB] MQTT error. Check region, token, CA, clock and port 8883");
      break;
    case MQTT_EVENT_DISCONNECTED:
      online.store(false);
      subscribed.store(false);
      Serial.println("[TB] reconnect pending");
      break;
    case MQTT_EVENT_PUBLISHED:
      xQueueSend(acks,&e->msg_id,0);
      break;
    case MQTT_EVENT_DATA:
      receiveCommand(e);
      break;
    default: break;
  }
}
}
bool takeRemote(RemoteRequest& request) {
  return requestsIn && xQueueReceive(requestsIn,&request,0)==pdTRUE;
}
bool tbReply(const char* id,const char* answer){return respond(id,answer);}
bool tbConnected(){ return online.load(); }
const char* tbState(){
  return online.load() ? (subscribed.load()?"MQTT online":"MQTT, RPC pending") : "MQTT connecting";
}
void tbReset() {
  if(client) {
    esp_mqtt_client_destroy(client);
    client=nullptr;
  }
  if(acks) xQueueReset(acks);
  online.store(false);
  subscribed.store(false);
}
bool tbStart(const char* host, const char* token, const char* root) {
  if(client) return true;
  if(!acks) acks=xQueueCreate(4,sizeof(int));
  if(!requestsIn) requestsIn=xQueueCreate(4,sizeof(RemoteRequest));
  if(!acks || !requestsIn) return false;
  esp_mqtt_client_config_t cfg{};
  cfg.broker.address.hostname=host;
  cfg.broker.address.port=8883;
  cfg.broker.address.transport=MQTT_TRANSPORT_OVER_SSL;
  cfg.broker.verification.certificate=root;
  cfg.credentials.username=token;
  cfg.session.keepalive=60;
  cfg.network.reconnect_timeout_ms=15000;
  cfg.network.timeout_ms=10000;
  cfg.task.stack_size=8192;
  client=esp_mqtt_client_init(&cfg);
  if(!client) return false;
  if(esp_mqtt_client_register_event(client,static_cast<esp_mqtt_event_id_t>(ESP_EVENT_ANY_ID),
                                   onEvent,nullptr)!=ESP_OK || esp_mqtt_client_start(client)!=ESP_OK){
    tbReset();
    return false;
  }
  return true;
}
int tbSend(const char* json) {
  if(!client || !online.load()) return -1;
  return esp_mqtt_client_enqueue(client,tb::topic,json,strlen(json),1,0,true);
}
bool tbAck(int id) {
  int received;
  while(acks && xQueueReceive(acks,&received,0)==pdTRUE)
    if(received==id) return true;
  return false;
}
