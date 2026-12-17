#pragma once
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
/* 每個工具視窗各有一條一般帳號的雙向管線，同時只接受一筆要求。 */
struct UartSession {
  pid_t child;
  int fd,node;
  bool asking;
  char path[32];
  unsigned request;
  size_t used;
  char *line;
  uint64_t deadline;
};
enum { UART_REPLY_LIMIT = 65536 };
/* 授權時只保留節點參照。使用者同意後才開啟 UART，避免事先重設裝置。 */
static bool uart_serial_name(const char *name) {
  static const char *const prefixes[]={"ttyUSB","ttyACM","ttyS","ttyAMA","ttyTHS","ttyHS",
                                       "ttySC","ttymxc","ttyO","ttySTM","ttyXRUSB","rfcomm"};
  for (size_t i=0;i<sizeof prefixes/sizeof *prefixes;i++) {
    size_t length=strlen(prefixes[i]);
    if (strncmp(name,prefixes[i],length)) continue;
    const char *number=name+length;
    size_t n=strspn(number,"0123456789");
    if (n && n<=6 && !number[n]) return true;
  }
  return false;
}
static bool uart_not_console(const char *name) {
  FILE *f=fopen("/sys/class/tty/console/active","r");
  if (!f) return false;
  char item[64];
  bool ok=true;
  while (fscanf(f,"%63s",item)==1) {
    if (!strcmp(item,name)) { ok=false; break; }
  }
  if (ferror(f)) ok=false;
  fclose(f);
  return ok;
}
static bool uart_transfer_fd(int channel,int device) {
  unsigned char accepted=device>=0;
  struct iovec buffer={.iov_base=&accepted,.iov_len=1};
  struct msghdr message={.msg_iov=&buffer,.msg_iovlen=1};
  union {struct cmsghdr align; unsigned char data[CMSG_SPACE(sizeof(int))];} control={0};
  if (accepted) {
    message.msg_control=control.data;
    message.msg_controllen=sizeof control.data;
    struct cmsghdr *header=CMSG_FIRSTHDR(&message);
    header->cmsg_level=SOL_SOCKET;
    header->cmsg_type=SCM_RIGHTS;
    header->cmsg_len=CMSG_LEN(sizeof device);
    memcpy(CMSG_DATA(header),&device,sizeof device);
  }
  return sendmsg(channel,&message,MSG_DONTWAIT|MSG_NOSIGNAL)==1;
}
static void uart_decided(void *context,bool approved) {
  struct UartSession *s=context;
  if (!s->asking) return;
  s->asking=false;
  int device=-1;
  struct stat selected,current;
  if (approved && s->request && s->fd>=0 && uart_not_console(s->path+5) &&
      !fstat(s->node,&selected) && !lstat(s->path,&current) &&
      selected.st_dev==current.st_dev && selected.st_ino==current.st_ino) {
    char ref[48];
    snprintf(ref,sizeof ref,"/proc/self/fd/%d",s->node);
    device=open(ref,O_RDWR|O_NOCTTY|O_NONBLOCK|O_CLOEXEC);
  }
  close(s->node);
  s->deadline=hal.millis()+3000;
  if (!uart_transfer_fd(s->fd,device)) s->deadline=0;
  if (device>=0) close(device);
}
static void uart_prompt(struct UartSession *s,const char *name) {
  struct stat info;
  char label[96],sys[80];
  if (uart_serial_name(name) && uart_not_console(name)) {
    snprintf(s->path,sizeof s->path,"/dev/%s",name);
    snprintf(sys,sizeof sys,"/sys/class/tty/%s/dev",name);
    s->node=open(s->path,O_PATH|O_NOFOLLOW|O_CLOEXEC);
    if (s->node>=0) {
      FILE *f=fopen(sys,"r");
      unsigned major_id,minor_id;
      bool valid=f && fscanf(f,"%u:%u",&major_id,&minor_id)==2 &&
          !fstat(s->node,&info) && S_ISCHR(info.st_mode) &&
          info.st_rdev==makedev(major_id,minor_id);
      if (f) fclose(f);
      snprintf(label,sizeof label,"UART  ·  %s",s->path);
      if (valid && screen_guard_request(T_connect,label,s,uart_decided)) {
        s->asking=true;
        return;
      }
      close(s->node);
    }
  }
  if (!uart_transfer_fd(s->fd,-1)) s->deadline=0;
}
static void uart_close(struct UartSession *s) {
  if (s->asking) screen_guard_cancel_request(s);
  if (s->request) webview_editor_reply(s->request,"E\tunavailable");
  if (s->fd>=0) close(s->fd);
  free(s->line);
  s->line=NULL;
  s->fd=-1;
  s->used=s->request=0;
  /* 關閉管線，讓子程序還原 termios 再結束。 */
  if (s->child>0) {
    pid_t done=waitpid(s->child,NULL,WNOHANG);
    if (done>0 || (done<0 && errno==ECHILD)) s->child=0;
  }
}
static void uart_poll(struct UartSession *s,bool locked) {
  if (s->child<=0) return;
  pid_t done=waitpid(s->child,NULL,WNOHANG);
  if (done>0 || (done<0 && errno==ECHILD)) {
    s->child=0;
    uart_close(s);
    return;
  }
  if (s->fd<0) return;
  if (s->asking) return;
  if (locked || (s->request && hal.millis()>=s->deadline)) { uart_close(s); return; }
  if (!s->request) return;
  ssize_t n=recv(s->fd,s->line+s->used,UART_REPLY_LIMIT-s->used,MSG_DONTWAIT);
  if (n<0 && (errno==EAGAIN || errno==EINTR)) return;
  if (n<=0) { uart_close(s); return; }
  s->used+=(size_t)n;
  if (s->line[s->used-1]=='\n') {
    s->line[s->used-1]=0;
    if (!strncmp(s->line,"authorize\t",10)) {
      s->used=0;
      uart_prompt(s,s->line+10);
      return;
    }
    webview_editor_reply(s->request,s->line);
    s->request=0;
    s->used=0;
  } else if (s->used==UART_REPLY_LIMIT) uart_close(s);
}
static void uart_send(struct UartSession *s,unsigned id,const char *text) {
  size_t length=strlen(text);
  if (!length || length>12288 || strchr(text,'\n') || s->request || (s->fd<0 && s->child>0)) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  s->request=id;
  s->deadline=hal.millis()+3000;
  if (s->fd<0) {
    char *args[]={"agenticos","--uart","desktop-session",NULL};
    s->line=malloc(UART_REPLY_LIMIT);
    if (!s->line) { uart_close(s); return; }
    s->child=desktop_start_helper("/opt/agenticos/agenticos",args,&s->fd,false);
    if (s->child<=0) { s->fd=-1; uart_close(s); return; }
  }
  char *line=s->line;
  memcpy(line,text,length);
  line[length]='\n';
  if (send(s->fd,line,length+1,MSG_DONTWAIT|MSG_NOSIGNAL)!=(ssize_t)length+1) uart_close(s);
}
