#define _GNU_SOURCE
#include "wifi-query.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

enum Request { NONE, ATTACH, LIST, SCAN, BSS };
static int fd = -1;
static char directory[64], client[108];
static enum Request pending;
static uint64_t deadline, retry_at, scan_deadline;
static bool attached, need_list, need_scan, finish_list, pending_finish;
static unsigned ids[128];
static size_t start, count;
static char reply[65536];

/* 保留 wpa_supplicant 回傳的 SSID 位元組，供比對與送出連線。 */
bool wifi_decode_ssid(const char *s,char out[WIFI_NAME_BYTES]) {
  size_t n=0;
  while (*s) {
    unsigned char c=(unsigned char)*s++;
    if (c=='\\') {
      if (*s=='x' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
        char hex[]={s[1],s[2],0};
        c=(unsigned char)strtoul(hex,NULL,16);
        s+=3;
      } else if (*s=='\\' || *s=='"') c=(unsigned char)*s++;
      else return false;
    }
    if (c<32 || c==127 || n==WIFI_NAME_BYTES-1) return false;
    out[n++]=(char)c;
  }
  out[n]=0;
  return n!=0;
}

static void close_query(void) {
  if (fd >= 0)
    close(fd);
  fd = -1;
  if (*client)
    unlink(client);
  if (*directory)
    rmdir(directory);
  client[0] = directory[0] = 0;
  attached = need_list = need_scan = false;
  start = count = 0;
  pending = NONE;
  finish_list = pending_finish = false;
  scan_deadline = 0;
}

static bool issue(enum Request kind, const char *cmd, uint64_t now) {
  size_t n = strlen(cmd);
  if (send(fd, cmd, n, MSG_NOSIGNAL) != (ssize_t)n)
    return false;
  pending = kind;
  deadline = now + 3000;
  return true;
}

static bool open_query(uint64_t now) {
  FILE *file = fopen("/run/agenticos-wifi/interface", "r");
  char name[32] = "";
  if (!file)
    return false;
  bool read_ok = fgets(name, sizeof name, file) != NULL;
  fclose(file);
  name[strcspn(name, "\r\n")] = 0;
  if (!read_ok || !*name || name[0] == '.' || strchr(name, '/'))
    return false;
  struct sockaddr_un local = {.sun_family = AF_UNIX},
                     peer = {.sun_family = AF_UNIX};
  snprintf(peer.sun_path, sizeof peer.sun_path, "/run/wpa_supplicant/%s", name);
  strcpy(directory, "/tmp/agenticos-wifi.XXXXXX");
  if (!mkdtemp(directory)) {
    directory[0] = 0;
    return false;
  }
  snprintf(client, sizeof client, "%s/ctrl", directory);
  snprintf(local.sun_path, sizeof local.sun_path, "%s", client);
  fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (fd < 0 || bind(fd, (struct sockaddr *)&local, sizeof local) ||
      connect(fd, (struct sockaddr *)&peer, sizeof peer))
    return false;
  return issue(ATTACH, "ATTACH", now);
}

