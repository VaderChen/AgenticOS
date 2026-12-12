#ifndef AGENTICOS_AUDIO_ROUTE_H
#define AGENTICOS_AUDIO_ROUTE_H

#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct AudioOutput {
  char id[16];
  unsigned card, device;
};

static inline bool audio_endpoint_parse(const char *id,struct AudioOutput *output) {
  size_t length = strspn(id,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-");
  if (!length || length >= sizeof output->id || id[length] != ':') return false;
  const char *number = id+length+1;
  size_t digits = strspn(number,"0123456789");
  if (!digits || digits > 5 || number[digits] || (digits > 1 && *number == '0')) return false;
  unsigned device = (unsigned)strtoul(number,NULL,10);
  if (device > 65535) return false;
  if (!output) return true;
  memcpy(output->id,id,length);
  output->id[length] = 0;
  output->device = device;
  return true;
}

static inline bool audio_output_preferred(struct AudioOutput *output) {
  int fd = open("/etc/agenticos/audio-devices",O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd < 0) return false;
  struct stat metadata;
  char line[64];
  ssize_t size = fstat(fd,&metadata) == 0 && S_ISREG(metadata.st_mode) &&
    metadata.st_uid == 0 && !(metadata.st_mode & 022) ? read(fd,line,sizeof line-1) : -1;
  close(fd);
  if (size <= 0) return false;
  line[size] = 0;
  char *newline = strchr(line,'\n');
  if (!newline || strncmp(line,"output ",7)) return false;
  *newline = 0;
  return audio_endpoint_parse(line+7,output);
}

static inline bool audio_card_index(const char *id,unsigned *number) {
  char index[24], path[64];
  snprintf(path,sizeof path,"/proc/asound/%s",id);
  ssize_t size = readlink(path,index,sizeof index-1);
  if (size <= 4 || size == (ssize_t)sizeof index-1) return false;
  index[size] = 0;
  if (strncmp(index,"card",4) || strspn(index+4,"0123456789") != (size_t)size-4) return false;
  unsigned long card = strtoul(index+4,NULL,10);
  if (card > 65535) return false;
  *number = (unsigned)card;
  return true;
}

static inline bool audio_output_selected(struct AudioOutput *output) {
  if (!audio_output_preferred(output) || !audio_card_index(output->id,&output->card)) return false;
  char path[64];
  snprintf(path,sizeof path,"/sys/class/sound/pcmC%uD%up",output->card,output->device);
  return !access(path,F_OK);
}

#endif
