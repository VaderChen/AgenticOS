"""以本機 socket 驗證桌面接收決策，使用隔離目錄和模擬時鐘。"""
from pathlib import Path
import subprocess
import tempfile


s=Path('linux/connectivity/airdrop-settings.inc').read_text().split('static struct ControlRect drop_button')[0].replace('/etc/owly/desktop-always','marker')
source = ('''
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
#define WIN_SETTINGS 0
#define desktop_invalidate() ((void)0)
#define desktop_locale() 1
#define screen_guard_active() locked
#define power_waiting() 0
#define window_content_visible(x) 1
#define shell_settings_open_page(x) (drop.page=true)
static int locked;
''' +s+'''
pid_t desktop_start_helper(const char *p,char *const args[],int *out,bool merge){assert(0);return 0;}
int main(){
 int f[2];assert(socketpair(AF_UNIX,SOCK_STREAM,0,f)==0);
 drop_mode(2,1);assert(!access(DROP_ALWAYS,F_OK));
 drop_mode(1,10);assert(access(DROP_ALWAYS,F_OK) && drop.until==600010);
 drop.fd=f[0];drop.listener=true;drop.next=600010;
 for(int i=0;i<5;i++){
   char line[]="ask\\t42\\tPeer\\t1\\ttest.bin",buf[99]={0};
   drop_event(line,100);
   assert(drop.question==2);
   drop_answer(true,300);
   assert(recv(f[1],buf,98,MSG_DONTWAIT)<0);
   if(i==0)drop_answer(true,600);
   if(i==1)drop_answer(false,600);
   if(i==2)drop_tick(14600);
   if(i==3){locked=1;drop_tick(700);locked=0;}
   if(i==4){drop.page=false;drop_tick(700);}
   assert(recv(f[1],buf,98,MSG_DONTWAIT)>0);
   assert(!strcmp(buf,i==0?"yes 42\\n":"no 42\\n"));
 }
 drop_tick(600010);assert(!drop.mode&&drop.fd<0);
 puts("確認、取消、逾時、鎖屏、離頁及十分鐘到期通過");
}
''')

with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / "dialog"
    subprocess.run(["cc", "-Ilinux/connectivity", "-x", "c", "-", "-o", binary],
                   input=source, text=True, check=True)
    subprocess.run([binary], cwd=tmp, check=True)
