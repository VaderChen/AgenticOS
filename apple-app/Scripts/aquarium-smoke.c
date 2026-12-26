// 用正式 framebuffer 請求驗證客體與原生路徑。兩種路徑取樣同一組時間。
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
static int fb;
static unsigned submitted;
static bool submit(const uint64_t request[8]){
  if(ioctl(fb,_IOW('F',0xe7,uint64_t[8]),request))return false;
  submitted++;
  return true;
}
#define AQ_SUBMIT submit
#include "../../linux/wallpaper/aquarium.inc"
int main(int argc,char **argv){
  fb=open("/dev/fb0",O_RDWR);
  if(fb<0 || argc!=2)return 1;
  int count=atoi(argv[1]);
  for(int i=0;i<count;i++){
    uint64_t ms=aq_frame_start(i);
    const uint32_t *pixels=aq_render(2,ms);
    if(!pixels || aq_render(2,ms)!=pixels)return 2;
    if(i<3 && write(1,pixels,AQUA_SIZE*4)!=AQUA_SIZE*4)return 3;
  }
  if(!aq_render(1,0) || !aq_render(2,0))return 4;
  return submitted && submitted!=count+2?5:0;
}
