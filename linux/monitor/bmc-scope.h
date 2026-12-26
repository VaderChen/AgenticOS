#pragma once

#include <arpa/inet.h>
#include <stdbool.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

struct BmcScope {
  char bind[INET6_ADDRSTRLEN];
  char sources[16][INET6_ADDRSTRLEN];
  unsigned count;
};

static inline bool bmc_ip_text(const char *text) {
  struct in6_addr ipv6;
  struct in_addr ipv4;
  return inet_pton(AF_INET,text,&ipv4) == 1 || inet_pton(AF_INET6,text,&ipv6) == 1;
}

static inline bool bmc_parse_scope(char *text,unsigned requested_port,unsigned *pid,
                                  uint64_t *start,struct BmcScope *scope) {
  unsigned port;
  int offset = 0;
  if (sscanf(text,"v1\t%u\t%" SCNu64 "\t%u\t%n",pid,start,&port,&offset) != 3 ||
      !offset || port != requested_port) return false;
  char *bind = text+offset;
  char *sources = strchr(bind,'\t');
  if (!sources) return false;
  *sources++ = 0;
  if (!bmc_ip_text(bind)) return false;
  struct BmcScope parsed = {0};
  snprintf(parsed.bind,sizeof parsed.bind,"%s",bind);
  for (char *address = sources; address;) {
    char *next = strchr(address,',');
    if (next) *next++ = 0;
    if (parsed.count == sizeof parsed.sources / sizeof parsed.sources[0] ||
        !bmc_ip_text(address)) return false;
    snprintf(parsed.sources[parsed.count++],sizeof parsed.sources[0],"%s",address);
    address = next;
  }
  *scope = parsed;
  return true;
}
