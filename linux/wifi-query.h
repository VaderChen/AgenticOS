#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { WIFI_NAME_BYTES = 33 };
bool wifi_decode_ssid(const char *input,char decoded[WIFI_NAME_BYTES]);
enum WifiQueryEvent {
  WIFI_LIST,
  WIFI_LIST_END,
  WIFI_NETWORK,
  WIFI_SCAN_STARTED,
  WIFI_SCAN_DONE,
  WIFI_QUERY_ERROR,
  WIFI_QUERY_CANCELED
};
typedef void (*WifiQueryCallback)(enum WifiQueryEvent event, const char *ssid);
bool wifi_query_poll(bool active, uint64_t now, WifiQueryCallback notify);
