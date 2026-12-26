/* 透過桌面實際的非阻塞管線接上測試容器內的一般使用者程序。 */
#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <stdlib.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/wait.h>
static uint64_t now(void) {
  struct timespec value;
  clock_gettime(CLOCK_MONOTONIC,&value);
  return (uint64_t)value.tv_sec*1000+value.tv_nsec/1000000;
}
static struct {uint64_t (*millis)(void);} hal={now};
static pid_t desktop_start_helper(const char *path,char *const args[],int *out,bool merge) {
  assert(!merge && getuid()!=0);
  int sockets[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,sockets));
  pid_t pid=fork();
  assert(pid>=0);
  if (!pid) {
    assert(dup2(sockets[1],0)==0 && dup2(sockets[1],1)==1);
    execv(path,args);
    _exit(127);
  }
  close(sockets[1]);
  *out=sockets[0];
  return pid;
}
static void webview_editor_reply(unsigned id,const char *text) {
  assert(id==1);
  puts(text);
  fflush(stdout);
}
enum { T_connect=1 };
static bool screen_guard_request(unsigned action,const char *label,void *ctx,void (*finish)(void*,bool)) {
  assert(action==T_connect && label && ctx && finish);
  return false;
}
static void screen_guard_cancel_request(void *ctx) { assert(ctx); }
#include "../linux/apps/app-uart.h"
int main(void) {
  assert(uart_serial_name("ttyACM0") && uart_serial_name("ttyUSB12"));
  assert(!uart_serial_name("console") && !uart_serial_name("tty0") &&
         !uart_serial_name("ttyACM0/../mem") && !uart_serial_name("ttyUSB"));
  int pair[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
  assert(uart_transfer_fd(pair[0],-1));
  char byte=1;
  assert(read(pair[1],&byte,1)==1 && !byte);
  close(pair[0]); close(pair[1]);
  struct UartSession state={.fd=-1};
  char line[16384];
  while (fgets(line,sizeof line,stdin)) {
    line[strcspn(line,"\n")]=0;
    uart_send(&state,1,line);
    while (state.request) {
      struct pollfd event={state.fd,POLLIN,0};
      poll(&event,1,50);
      uart_poll(&state,false);
    }
  }
  uart_poll(&state,true);
  assert(state.fd==-1);
  if (state.child>0) assert(waitpid(state.child,NULL,0)==state.child);
}
