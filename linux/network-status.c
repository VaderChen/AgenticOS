#define _GNU_SOURCE
#include "network-status.h"
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <inttypes.h>
#include <limits.h>
#include <linux/rtnetlink.h>
#include <net/if_arp.h>
#include <netpacket/packet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/inotify.h>
#include <unistd.h>

static long radio_value(const char *text,long low,long high) {
  char *end;
  long value=strtol(text,&end,10);
  return end!=text && !*end && value>=low && value<=high ? value : 0;
}

static void network_wifi_details(const char *interface,uint64_t stamp,struct WifiRadio *radio) {
  FILE *file = fopen("/run/agenticos-wifi-link-details","r");
  if (!file) return;
  char record[128], *rest=record, *fields[6], time[21];
  bool read=fgets(record,sizeof record,file) && fgetc(file)==EOF;
  fclose(file);
  if (!read) return;
  char *newline=strchr(record,'\n');
  if (!newline) return;
  *newline=0;
  for (size_t i=0; i<sizeof fields/sizeof *fields; ++i)
    if (!(fields[i]=strsep(&rest,"\t"))) return;
  snprintf(time,sizeof time,"%" PRIu64,stamp);
  if (rest || strcmp(fields[0],"v1") || strcmp(fields[1],time) || strcmp(fields[2],interface)) return;
  radio->average_signal=(int)radio_value(fields[3],-127,-1);
  radio->center_frequency1=(unsigned)radio_value(fields[4],1,99999);
  radio->center_frequency2=(unsigned)radio_value(fields[5],1,99999);
}

bool network_wifi_radio(const char *interface,uint64_t boot_seconds,struct WifiRadio *out) {
  if (!*interface) return false;
  FILE *file = fopen("/run/agenticos-wifi-link","r");
  if (!file) return false;
  char version[3], name[16], extra[2];
  uint64_t stamp;
  struct WifiRadio sample;
  memset(&sample,0,sizeof sample);
  int n = fscanf(file,"%2s %20" SCNu64 " %15s %5u %3s %3u %5s %4d %4d %5u %32s %1s",
                 version,&stamp,name,&sample.frequency,sample.band,&sample.channel,sample.width,
                 &sample.signal,&sample.noise,&sample.tx_rate,sample.auth,extra);
  fclose(file);
  if (n != 11 || strcmp(version,"v1") || strcmp(name,interface) || stamp > boot_seconds ||
      boot_seconds-stamp > 8 || sample.signal > 0 || sample.signal < -127 ||
      sample.noise > 0 || sample.noise < -127) return false;
  network_wifi_details(interface,stamp,&sample);
  memcpy(out,&sample,sizeof sample);
  return true;
}

/* 服務透過原子更名發佈快照，監看目錄可以跟隨新 inode。 */
struct WifiStateEvents network_wifi_events(uint64_t now) {
  static int fd = -1;
  static uint64_t retry_at;
  struct WifiStateEvents events = {0};
  if (fd < 0) {
    if (now < retry_at) return events;
    retry_at = now + 15000;
    fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd < 0) return events;
    if (inotify_add_watch(fd,"/run/agenticos-wifi",IN_ONLYDIR | IN_MOVED_TO | IN_MOVED_FROM |
                          IN_CLOSE_WRITE | IN_DELETE | IN_MOVE_SELF | IN_DELETE_SELF) < 0) {
      close(fd);
      fd = -1;
      return events;
    }
    events.status = events.signal = true;
  }
  _Alignas(struct inotify_event) char data[4096];
  ssize_t bytes = read(fd,data,sizeof data);
  if (bytes < 0 && errno != EAGAIN && errno != EINTR) {
    close(fd);
    fd = -1;
    events.status = events.signal = true;
    return events;
  }
  for (ssize_t pos=0; pos<bytes;) {
    const struct inotify_event *event = (const void *)(data+pos);
    pos += sizeof *event + event->len;
    if (event->mask & (IN_IGNORED | IN_DELETE_SELF | IN_MOVE_SELF)) {
      close(fd);
      fd = -1;
      events.status = events.signal = true;
      break;
    }
    if (event->mask & IN_Q_OVERFLOW) events.status = events.signal = true;
    if (event->len && !strcmp(event->name,"status")) events.status = true;
    if (event->len && !strcmp(event->name,"signal")) events.signal = true;
  }
  events.watched = fd >= 0;
  return events;
}

