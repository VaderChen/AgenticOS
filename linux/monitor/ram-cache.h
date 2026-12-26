#pragma once
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mount.h>
#include <sys/statvfs.h>

#define RAM_CACHE_DIR "/run/.agenticos-cache"
#define RAM_CACHE_SETTING "/etc/agenticos/ram-cache-mib"
enum { RAM_MIN_MIB = 64, RAM_MAX_MIB = 256, RAM_MIB = 1048576 };
struct RamUsage { unsigned limit; unsigned long long used; };

static struct RamUsage ram_usage(void) {
  struct statvfs fs;
  if (statvfs(RAM_CACHE_DIR,&fs) || !fs.f_frsize || fs.f_blocks < fs.f_bfree ||
      fs.f_blocks > (unsigned long long)RAM_MAX_MIB*RAM_MIB/fs.f_frsize) return (struct RamUsage){0};
  unsigned long long bytes = (unsigned long long)fs.f_blocks*fs.f_frsize;
  if (bytes < RAM_MIN_MIB*RAM_MIB || bytes%RAM_MIB) return (struct RamUsage){0};
  return (struct RamUsage){bytes/RAM_MIB,bytes-(unsigned long long)fs.f_bfree*fs.f_frsize};
}

static bool ram_resize(unsigned mib) {
  char options[32];
  if (mib < RAM_MIN_MIB || mib > RAM_MAX_MIB) return false;
  snprintf(options,sizeof options,"size=%um",mib);
  return mount(NULL,RAM_CACHE_DIR,NULL,MS_REMOUNT|MS_NOSUID|MS_NODEV|MS_NOEXEC,options) == 0;
}

enum RamSave { RAM_FAILED, RAM_BUSY, RAM_SAVED };
static enum RamSave ram_save(unsigned mib) {
  if (mib < RAM_MIN_MIB || mib > RAM_MAX_MIB) return RAM_FAILED;
  FILE *mounts = fopen("/proc/self/mounts","r");
  if (!mounts) return RAM_FAILED;
  unsigned matches = 0;
  char *line = NULL;
  size_t cap = 0;
  const char prefix[] = "agenticos-cache " RAM_CACHE_DIR " tmpfs ";
  while (getline(&line,&cap,mounts) >= 0)
    if (!strncmp(line,prefix,sizeof prefix-1)) ++matches;
  free(line);
  fclose(mounts);
  struct RamUsage old = ram_usage();
  if (matches != 1 || !old.limit) return RAM_FAILED;
  if (old.used > mib*RAM_MIB) return RAM_BUSY;
  char path[] = RAM_CACHE_SETTING ".XXXXXX", text[16];
  int n = snprintf(text,sizeof text,"%u\n",mib);
  int fd = mkstemp(path);
  if (fd < 0) return RAM_FAILED;
  bool ready = write(fd,text,n) == n && !fsync(fd);
  if (close(fd) || !ready || (old.limit != mib && !ram_resize(mib))) {
    unlink(path);
    return RAM_FAILED;
  }
  if (rename(path,RAM_CACHE_SETTING)) {
    if (old.limit != mib) ram_resize(old.limit);
    unlink(path);
    return RAM_FAILED;
  }
  return RAM_SAVED;
}
