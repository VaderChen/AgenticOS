#undef NDEBUG
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "../linux/input/clipboard.h"
#include "../linux/display/host-display.h"
#include "../kernel/messages.h"
#include "../kernel/kernel.h"

static const char ticket[]="V2:DEADBEEF-0000-1111-2222-123456789ABC";
static unsigned frames;
static char tags[300];
static size_t size;
bool linux_host_fullscreen_supported(void) {return true;}
void desktop_message_publish(uint32_t topic,uint64_t changed) {(void)topic;(void)changed;}
void send_frame(char type,const char *text) {
  if (type==(char)HOST_CLIPBOARD_FRAME) return;
  assert(type==(char)HOST_SHARE_FRAME && !strncmp(text,ticket,39));
  assert(strlen(text)<=16384 && frames<sizeof tags-1);
  char expected[9];
  assert(strlen(text)>=48 && snprintf(expected,sizeof expected,"%03u%05zu",frames,strlen(text+48))==8);
  assert(!memcmp(expected,text+39,8));
  tags[frames++]=text[47];
  size+=strlen(text+48);
  if (text[47]=='T') assert(((unsigned char)text[48]&0xc0)!=0x80);
}
static void check(const char *expected,size_t bytes) {
  frames=0; size=0;
  clipboard_share_snapshot(ticket);
  tags[frames]=0;
  assert(!strcmp(expected,tags) && size==bytes);
}
int main(void) {
  clipboard_share_snapshot("bad");
  clipboard_share_snapshot(ticket+3);
  assert(!frames);
  check("X",0);
  assert(clipboard_copy_private("private"));
  check("X",0);
  char text[16385];
  memset(text,'A',16319);
  strcpy(text+16319,"漢字");
  assert(clipboard_copy(text));
  check("TTE",strlen(text));
  char *image=malloc(32769);
  memset(image,'A',32768);
  memcpy(image,"iVBORw0KGgo",11);
  image[32768]=0;
  assert(clipboard_take_image(image,32768));
  check("PPPE",32768);
  clipboard_begin_files();
  strcpy(clipboard_files.path,"/home/agenticos");
  clipboard_files.group.count=2;
  clipboard_files.group.names=calloc(2,sizeof(char*));
  clipboard_files.group.names[0]=strdup("A");
  clipboard_files.group.names[1]=strdup("B");
  check("FFE",34);
  clipboard_clear();
  check("X",0);
  puts("guest clipboard OK");
}
