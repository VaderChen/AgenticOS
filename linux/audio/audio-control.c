#define _GNU_SOURCE
#include "audio-control.h"
#include "../media/audio-route.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <sound/asound.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

enum { MAX_CONTROLS=8, VOLUME_STEP=5 };
struct Control { struct snd_ctl_elem_info info; long low,high; unsigned register_mask; bool mute_switch; };
static struct Control controls[MAX_CONTROLS];
static unsigned count;
static int mixer=-1,remembered=50;
static char preference[PATH_MAX];
static bool have_volume;
static bool subscribed;
static int sampled_volume = -1;
static uint64_t sample_deadline;
static uint64_t route_deadline;
static int selected_card = -1;

void linux_volume_refresh_route(void) {
  struct AudioOutput output;
  int card = audio_output_selected(&output) ? (int)output.card : -1;
  if (card == selected_card) return;
  selected_card = card;
  if (mixer >= 0) close(mixer);
  mixer = -1;
  sampled_volume = -1;
  sample_deadline = 0;
}
static bool add_control(const char *name,long limit,bool mute_switch,unsigned register_mask){
  if(count==MAX_CONTROLS)return false;
  struct Control c={.mute_switch=mute_switch,.register_mask=register_mask};
  c.info.id.iface=SNDRV_CTL_ELEM_IFACE_MIXER;
  snprintf((char *)c.info.id.name,sizeof c.info.id.name,"%s",name);
  if(ioctl(mixer,SNDRV_CTL_IOCTL_ELEM_INFO,&c.info)<0 || !c.info.count ||
     c.info.count>128 || !(c.info.access&SNDRV_CTL_ELEM_ACCESS_WRITE))return false;
  if(mute_switch){
    if(c.info.type!=SNDRV_CTL_ELEM_TYPE_BOOLEAN && c.info.type!=SNDRV_CTL_ELEM_TYPE_ENUMERATED)return false;
    c.low=0;c.high=1;
  }else{
    if(c.info.type!=SNDRV_CTL_ELEM_TYPE_INTEGER)return false;
    c.low=c.info.value.integer.min;c.high=c.info.value.integer.max;
    if(limit>=0 && limit<c.high)c.high=limit;
    if(c.high<=c.low)return false;
    have_volume=true;
  }
  controls[count++]=c;
  return true;
}
static bool profile(void){
  FILE *f=fopen("/run/agenticos-playback-controls","r");
  if(!f)return false;
  char line[160],kind[12],name[44];long limit;
  while(fgets(line,sizeof line,f)){
    if(sscanf(line,"%11s %ld %43[^\r\n]",kind,&limit,name)!=3)continue;
    if(!strcmp(kind,"switch"))add_control(name,limit,true,0);
    else if(!strcmp(kind,"volume") || !strcmp(kind,"volume8"))
      add_control(name,limit,false,!strcmp(kind,"volume8")?255u:0u);
  }
  fclose(f);return have_volume;
}
static long read_value(const struct Control *c,const struct snd_ctl_elem_value *v){
  return c->info.type==SNDRV_CTL_ELEM_TYPE_ENUMERATED?(long)v->value.enumerated.item[0]:v->value.integer.value[0];
}
static bool apply(int percent){
  sample_deadline = 0;
  struct snd_ctl_elem_value before[MAX_CONTROLS],after[MAX_CONTROLS];
  for(unsigned i=0;i<count;i++){
    const struct Control *c=&controls[i];
    before[i]=(struct snd_ctl_elem_value){.id=c->info.id};
    if(ioctl(mixer,SNDRV_CTL_IOCTL_ELEM_READ,&before[i])<0)return false;
    /* 部分編解碼器讀回帶進位的暫存器值，寫回與顯示使用設定的有效位寬。 */
    if(c->register_mask)for(unsigned j=0;j<c->info.count;j++)
      before[i].value.integer.value[j]&=c->register_mask;
    long raw=c->mute_switch?(percent!=0):c->low+((c->high-c->low)*percent+50)/100;
    after[i]=before[i];
    for(unsigned j=0;j<c->info.count;j++){
      if(c->info.type==SNDRV_CTL_ELEM_TYPE_ENUMERATED)after[i].value.enumerated.item[j]=(unsigned)raw;
      else after[i].value.integer.value[j]=raw;
    }
  }
  for(unsigned i=0;i<count;i++){
    if(ioctl(mixer,SNDRV_CTL_IOCTL_ELEM_WRITE,&after[i])<0){
      while(i)ioctl(mixer,SNDRV_CTL_IOCTL_ELEM_WRITE,&before[--i]);
      return false;
    }
  }
  return true;
}
static bool connect_mixer(void){
  if(mixer>=0)return true;
  if(access("/dev/snd", F_OK)<0)return false;
  static const char *const stems[]={"Master","Speaker","PCM","Headphone","Front","Headset"};
  int first = selected_card < 0 ? 0 : selected_card;
  int end = selected_card < 0 ? 8 : selected_card+1;
  for(int card=first;card<end;card++){
    char path[64];snprintf(path,sizeof path,"/dev/snd/controlC%d",card);
    mixer=open(path,O_RDWR|O_CLOEXEC|O_NONBLOCK);if(mixer<0)continue;
    count=0;have_volume=false;
    if(card != 0 || !profile()){
      count=0;
      for(unsigned i=0;i<sizeof stems/sizeof *stems;i++){
        char name[44];snprintf(name,sizeof name,"%s Playback Volume",stems[i]);
        if(!add_control(name,-1,false,0))continue;
        snprintf(name,sizeof name,"%s Playback Switch",stems[i]);add_control(name,1,true,0);break;
      }
      if (!have_volume) add_control("Master Volume",-1,false,0);
    }
    if(have_volume)break;
    close(mixer);mixer=-1;
  }
  if(mixer<0)return false;
  int enable = 1;
  subscribed = ioctl(mixer, SNDRV_CTL_IOCTL_SUBSCRIBE_EVENTS, &enable) == 0;
  sample_deadline = 0;
  const char *home=getenv("HOME");
  if(home && snprintf(preference,sizeof preference,"%s/.local/share/agenticos/volume",home)<(int)sizeof preference){
    FILE *f=fopen(preference,"r");int level,prior;
    if(f){if(fscanf(f,"%d %d",&level,&prior)==2 && level>=0&&level<=100&&prior>0&&prior<=100){
      remembered=prior;apply(level);
    }fclose(f);}
  }else preference[0]=0;
  return true;
}
int linux_volume_status(void){
  if(mixer<0)return -1;
  int level=-1;
  for(unsigned i=0;i<count;i++){
    const struct Control *c=&controls[i];struct snd_ctl_elem_value v={.id=c->info.id};
    if(ioctl(mixer,SNDRV_CTL_IOCTL_ELEM_READ,&v)<0){close(mixer);mixer=-1;return -1;}
    long raw=read_value(c,&v);
    if(c->register_mask)raw&=c->register_mask;
    if(c->mute_switch){if(!raw)return 0;}
    else if(level<0){
      if(raw<c->low)raw=c->low;
      if(raw>c->high)raw=c->high;
      level=(int)(((raw-c->low)*100+(c->high-c->low)/2)/(c->high-c->low));
    }
  }
  return level;
}
int linux_volume(void){
  return connect_mixer() ? linux_volume_status() : -1;
}
int linux_volume_sample(uint64_t now) {
  if (now >= route_deadline) {
    linux_volume_refresh_route();
    route_deadline = now + 2000;
  }
  if (!connect_mixer()) return -1;
  if (subscribed) {
    struct pollfd p = {.fd=mixer, .events=POLLIN};
    int ready = poll(&p, 1, 0);
    if (ready == 0 && now < sample_deadline) return sampled_volume;
    if (ready > 0 && (p.revents & (POLLHUP | POLLERR | POLLNVAL))) {
      close(mixer);
      mixer = -1;
      return -1;
    }
    if (p.revents & POLLIN) {
      struct snd_ctl_event events[16];
      if (read(mixer, events, sizeof events) < 0 && errno != EAGAIN && errno != EINTR)
        subscribed = false;
    }
  }
  sampled_volume = linux_volume();
  // 部分驅動會靜默更新混音器。即使有訂閱，仍定期核對實際值。
  sample_deadline = now + 5000;
  return sampled_volume;
}
static void save_volume(int level){
  char tmp[PATH_MAX];
  if(!*preference||snprintf(tmp,sizeof tmp,"%s.XXXXXX",preference)>=(int)sizeof tmp)return;
  int fd=mkstemp(tmp);if(fd<0)return;
  bool ok=dprintf(fd,"%d %d\n",level,remembered)>0;
  if(close(fd)<0)ok=false;
  if(!ok || rename(tmp,preference)<0)unlink(tmp);
}
bool linux_volume_set(int percent){
  if(percent<0)percent=0;
  if(percent>100)percent=100;
  if(!connect_mixer())return false;
  if(!percent){int previous=linux_volume();if(previous>0)remembered=previous;}
  if(!apply(percent))return false;
  if(percent)remembered=percent;
  save_volume(percent);return true;
}
bool linux_volume_step(int direction){
  int level=linux_volume();return level>=0&&linux_volume_set(level+direction*VOLUME_STEP);
}
bool linux_volume_mute(void){
  int level=linux_volume();if(level<0)return false;
  if(level>0)remembered=level;
  return linux_volume_set(level?0:remembered);
}
bool linux_volume_set_muted(bool muted){
  int level=linux_volume();
  return level>=0 && ((level==0)==muted || linux_volume_set(muted ? 0 : remembered));
}
