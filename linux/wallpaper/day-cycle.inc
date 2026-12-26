#include "day-clouds.h"
#include "../monitor/monitor-view.h"
#include <errno.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>

// 影片約在 3.75 秒日落，將此時刻對齊本地 18 時。
enum { DAY_SECONDS=86400, DAY_START=9*3600 };
struct DayPair { uint32_t count; uint8_t rgb[2][DAY_PIXELS*3]; };
struct DayScene {
  struct DayClouds clouds;
  uint32_t base[DAY_PIXELS],image[DAY_PIXELS];
  struct DayPair frames;
  unsigned phase,second;
  size_t received;
  uint64_t tick,retry,started;
  bool valid,rendered;
};
static struct DayScene *day;
static int day_fd=-1;
static pid_t day_pid;
static bool day_used;
static unsigned cycle_second(time_t now) {
  struct tm tm;
  if(!localtime_r(&now,&tm))return 0;
  return (tm.tm_hour*3600+tm.tm_min*60+tm.tm_sec+DAY_SECONDS-DAY_START)%DAY_SECONDS;
}
static void day_stop(void) {
  if(day_fd>=0){close(day_fd);day_fd=-1;}
  if(day_pid>0){
    if(waitpid(day_pid,NULL,WNOHANG)==0){
      kill(day_pid,SIGKILL);
      while(waitpid(day_pid,NULL,0)<0 && errno==EINTR){}
    }
    day_pid=0;
  }
}
static void day_release(void) {
  day_stop();
  if(day){linux_image_detach(day->image);free(day);day=NULL;}
}
static void day_fetch(unsigned phase,uint64_t now) {
  if(day->valid && phase*day->frames.count/DAY_SECONDS==day->phase*day->frames.count/DAY_SECONDS)return;
  if(day_fd<0){
    if(now<day->retry)return;
    char stamp[16];
    snprintf(stamp,sizeof stamp,"%u",phase);
    char *args[]={"agenticos","--day-cycle-render",stamp,NULL};
    day->retry=now+5000;
    day_pid=desktop_start_helper("/opt/agenticos/agenticos",args,&day_fd,false);
    if(day_pid<=0){day_fd=-1;return;}
    day->phase=phase;
    day->valid=false;
    day->received=0;
    day->started=now;
  }
  while(day->received<sizeof day->frames){
    ssize_t n=recv(day_fd,(uint8_t *)&day->frames+day->received,sizeof day->frames-day->received,MSG_DONTWAIT);
    if(n>0){day->received+=(size_t)n;continue;}
    if(n<0 && (errno==EAGAIN || errno==EINTR) && now-day->started<5000)return;
    day_stop();return;
  }
  day_stop();
  day->valid=day->frames.count>0 && day->frames.count<=DAY_SECONDS;
  day->second=DAY_SECONDS;
  if(day->valid)day->retry=0;
}
static const uint32_t *day_render(uint64_t now,bool animate) {
  day_used=true;
  time_t local=time(NULL);
  unsigned phase=cycle_second(local);
  if(!day){
    day=calloc(1,sizeof *day);
    if(!day)return NULL;
    clouds_init(&day->clouds,(unsigned)local^(unsigned)now);
  }
  day_fetch(phase,now);
  unsigned second=phase/10*10;
  bool changed=day->valid && day->second!=second;
  if(changed){
    day->second=second;
    unsigned w=(unsigned)((uint64_t)(second*day->frames.count%DAY_SECONDS)*256/DAY_SECONDS);
    const uint8_t *a=day->frames.rgb[0],*b=day->frames.rgb[1];
    for(unsigned i=0;i<DAY_PIXELS;i++,a+=3,b+=3){
      unsigned r=(a[0]*(256-w)+b[0]*w)>>8,g=(a[1]*(256-w)+b[1]*w)>>8,blue=(a[2]*(256-w)+b[2]*w)>>8;
      day->base[i]=0xff000000u|(r<<16)|(g<<8)|blue;
    }
  }
  if(changed || (animate && day->rendered && now/125!=day->tick)){
    day->tick=now/125;
    memcpy(day->image,day->base,changed?sizeof day->base:SKY_ROWS*DAY_W*sizeof(uint32_t));
    clouds_draw(&day->clouds,day->image,day->tick*125);
    day->rendered=true;
  }
  return day->rendered?day->image:NULL;
}