/* 路由與介面通知只用來標記快照過期，一批事件只需重讀一次。 */
bool network_changed(void) {
  static int fd = -2;
  if (fd == -2) {
    fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_ROUTE);
    struct sockaddr_nl addr = {.nl_family = AF_NETLINK, .nl_groups = RTMGRP_LINK |
      RTMGRP_IPV4_IFADDR | RTMGRP_IPV6_IFADDR | RTMGRP_IPV4_ROUTE | RTMGRP_IPV6_ROUTE};
    if (fd >= 0 && bind(fd, (void *)&addr, sizeof addr) < 0) {
      close(fd);
      fd = -1;
    }
  }
  if (fd < 0) return false;
  char byte;
  bool changed = false;
  for (int i = 0; i < 64; ++i) {
    if (recv(fd, &byte, 1, MSG_TRUNC) < 0) {
      if (errno == ENOBUFS) changed = true;
      break;
    }
    changed = true;
  }
  return changed;
}

static bool has_attribute(const char *name, const char *attr) {
  char path[128];
  snprintf(path, sizeof path, "/sys/class/net/%s/%s", name, attr);
  return access(path, F_OK) == 0;
}

static const void *address(const struct sockaddr *sa) {
  if (sa->sa_family == AF_INET) return &((const struct sockaddr_in *)sa)->sin_addr;
  return &((const struct sockaddr_in6 *)sa)->sin6_addr;
}

static void addresses(struct NetLink *link, const struct ifaddrs *all) {
  bool local6 = true;
  for (const struct ifaddrs *p = all; p; p = p->ifa_next) {
    if (!p->ifa_addr || strcmp(link->name, p->ifa_name)) continue;
    int af = p->ifa_addr->sa_family;
    if (af != AF_INET && af != AF_INET6) continue;
    if (af == AF_INET && *link->ipv4) continue;
    const void *ip = address(p->ifa_addr);
    if (af == AF_INET6) {
      bool local = IN6_IS_ADDR_LINKLOCAL((const struct in6_addr *)ip);
      if (*link->ipv6 && (!local6 || local)) continue;
      local6 = local;
    }
    char text[INET6_ADDRSTRLEN];
    if (!inet_ntop(af, ip, text, sizeof text)) continue;
    char *out = af == AF_INET ? link->ipv4 : link->ipv6;
    size_t size = af == AF_INET ? sizeof link->ipv4 : sizeof link->ipv6;
    if (p->ifa_netmask && p->ifa_netmask->sa_family == af) {
      const unsigned char *mask = address(p->ifa_netmask);
      if (af == AF_INET) inet_ntop(af,mask,link->subnet,sizeof link->subnet);
      int bits = 0;
      for (int i = 0; i < (af == AF_INET ? 4 : 16); ++i) bits += __builtin_popcount(mask[i]);
      snprintf(out, size, "%s/%d", text, bits);
    } else snprintf(out, size, "%s", text);
  }
}

