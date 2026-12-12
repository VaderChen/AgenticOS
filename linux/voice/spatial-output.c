#define _POSIX_C_SOURCE 200809L
#include "../media/audio-route.h"
#include <dlfcn.h>
#include <errno.h>

/* ALSA 的 PCM 載入器提供這些公開 ABI。只在開啟串流時選擇輸出。 */
typedef struct _snd_pcm snd_pcm_t;
typedef struct _snd_config snd_config_t;
typedef int (*OpenPCM)(snd_pcm_t **,snd_config_t *,const char *,const char *,int,int);
char __snd_pcm_agenticos_output_open_dlsym_pcm_001;

static int open_output(OpenPCM open_pcm,snd_pcm_t **pcm,const char *name,snd_config_t *root,
                       int stream,int mode) {
  struct AudioOutput output;
  if (audio_output_preferred(&output)) {
    char device[64];
    snprintf(device,sizeof device,"plughw:CARD=%s,DEV=%u",output.id,output.device);
    int result = open_pcm(pcm,root,device,name,stream,mode);
    if (result != -ENODEV && result != -ENOENT && result != -ENXIO) return result;
  }
  return open_pcm(pcm,root,"sysdefault",name,stream,mode);
}

int _snd_pcm_agenticos_output_open(snd_pcm_t **pcm,const char *name,snd_config_t *root,
                                   snd_config_t *config,int stream,int mode) {
  (void)config;
  /* libmpv 等呼叫端也可能將 libasound 載入自己的符號範圍。 */
  void *alsa = dlopen("libasound.so.2",RTLD_NOW|RTLD_NOLOAD);
  if (!alsa) return -ENOSYS;
  OpenPCM open_pcm = (OpenPCM)dlsym(alsa,"snd_pcm_open_fallback");
  int result = open_pcm ? open_output(open_pcm,pcm,name,root,stream,mode) : -ENOSYS;
  dlclose(alsa);
  return result;
}
