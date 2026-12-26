// 與系統設定共用視窗。掃描、無線切換及收檔都由桌面帳號執行。
#include "../monitor/monitor-view.h"
#include <sys/socket.h>
#include <sys/wait.h>
#include <signal.h>
#define DROP_ALWAYS "/etc/owly/desktop-always"
static struct {
  bool init,page,listener,scanning,error,saved;
  int mode,choice,question,fd;
  pid_t child;
  uint64_t until,next,deadline,tick,shown;
  size_t used;
  char line[4096],offer[1900],request[24],sender[512];
} drop={.fd=-1};
static const char *drop_text(unsigned id) {
  static const char *const languages[][4]={
    {"Off","關閉","オフ","끔"},
    {"On for 10 minutes","開啟十分鐘","10 分間オン","10분간 켜기"},
    {"Always on","永遠開啟","常にオン","항상 켜기"},
    {"Bluetooth standby","藍牙待命","Bluetooth 待機中","블루투스 대기"},
    {"AirDrop nearby. Open a temporary channel?","偵測到附近的 AirDrop，要開啟臨時通道嗎？","近くの AirDrop に接続しますか？","근처 AirDrop에 연결할까요?"},
    {"Wi-Fi and remote sessions may disconnect temporarily.","Wi-Fi 和遠端連線可能暫時中斷。","Wi-Fi とリモート接続が一時中断する場合があります。","Wi-Fi 및 원격 연결이 잠시 중단될 수 있습니다."},
    {"Confirm","確認","確認","확인"},
    {"Cancel","取消","キャンセル","취소"},
    {"Accept from this sender?","確認接收以下內容？","受信しますか？","수신할까요?"},
    {"Waiting for a transfer","等待傳送請求","転送待ち","전송 대기 중"},
    {"Check Bluetooth and the AirDrop service","請檢查藍牙及 AirDrop 服務","Bluetooth と AirDrop を確認してください","블루투스와 AirDrop 확인"},
    {"Saved to Downloads/AirDrop","已儲存至 Downloads/AirDrop","Downloads/AirDrop に保存済み","Downloads/AirDrop에 저장됨"},
    {"Every transfer needs approval. Idle listening uses Bluetooth.","待命只用藍牙。每次傳輸前都需要確認。","待機中は Bluetooth のみ使用。転送ごとに確認します。","블루투스로 대기하고 전송마다 확인합니다."},
    {"Receiving…","接收中…","受信中…","수신 중…"},
    {"Starting…","啟動中…","起動中…","시작 중…"}
  };
  unsigned lang=desktop_locale();
  return languages[id][lang<4?lang:0];
}
static void drop_stop(void) {
  if (drop.fd>=0) close(drop.fd);
  drop.fd=-1;
  if (drop.child>0 && !drop.listener) kill(drop.child,SIGTERM);
  drop.question=0;drop.used=0;drop.scanning=false;
}
static void drop_mode(int mode,uint64_t now) {
  if (mode==2) {
    int fd=open(DROP_ALWAYS,O_WRONLY|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);
    if (fd<0) {drop.error=true;desktop_invalidate();return;}
    close(fd);
  } else if (unlink(DROP_ALWAYS) && errno!=ENOENT) {
    drop.error=true;desktop_invalidate();return;
  }
  drop_stop();
  drop.choice=drop.mode=mode;
  drop.until=mode==1?now+600000:0;
  drop.next=now;drop.error=drop.saved=false;
  desktop_invalidate();
}
static void drop_start(bool listen,uint64_t now) {
  char *args[]={"agenticos","--airdrop",listen?"desktop-listen":"ble-wait",NULL};
  drop.listener=listen;
  drop.scanning=false;
  drop.used=0;
  drop.child=desktop_start_helper("/opt/agenticos/agenticos",args,&drop.fd,false);
  drop.error=drop.child<=0;
  drop.next=now+15000;
  desktop_invalidate();
}
static void drop_ask(int question,uint64_t now) {
  if (screen_guard_active() || power_waiting()) {drop_stop();return;}
  shell_settings_open_page("airdrop");
  drop.question=question;drop.shown=now;drop.deadline=now+(question==1?20000:14500);
  desktop_invalidate();
}
static void drop_answer(bool yes,uint64_t now) {
  if (!drop.question || (yes && (now<drop.shown+400 || now>=drop.deadline))) return;
  if (drop.question==1) {
    if (yes && drop.child>0) return;
    drop.next=now+30000;
    if (yes) drop_start(true,now);
  } else if (drop.fd>=0) {
    char reply[40];
    int n=snprintf(reply,sizeof reply,"%s %s\n",yes?"yes":"no",drop.request);
    if (send(drop.fd,reply,n,MSG_DONTWAIT|MSG_NOSIGNAL)!=n) drop_stop();
  }
  drop.question=0;
  desktop_invalidate();
}
static void drop_event(char *line,uint64_t now) {
  if (!strcmp(line,"listening")) {drop.scanning=true;drop.error=false;}
  else if (!strcmp(line,"wake")) drop_ask(1,now);
  else if (!strncmp(line,"ask\t",4)) {
    char *state=NULL,*id=strtok_r(line+4,"\t",&state),*sender=strtok_r(NULL,"\t",&state);
    char *count=strtok_r(NULL,"\t",&state),*items=strtok_r(NULL,"\t",&state);
    if (!id||!sender||!count||!items||strlen(id)>=sizeof drop.request) return;
    snprintf(drop.request,sizeof drop.request,"%s",id);
    snprintf(drop.sender,sizeof drop.sender,"%s  ·  %s",sender,count);
    snprintf(drop.offer,sizeof drop.offer,"%s",items);
    drop_ask(2,now);
  } else if (!strcmp(line,"receiving")) drop.scanning=true;
  else if (!strcmp(line,"saved")) drop.saved=true;
  desktop_invalidate();
}
static void drop_tick(uint64_t now) {
  if (!drop.init) {
    drop.init=true;
    if (!access(DROP_ALWAYS,F_OK)) drop.choice=drop.mode=2;
  }
  if (!drop.mode && drop.child<=0) return;
  if (drop.until && now>=drop.until) {drop_stop();drop.mode=drop.choice=0;drop.until=0;desktop_invalidate();}
  if (drop.question && (now>=drop.deadline || !drop.page || screen_guard_active() || !window_content_visible(WIN_SETTINGS))) drop_answer(false,now);
  if (drop.fd>=0) {
    char buf[4096];ssize_t n=recv(drop.fd,buf,sizeof buf,MSG_DONTWAIT);
    for (ssize_t i=0;i<n && drop.fd>=0;i++) {
      if (buf[i]=='\n') {drop.line[drop.used]=0;drop_event(drop.line,now);drop.used=0;}
      else if (drop.used+1<sizeof drop.line) drop.line[drop.used++]=buf[i];
      else drop_stop();
    }
    if (!n || (n<0 && errno!=EAGAIN && errno!=EINTR)) {close(drop.fd);drop.fd=-1;}
  }
  if (drop.child>0 && drop.fd<0) {
    int status=0;
    if (waitpid(drop.child,&status,WNOHANG)!=0) {
      drop.child=0;
      if (drop.listener) drop.question=0;
      drop.scanning=false;
      drop.error=drop.mode && WIFEXITED(status) && WEXITSTATUS(status);
      drop.next=now+(drop.error?15000:drop.listener?8000:30000);
      desktop_invalidate();
    }
  }
  if (drop.mode && !drop.question && drop.child<=0 && now>=drop.next && !screen_guard_active()) drop_start(false,now);
  if (drop.page && window_content_visible(WIN_SETTINGS) && now>=drop.tick) {drop.tick=now+1000;desktop_invalidate();}
}
static struct ControlRect drop_button(int w,int i) {
  if (i<3) return control_segment((struct ControlRect){24,70,w-48,38},i,3);
  return (struct ControlRect){w-(i==3?248:128),212,108,36};
}
static void drop_draw(int w) {
  control_detail_title(12,w-12,"AirDrop",T_back);
  control_card(10,50,w-20,215);
  if (drop.question) {
    uint64_t now=hal.millis();
    char countdown[24];
    snprintf(countdown,sizeof countdown,"%u s",drop.deadline>now?(unsigned)((drop.deadline-now+999)/1000):0);
    control_fit_caption((struct ControlRect){24,212,w-280,36},countdown,DIM,14,false);
    control_fit_caption((struct ControlRect){24,62,w-48,36},drop_text(drop.question==1?4:8),INK,17,false);
    control_ellipsis((struct ControlRect){24,106,w-48,36},drop.question==1?drop_text(5):drop.sender,INK,15);
    if (drop.question==2) control_ellipsis((struct ControlRect){24,149,w-48,38},drop.offer,INK,15);
    control_action(w-248,212,108,IC_CLOSE,drop_text(7),false);
    control_action(w-128,212,108,IC_CHECK,drop_text(6),true);
    return;
  }
  for(int i=0;i<3;i++){
    struct ControlRect r=drop_button(w,i);
    control_face(r.x+2,r.y,r.w-4,r.h,drop.choice==i);
    control_fit_caption(r,drop_text(i),drop.choice==i?ON_ACCENT:INK,15,true);
  }
  control_fit_caption((struct ControlRect){24,118,w-48,36},drop_text(12),DIM,14,false);
  unsigned state=drop.error?10:!drop.mode?0:drop.listener&&drop.fd>=0?(drop.scanning?13:9):drop.scanning?3:14;
  char info[256];uint64_t now=hal.millis(),left=drop.until>now?(drop.until-now+999)/1000:0;
  snprintf(info,sizeof info,"%s  %s",drop_text(state),drop.saved?drop_text(11):"");
  control_fit_caption((struct ControlRect){24,163,w-48,32},info,drop.error?DANGER_INK:INK,14,false);
  if (left) {
    snprintf(info,sizeof info,"%u:%02u",(unsigned)(left/60),(unsigned)(left%60));
    control_fit_caption((struct ControlRect){24,212,w-160,36},info,DIM,16,false);
  }
  control_action(w-128,212,108,IC_CHECK,tr(T_settings_port_save),true);
}
static void drop_tap(int x,int y,int w) {
  if(control_contains(control_detail_back(12),x,y)){
    drop_answer(false,hal.millis());drop.page=false;desktop_invalidate();return;
  }
  if(drop.question){
    for(int i=3;i<=4;i++) if(control_contains(drop_button(w,i),x,y)) drop_answer(i==4,hal.millis());
  }else{
    for(int i=0;i<3;i++) if(control_contains(drop_button(w,i),x,y)) {drop.choice=i;desktop_invalidate();}
    if(control_contains(drop_button(w,4),x,y))drop_mode(drop.choice,hal.millis());
  }
}