static void received(char *data, uint64_t now, WifiQueryCallback notify) {
  if (data[0] == '<') {
    char *event = strchr(data, '>');
    if (!event)
      return;
    ++event;
    unsigned id;
    if (sscanf(event, "CTRL-EVENT-BSS-ADDED %u", &id) == 1) {
      if (count < sizeof ids / sizeof ids[0]) {
        ids[(start + count) % 128] = id;
        ++count;
      } else
        need_list = true;
    } else if (!strncmp(event, "CTRL-EVENT-SCAN-RESULTS", 23)) {
      need_list = finish_list = true;
    } else if (!strncmp(event, "CTRL-EVENT-SCAN-STARTED", 23)) {
      scan_deadline = now + 30000;
      notify(WIFI_SCAN_STARTED, NULL);
    } else if (!strncmp(event, "CTRL-EVENT-SCAN-FAILED", 22)) {
      scan_deadline = 0;
      finish_list = pending_finish = false;
      notify(WIFI_QUERY_ERROR, NULL);
    } else if (!strncmp(event, "CTRL-EVENT-BSS-REMOVED", 22))
      need_list = true;
    else if (!strncmp(event, "CTRL-EVENT-TERMINATING", 22))
      close_query();
    return;
  }
  enum Request kind = pending;
  pending = NONE;
  if (kind == ATTACH) {
    if (strncmp(data, "OK", 2)) {
      close_query();
      return;
    }
    attached = need_list = need_scan = true;
  } else if (kind == BSS) {
    char *line;
    while ((line = strsep(&data, "\n")))
      if (!strncmp(line, "ssid=", 5)) {
        notify(WIFI_NETWORK, line + 5);
        break;
      }
  } else if (kind == LIST && !strncmp(data, "bssid", 5)) {
    strsep(&data, "\n");
    notify(WIFI_LIST, NULL);
    char *line;
    while ((line = strsep(&data, "\n"))) {
      notify(WIFI_SCAN_ROW,line);
      for (int f = 0; f < 4 && line; ++f)
        strsep(&line, "\t");
      if (line && *line)
        notify(WIFI_NETWORK, line);
    }
    notify(WIFI_LIST_END, NULL);
    if (pending_finish) {
      scan_deadline = 0;
      notify(WIFI_SCAN_DONE, NULL);
    }
  } else if (kind == SCAN && strncmp(data, "OK", 2) &&
             strncmp(data, "FAIL-BUSY", 9)) {
    scan_deadline = 0;
    notify(WIFI_QUERY_ERROR, NULL);
  }
}

void wifi_query_rescan(void) { need_scan=true; retry_at=0; }

bool wifi_query_poll(bool active, uint64_t now, WifiQueryCallback notify) {
  if (!active) {
    if (fd >= 0) {
      close_query();
      notify(WIFI_QUERY_CANCELED, NULL);
    }
    retry_at = 0;
    return false;
  }
  if (fd < 0) {
    if (now < retry_at)
      return false;
    retry_at = now + 3000;
    if (!open_query(now)) {
      close_query();
      notify(WIFI_QUERY_ERROR, NULL);
      return false;
    }
    scan_deadline = now + 30000;
    notify(WIFI_SCAN_STARTED, NULL);
  }
  for (int i = 0; i < 24 && fd >= 0; ++i) {
    ssize_t n = recv(fd, reply, sizeof reply - 1, MSG_TRUNC);
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
      break;
    if (n <= 0 || (size_t)n >= sizeof reply) {
      close_query();
      notify(WIFI_QUERY_ERROR, NULL);
      return false;
    }
    reply[n] = 0;
    received(reply, now, notify);
  }
  if (fd < 0) {
    notify(WIFI_QUERY_ERROR, NULL);
    return false;
  }
  if (scan_deadline && now >= scan_deadline) {
    scan_deadline = 0;
    need_list = true;
    finish_list = pending_finish = false;
    notify(WIFI_QUERY_ERROR, NULL);
  }
  bool ok = true;
  if (pending != NONE)
    ok = now < deadline;
  else if (count) {
    char cmd[64];
    snprintf(cmd, sizeof cmd, "BSS ID-%u", ids[start]);
    start = (start + 1) % 128;
    --count;
    ok = issue(BSS, cmd, now);
  } else if (need_list) {
    need_list = false;
    pending_finish = finish_list;
    finish_list = false;
    ok = issue(LIST, "SCAN_RESULTS", now);
  } else if (need_scan) {
    need_scan = false;
    ok = issue(SCAN, "SCAN", now);
  }
  if (!ok) {
    close_query();
    notify(WIFI_QUERY_ERROR, NULL);
    retry_at = now + 3000;
  }
  return attached;
}
