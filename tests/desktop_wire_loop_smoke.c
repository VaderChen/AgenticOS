#define main desktop_main
#include "../linux/shell/platform.c"
#undef main
#undef NDEBUG
#include <assert.h>
#include <sys/socket.h>
int main(void) {
  int fds[2], bytes=4096;
  assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK,0,fds));
  assert(!setsockopt(fds[0],SOL_SOCKET,SO_SNDBUF,&bytes,sizeof bytes));
  assert(dup2(fds[0],0)==0 && dup2(fds[0],1)==1);
  close(fds[0]);
  screen_awake=true;
  windows_size(960,572);
  char payload[16385];
  memset(payload,'T',sizeof payload-1);
  payload[16384]=0;
  unsigned char packet[16389]={165,90,'X',0,64};
  memcpy(packet+5,payload,16384);
  const size_t count=128;
  for(unsigned i=0;i<count;i++) send_frame('X',payload);
  uint64_t start=now();
  unsigned ticks=0;
  while(now()-start<2200){
    assert(write(fds[1],"i",1)==1);
    idle();
    assert(get()=='i');
    assert(outgoing.head);
    ++ticks;
    poll(NULL,0,10);
  }
  uint64_t elapsed=now()-start;
  assert(ticks>100);
  size_t total=0;
  while(total<count*sizeof packet){
    if(outgoing.head) idle();
    uint8_t buffer[8192];
    ssize_t n=read(fds[1],buffer,sizeof buffer);
    assert(n>0);
    for(ssize_t i=0;i<n;i++)assert(buffer[i]==packet[(total+i)%sizeof packet]);
    total+=n;
  }
  assert(total==sizeof packet*count && !outgoing.head && !outgoing.allocated);
  fprintf(stderr,"桌面 idle 停讀 %llu 毫秒，同時收到 %u 次輸入，恢復後 %zu 位元組一致\n",(unsigned long long)elapsed,ticks,total);
}
