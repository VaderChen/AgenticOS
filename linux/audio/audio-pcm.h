#pragma once
#include "../media/audio-route.h"
#include <limits.h>
#include <sound/asound.h>
#include <sys/ioctl.h>

/* 同一輪相鄰端點共用控制節點。只讀狀態，不開啟 PCM。 */
struct AudioProbe {
  char id[16];
  int fd;
};

static inline int audio_open_streams(struct AudioProbe *probe,const char *endpoint,bool input) {
  struct AudioOutput address;
  if (!audio_endpoint_parse(endpoint,&address)) return -1;
  if (strcmp(probe->id,address.id)) {
    if (probe->fd>=0) close(probe->fd);
    probe->fd=-1;
    strcpy(probe->id,address.id);
    unsigned card;
    if (!audio_card_index(probe->id,&card)) return -1;
    char path[48];
    snprintf(path,sizeof path,"/dev/snd/controlC%u",card);
    probe->fd=open(path,O_RDONLY|O_CLOEXEC|O_NONBLOCK|O_NOFOLLOW);
    if (probe->fd<0) return -1;
    struct snd_ctl_card_info info={0};
    if (ioctl(probe->fd,SNDRV_CTL_IOCTL_CARD_INFO,&info)<0 ||
        strncmp((const char *)info.id,probe->id,sizeof info.id)) {
      close(probe->fd);
      probe->fd=-1;
      return -1;
    }
  }
  struct snd_pcm_info pcm={.device=address.device,
    .stream=input ? SNDRV_PCM_STREAM_CAPTURE : SNDRV_PCM_STREAM_PLAYBACK};
  if (probe->fd<0 || ioctl(probe->fd,SNDRV_CTL_IOCTL_PCM_INFO,&pcm)<0 ||
      !pcm.subdevices_count || pcm.subdevices_count>INT_MAX ||
      pcm.subdevices_avail>pcm.subdevices_count) return -1;
  return (int)(pcm.subdevices_count-pcm.subdevices_avail);
}
