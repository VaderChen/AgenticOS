#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <net/if.h>
#include <netinet/in.h>

struct NetLink {
  char name[IF_NAMESIZE];
  bool carrier;
  char mac[18], subnet[INET_ADDRSTRLEN];
  unsigned speed_mbps;
  char ipv4[INET_ADDRSTRLEN + 4], ipv6[INET6_ADDRSTRLEN + 4];
  char gateway4[INET_ADDRSTRLEN], gateway6[INET6_ADDRSTRLEN];
};

struct NetworkStatus {
  struct NetLink wifi, cable;
  char dns[256];
};

struct WifiRadio {
  unsigned frequency, channel, tx_rate, center_frequency1, center_frequency2;
  int signal, noise, average_signal;
  char band[4], width[6], auth[33];
};

struct WifiStateEvents { bool watched, status, signal; };
struct WifiStateEvents network_wifi_events(uint64_t now);
bool network_changed(void);
bool network_sample(struct NetworkStatus *out, bool details);
bool network_wifi_radio(const char *interface,uint64_t boot_seconds,struct WifiRadio *out);
