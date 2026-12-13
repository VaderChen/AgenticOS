/* 測試搭配 libmpv 的播放器，來源為先播放 110 Hz 再播放 1760 Hz 的九秒音檔。 */
#define _POSIX_C_SOURCE 200809L
#undef NDEBUG
#include "../linux/media/protocol.h"
#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static uint64_t millis(void) {
  struct timespec t;
  assert(!clock_gettime(CLOCK_MONOTONIC,&t));
  return (uint64_t)t.tv_sec*1000+(unsigned)t.tv_nsec/1000000;
}
static void transfer(int fd,void *data,size_t left,bool writing) {
  unsigned char *p = data;
  while (left) {
    struct pollfd poller = {fd,writing ? POLLOUT : POLLIN,0};
    assert(poll(&poller,1,6000) == 1);
    ssize_t count = writing ? write(fd,p,left) : read(fd,p,left);
    if (count < 0 && errno == EINTR) continue;
    assert(count > 0);
    p += count;
    left -= (size_t)count;
  }
}
static void command(int fd,unsigned type,unsigned value) {
  struct MediaPacket packet = {type,value,0,0};
  transfer(fd,&packet,sizeof packet,true);
}
static int start(const char *engine,char *source,unsigned analysis,pid_t *pid) {
  int channel[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM,0,channel));
  *pid = fork();
  assert(*pid >= 0);
  if (!*pid) {
    close(channel[0]);
    assert(dup2(channel[1],0) == 0 && dup2(channel[1],1) == 1);
    close(channel[1]);
    assert(!setenv("AGENTICOS_MEDIA_AUDIO","null",1));
    execl(engine,engine,(char *)NULL);
    _exit(127);
  }
  close(channel[1]);
  uint32_t len = (uint32_t)strlen(source);
  transfer(channel[0],&len,sizeof len,true);
  transfer(channel[0],source,len,true);
  if (analysis) {
    struct MediaPacket packet = {MEDIA_ANALYSIS,sizeof(struct MediaSignal),
                                 analysis == 2 ? sizeof(struct MediaDetailSignal) : 0,0};
    transfer(channel[0],&packet,sizeof packet,true);
  }
  return channel[0];
}
static void finish(int fd,pid_t pid) {
  assert(!shutdown(fd,SHUT_WR));
  close(fd);
  int status;
  assert(waitpid(pid,&status,0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
}
/* 開檔時立即暫停，切換視覺與可見性不得令音軌提前播放。 */
static void check_startup(const char *engine,char *source) {
  pid_t pid;
  int fd = start(engine,source,2,&pid);
  command(fd,MEDIA_TOGGLE,0);
  command(fd,MEDIA_VISIBLE,0);
  command(fd,MEDIA_VISUAL,MEDIA_SPECTRUM);
  uint64_t since = 0;
  bool resumed = false;
  for (;;) {
    struct MediaPacket packet;
    transfer(fd,&packet,sizeof packet,false);
    if (packet.type == MEDIA_SIGNAL) {
      struct MediaDetailSignal signal;
      assert(packet.first == sizeof signal);
      transfer(fd,&signal,sizeof signal,false);
      continue;
    }
    assert(packet.type == MEDIA_STATUS);
    if (!(packet.first & MEDIA_READY)) continue;
    if (resumed) {
      if (!(packet.first & MEDIA_PAUSED) && packet.second >= 400) break;
      continue;
    }
    if (!(packet.first & MEDIA_PAUSED)) continue;
    assert(packet.second < 100 && !(packet.first & MEDIA_ENDED));
    if (!since) since = millis();
    if (millis()-since >= 350) {
      command(fd,MEDIA_VISIBLE,1);
      command(fd,MEDIA_TOGGLE,0);
      resumed = true;
    }
  }
  finish(fd,pid);
  puts("開啟時暫停、切換顯示與從頭續播正常");
}

/* 把三次快速鍵操作一次送出，檢查解碼器會累加位移並保持暫停。 */
static void check_skip(const char *engine,char *source) {
  pid_t pid;
  int fd=start(engine,source,2,&pid);
  command(fd,MEDIA_SET_PAUSED,1);
  command(fd,MEDIA_VISIBLE,0);
  uint64_t deadline=millis()+10000;
  unsigned count=0;
  bool sent=false;
  while (count<2) {
    assert(millis()<deadline);
    struct MediaPacket packet;
    transfer(fd,&packet,sizeof packet,false);
    if (packet.type==MEDIA_FRAME || packet.type==MEDIA_SIGNAL) {
      static unsigned char pixels[MEDIA_WIDTH*MEDIA_HEIGHT*4];
      size_t bytes=packet.type==MEDIA_FRAME ? sizeof pixels : packet.first;
      assert(bytes<=sizeof pixels);
      transfer(fd,pixels,bytes,false);
      continue;
    }
    assert(packet.type==MEDIA_STATUS);
    if (!(packet.first & MEDIA_READY)) continue;
    assert(packet.first & MEDIA_CAN_SKIP);
    if (!sent && !(packet.first & MEDIA_PAUSED)) continue;
    assert((packet.first & MEDIA_PAUSED) && !(packet.first & MEDIA_ENDED));
    if (!sent) {
      assert(packet.second<150);
      assert((packet.first>>MEDIA_SPEED_SHIFT)==100);
      struct MediaPacket burst[]={
        {MEDIA_SKIP,2000,0,0},{MEDIA_SKIP,3000,0,0},{MEDIA_SKIP,1000,1,0},
        {MEDIA_SPEED,200,0,0},{MEDIA_SPEED,MEDIA_SPEED_CYCLE,0,0},
        {MEDIA_SPEED,MEDIA_SPEED_DOWN,0,0},{MEDIA_SPEED,MEDIA_SPEED_UP,0,0},
        {MEDIA_SPEED,MEDIA_SPEED_UP,0,0},{MEDIA_SPEED,MEDIA_SPEED_UP,0,0}
      };
      transfer(fd,burst,sizeof burst,true);
      sent=true;
    } else {
      count=packet.second>=3850 && packet.second<=4150 && (packet.first>>MEDIA_SPEED_SHIFT)==125 ? count+1 : 0;
    }
  }
  finish(fd,pid);
  printf("%s：連續相對跳轉、變速與暫停位置通過\n",source);
}

static void check_signal(const char *engine,char *source,bool detail) {
  pid_t pid;
  int fd = start(engine,source,detail ? 2 : 1,&pid);
  unsigned position = 0, first = 0, second = 0, hidden_at = 0, strongest = 0;
  bool playing = false, hidden = false;
  const uint64_t deadline = millis()+15000;
  while (millis() < deadline) {
    struct MediaPacket packet;
    transfer(fd,&packet,sizeof packet,false);
    if (packet.type == MEDIA_STATUS) {
      if (!(packet.first & MEDIA_READY)) continue;
      assert(packet.first & MEDIA_AUDIO_ONLY);
      playing = true;
      position = packet.second;
      if (hidden && position >= hidden_at+750) {
        command(fd,MEDIA_VISIBLE,1);
        hidden = false;
      }
      continue;
    }
    assert(packet.type == MEDIA_SIGNAL && packet.first ==
           (detail ? sizeof(struct MediaDetailSignal) : sizeof(struct MediaSignal)));
    union { struct MediaSignal basic; struct MediaDetailSignal dense; } signal;
    transfer(fd,&signal,packet.first,false);
    assert(!hidden || position <= hidden_at+250);
    if (!playing || hidden || position < 500) continue;
    unsigned peak = 0;
    for (unsigned i = 0; i < MEDIA_BARS; ++i) {
      /* 自動增益保留峰值餘裕，微弱的頻率維持可見。 */
      assert(signal.basic.bars[i] <= MEDIA_LEVELS*94/100);
      if (signal.basic.bars[i] > signal.basic.bars[peak]) peak = i;
    }
    if (signal.basic.bars[peak] > strongest) strongest = signal.basic.bars[peak];
    unsigned top = MEDIA_LEVELS, bottom = 0;
    unsigned crossings = 0;
    const unsigned points = detail ? MEDIA_DETAIL_POINTS : MEDIA_WAVE_POINTS;
    for (unsigned i = 0; i < points; ++i) {
      const unsigned low = detail ? signal.dense.wave[i] : signal.basic.wave[i].top;
      const unsigned high = detail ? low : signal.basic.wave[i].bottom;
      assert(low <= high && high < MEDIA_LEVELS);
      if (low < top) top = low;
      if (high > bottom) bottom = high;
      if (detail && i && (low < MEDIA_LEVELS/2) != (signal.dense.wave[i-1] < MEDIA_LEVELS/2)) ++crossings;
    }
    if (position < 2100) {
      if (peak >= 19 && peak <= 26 && bottom-top > 20 && (!detail || (crossings >= 6 && crossings <= 9))) ++first;
      if (first == 12 && !hidden_at) {
        hidden_at = position;
        hidden = true;
        command(fd,MEDIA_VISIBLE,0);
      }
    } else if (position > 4000 && peak >= 45 && peak <= 52 && bottom-top > 46 &&
               (!detail || (crossings >= 114 && crossings <= 120))) {
      if (++second == 12) break;
    }
  }
  if (first < 12 || second != 12 || !hidden_at || hidden)
    fprintf(stderr,"%s：低頻有效訊號 %u、高頻有效訊號 %u、隱藏時點 %u ms\n",source,first,second,hidden_at);
  assert(first >= 12 && second == 12 && hidden_at && !hidden);
  finish(fd,pid);
  assert(strongest > MEDIA_LEVELS/4);
  printf("%s：雙頻頻譜、%u 點波形及背景暫停傳輸正常，正規化峰值 %u/%u\n",
         source,detail ? MEDIA_DETAIL_POINTS : MEDIA_WAVE_POINTS,strongest,MEDIA_LEVELS);
}
static void check_video_packets(const char *engine,char *source,bool audio) {
  pid_t pid;
  int fd = start(engine,source,!audio,&pid);
  unsigned char *frame = malloc(MEDIA_HEIGHT*MEDIA_WIDTH*4u);
  assert(frame);
  const uint64_t deadline = millis()+6000;
  bool correct = false, rendered = false;
  while (millis() < deadline && (!correct || !rendered)) {
    struct MediaPacket packet;
    transfer(fd,&packet,sizeof packet,false);
    if (packet.type == MEDIA_STATUS) {
      if (packet.first & MEDIA_READY) {
        assert(!!(packet.first & MEDIA_AUDIO_ONLY) == audio);
        correct = true;
      }
    } else {
      assert(packet.type == MEDIA_FRAME && packet.first == MEDIA_WIDTH && packet.second == MEDIA_HEIGHT);
      transfer(fd,frame,MEDIA_WIDTH*MEDIA_HEIGHT*4u,false);
      for (unsigned i = 0; i < MEDIA_WIDTH*MEDIA_HEIGHT*4u && !rendered; i += 4)
        rendered = frame[i] != 0 || frame[i+1] != 0 || frame[i+2] != 0;
    }
  }
  assert(correct && rendered);
  free(frame);
  finish(fd,pid);
}
int main(int argc,char **argv) {
  assert(argc >= 4);
  alarm(60);
  check_skip(argv[1],argv[2]);
  check_skip(argv[1],argv[3]);
  check_startup(argv[1],argv[2]);
  check_signal(argv[1],argv[2],false);
  check_signal(argv[1],argv[2],true);
  check_video_packets(argv[1],argv[2],true);
  check_video_packets(argv[1],argv[3],false);
  for (int i = 4; i < argc; ++i) check_signal(argv[1],argv[i],true);
  puts("影片像素與舊版桌面協定正常");
  return 0;
}