static void gateways(struct NetworkStatus *out, bool v6) {
  FILE *f = fopen(v6 ? "/proc/net/ipv6_route" : "/proc/net/route", "r");
  if (!f) return;
  unsigned best[2] = {UINT_MAX, UINT_MAX};
  char line[512], name[IF_NAMESIZE], gw6[33];
  while (fgets(line, sizeof line, f)) {
    struct in_addr gw4;
    struct in6_addr ip6;
    unsigned flags, metric;
    if (v6) {
      char dest[33], src[33];
      unsigned prefix, src_prefix;
      if (sscanf(line, "%32s %x %32s %x %32s %x %*x %*x %x %15s",
                 dest, &prefix, src, &src_prefix, gw6, &metric, &flags, name) != 8 ||
          prefix || src_prefix || strlen(gw6) != 32) continue;
      bool valid = true;
      for (int i = 0; i < 16; ++i)
        if (sscanf(gw6 + 2*i, "%2hhx", &ip6.s6_addr[i]) != 1) valid = false;
      if (!valid || IN6_IS_ADDR_UNSPECIFIED(&ip6)) continue;
    } else {
      unsigned dest, mask, gateway;
      if (sscanf(line, "%15s %x %x %x %*d %*d %u %x", name, &dest, &gateway,
                 &flags, &metric, &mask) != 6 || dest || mask || !gateway) continue;
      gw4.s_addr = gateway;
    }
    if (!(flags & 1) || (flags & 0x200)) continue;
    struct NetLink *links[] = {&out->wifi, &out->cable};
    for (int i = 0; i < 2; ++i) {
      if (strcmp(links[i]->name, name) || metric >= best[i]) continue;
      best[i] = metric;
      if (v6) inet_ntop(AF_INET6, &ip6, links[i]->gateway6, sizeof links[i]->gateway6);
      else inet_ntop(AF_INET, &gw4, links[i]->gateway4, sizeof links[i]->gateway4);
    }
  }
  fclose(f);
}

bool network_sample(struct NetworkStatus *out, bool details) {
  struct ifaddrs *all;
  if (getifaddrs(&all)) return false;
  memset(out, 0, sizeof *out);
  char managed[IF_NAMESIZE] = "";
  FILE *service = fopen("/run/agenticos-wifi/interface", "r");
  if (service) {
    if (fgets(managed, sizeof managed, service)) managed[strcspn(managed, "\r\n")] = 0;
    fclose(service);
  }
  int best[2] = {-1, -1};
  for (struct ifaddrs *p = all; p; p = p->ifa_next) {
    if (!p->ifa_addr || p->ifa_addr->sa_family != AF_PACKET ||
        p->ifa_flags & IFF_LOOPBACK ||
        ((struct sockaddr_ll *)p->ifa_addr)->sll_hatype != ARPHRD_ETHER) continue;
    const char *name = p->ifa_name;
    bool manager = !strcmp(name, managed);
    bool wifi = manager || has_attribute(name, "wireless") || has_attribute(name, "phy80211");
    if (!wifi && !has_attribute(name, "device")) continue;
    bool carrier = (p->ifa_flags & (IFF_UP | IFF_RUNNING)) == (IFF_UP | IFF_RUNNING);
    int score = (carrier ? 2 : 0) + manager;
    struct NetLink *link = wifi ? &out->wifi : &out->cable;
    if (score < best[wifi] || (score == best[wifi] && strcmp(link->name, name) <= 0)) continue;
    best[wifi] = score;
    snprintf(link->name, sizeof link->name, "%s", name);
    link->carrier = carrier;
    if (details) {
      const struct sockaddr_ll *packet=(const struct sockaddr_ll *)p->ifa_addr;
      link->mac[0]=0;
      if (packet->sll_halen==6) {
        const unsigned char *m=packet->sll_addr;
        snprintf(link->mac,sizeof link->mac,"%02X:%02X:%02X:%02X:%02X:%02X",m[0],m[1],m[2],m[3],m[4],m[5]);
      }
    }
  }
  if (details) {
    if (out->cable.carrier) {
      char file[96];
      snprintf(file,sizeof file,"/sys/class/net/%s/speed",out->cable.name);
      FILE *speed=fopen(file,"r");
      if (speed) {
        long mbps=0;
        if (fscanf(speed,"%ld",&mbps)==1 && mbps>0 && mbps<=INT_MAX) out->cable.speed_mbps=(unsigned)mbps;
        fclose(speed);
      }
    }
    addresses(&out->wifi, all);
    addresses(&out->cable, all);
    gateways(out, false);
    gateways(out, true);
    FILE *f = fopen("/etc/resolv.conf", "r");
    if (f) {
      char line[512], key[32], server[96];
      while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "%31s %95s", key, server) != 2 || strcmp(key, "nameserver")) continue;
        size_t used = strlen(out->dns);
        if (used + strlen(server) + 3 > sizeof out->dns) break;
        snprintf(out->dns + used, sizeof out->dns - used, "%s%s", used ? ", " : "", server);
      }
      fclose(f);
    }
  }
  freeifaddrs(all);
  return true;
}
