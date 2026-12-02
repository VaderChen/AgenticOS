#pragma once
#include <stdbool.h>
#include <net/if.h>
#include <netinet/in.h>

struct NetLink {
  char name[IF_NAMESIZE];
  bool carrier;
  char ipv4[INET_ADDRSTRLEN + 4], ipv6[INET6_ADDRSTRLEN + 4];
  char gateway4[INET_ADDRSTRLEN], gateway6[INET6_ADDRSTRLEN];
};

struct NetworkStatus {
  struct NetLink wifi, cable;
  char dns[256];
};

bool network_changed(void);
bool network_sample(struct NetworkStatus *out, bool details);
