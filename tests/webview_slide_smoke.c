/* 透過正式服務與 WebKit 檢查放映事件，無須開啟個人文件。 */
#include "../linux/webview/protocol.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

static int peer;
static void send_command(unsigned type,unsigned x,unsigned y,const char *data) {
  struct WebPacket p = {type,x,y,data ? strlen(data) : 0};
  assert(write(peer,&p,sizeof p)==sizeof p);
  if (p.bytes) assert(write(peer,data,p.bytes)==(ssize_t)p.bytes);
}
static struct WebPacket receive(unsigned type,const char *text) {
  for (;;) {
    struct WebPacket p;
    assert(recv(peer,&p,sizeof p,MSG_WAITALL)==sizeof p);
    assert(p.bytes<=WEB_MAX_PIXELS*4);
    char *body=calloc(p.bytes+1,1);
    assert(body && (!p.bytes || recv(peer,body,p.bytes,MSG_WAITALL)==(ssize_t)p.bytes));
    if (p.type==WEB_FRAME || p.type==WEB_FRAME_DMA) {
      assert(web_size(p.x,p.y) && p.bytes==p.x*p.y*4);
      free(body);
      send_command(WEB_ACK,0,0,NULL);
      continue;
    }
    if (p.type!=type) fprintf(stderr,"預期封包 %u，收到 %u，長度 %u\n",type,p.type,p.bytes);
    assert(p.type==type && !strcmp(text,body));
    free(body);
    return p;
  }
}
int main(int argc,char **argv) {
  int pair[2];
  assert(argc==2 && socketpair(AF_UNIX,SOCK_STREAM,0,pair)==0);
  alarm(25);
  pid_t pid=fork();
  assert(pid>=0);
  if (!pid) {
    close(pair[0]);
    assert(dup2(pair[1],0)==0 && dup2(pair[1],1)==1);
    close(pair[1]);
    execl(argv[1],argv[1],(char *)NULL);
    _exit(127);
  }
  close(pair[1]);
  peer=pair[0];
  unsigned support=receive(WEB_READY,"").x;
  assert((support & WEB_SLIDE_REVERSE_SUPPORT) && (support & WEB_SLIDE_SUPPORT) && (support & WEB_SLIDE_INK_SUPPORT) && (support & WEB_SLIDE_COLOR_SUPPORT) && (support & WEB_SLIDE_HIGHLIGHT_SUPPORT) && (support & WEB_SLIDE_HISTORY_SUPPORT) && (support & WEB_SLIDE_SHUFFLE_SUPPORT) && (support & WEB_SLIDE_BOOKMARK_SUPPORT) && (support & WEB_SLIDE_REDO_SUPPORT));
  assert(support & WEB_DROP_TEXT_SUPPORT);
  send_command(WEB_FEATURES,WEB_DROP_TEXT_SUPPORT|WEB_DIRECT_LOAD|WEB_EDITOR_SUPPORT|WEB_EDITOR_OPEN_SUPPORT,0,NULL);
  send_command(WEB_SCRIPT,0,0,"const report=s=>window.webkit.messageHandlers.documentEditor.postMessage(s);"
    "window.addEventListener('agenticos-editor-open',()=>report('ready'));"
    "document.addEventListener('input',e=>report(e.inputType+'|'+e.target.value));"
    "window.addEventListener('agenticos-slide',e=>report(String(e.detail)));");
  send_command(WEB_LOAD,320,200,"<!doctype html><script defer src='/app.js'></script><body style='margin:0'>"
    "<style>input,textarea{display:block;height:32px;width:160px;box-sizing:border-box}</style>"
    "<input type=password><input readonly><input disabled><input maxlength=3><textarea></textarea></body>");
  send_command(WEB_EDITOR_OPEN,0,0,NULL);
  send_command(WEB_EDITOR_REPLY,receive(WEB_EDITOR_REQUEST,"ready").x,0,"OK");
  const char *sample="文字 ' \" <b> &\\n\n第二行";
  for (unsigned y=16;y<128;y+=32) send_command(WEB_DROP_TEXT,20,y,"禁止寫入");
  send_command(WEB_DROP_TEXT,20,144,sample);
  char result[160];
  snprintf(result,sizeof result,"insertFromDrop|%s",sample);
  send_command(WEB_EDITOR_REPLY,receive(WEB_EDITOR_REQUEST,result).x,0,"OK");
  puts("WebView 文字放下、特殊字元、密碼與唯讀欄位測試通過");
  send_command(WEB_SLIDE_ACTION,999,0,NULL);
  for (unsigned i=0;web_slide_action(i);++i) {
    send_command(WEB_SLIDE_ACTION,i,0,NULL);
    send_command(WEB_EDITOR_REPLY,receive(WEB_EDITOR_REQUEST,web_slide_action(i)).x,0,"OK");
  }
  send_command(WEB_SLIDE_ACTION,UINT32_MAX,WEB_SLIDE_PAGE_MAX+1,NULL);
  send_command(WEB_SLIDE_ACTION,UINT32_MAX,42,NULL);
  send_command(WEB_EDITOR_REPLY,receive(WEB_EDITOR_REQUEST,"42").x,0,"OK");
  send_command(WEB_SLIDE_RANGE,4,2,NULL);
  send_command(WEB_SLIDE_RANGE,0,2,NULL);
  send_command(WEB_SLIDE_RANGE,1,WEB_SLIDE_PAGE_MAX+1,NULL);
  send_command(WEB_SLIDE_RANGE,2,5,NULL);
  send_command(WEB_EDITOR_REPLY,receive(WEB_EDITOR_REQUEST,"2-5").x,0,"OK");
  send_command(WEB_CLOSE,0,0,NULL);
  close(peer);
  int status;
  assert(waitpid(pid,&status,0)==pid && WIFEXITED(status) && !WEXITSTATUS(status));
  puts("原生 WebView 放映動作往返通過");
}
