#pragma once
enum {WL_CONNECTED};
struct Ip {operator uint32_t(){return 1;}String toString(){return {};}};
struct Net {int status(){return 1;}Ip localIP(){return {};}int RSSI(){return -50;}String SSID(){return {};}};
inline Net WiFi;
