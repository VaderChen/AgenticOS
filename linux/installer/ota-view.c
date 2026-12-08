#define _POSIX_C_SOURCE 200809L
#include "ota-view.h"
#include "view.h"
#include "../collection.h"
#include "../controls.h"
#include "../power.h"
#include "../surface.h"
#include "strings.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

struct Update { char phase[20], version[60], token[65], items[768], error[450]; int percent; unsigned long long bytes; };
static struct Update update;
static char offered[65];
static pid_t worker;
static uint64_t next_read, next_check;
static bool initialized;
static bool media_window_opened;
static bool have_status;
static bool restart_focused;
static struct stat previous_status;
bool ota_view_from_media(void) {
    static int from_media = -1;
    if (from_media < 0) {
        static const char path[] = "/run/agenticos-enroll/agenticos-desktop";
        char exe[sizeof path];
        ssize_t n = readlink("/proc/self/exe", exe, sizeof exe);
        from_media = n == (ssize_t)(sizeof path - 1) && !memcmp(exe, path, sizeof path - 1);
    }
    return from_media != 0;
}
static bool phase(const char *s) { return !strcmp(update.phase,s); }
static bool busy(void) { return worker>0 || phase("downloading") || phase("installing") || phase("checking"); }
static bool restart_ready(void) { return phase("done") && update.percent == 100 && !busy(); }
static bool line(FILE *f, char *s, size_t cap) {
    if (!fgets(s,(int)cap,f)) return false;
    size_t n=strcspn(s,"\r\n"); if (!s[n] && !feof(f)) {int c;while((c=fgetc(f))!=EOF && c!='\n') {}}
    s[n]=0; return true;
}
static void start(bool apply) {
    bool media = ota_view_from_media();
    const char *key = media ? "/run/agenticos-enroll/ota-public.der" : "/etc/agenticos/ota-public.der";
    const char *client = media ? "/run/agenticos-enroll/agenticos" : "/opt/agenticos/agenticos";
    if (worker>0 || access(key,R_OK)) return;
    if (apply && (!phase("available") || strlen(update.token)!=64)) return;
    pid_t pid=fork();
    if (pid==0) {
        if(apply) execl(client,"agenticos","--ota","apply",update.token,(char*)NULL);
        else execl(client,"agenticos","--ota","check",(char*)NULL);
        _exit(127);
    }
    if (pid>0) {worker=pid;next_read=0;desktop_invalidate();}
}
void ota_view_open(void) {
    restart_focused=false;
    if (ota_view_from_media()) media_window_opened=true;
    if (!busy() && !phase("available") && !phase("done")) start(false);
}
void ota_view_poll(uint64_t now) {
    if (!initialized) { initialized=true; next_check=now+(ota_view_from_media()?86400000:20000); }
    if (now<next_read) return;
    bool visible=window_get(WIN_OTA)->open;
    if (worker>0) {
        int status;pid_t result=waitpid(worker,&status,WNOHANG);
        if(result==worker || (result<0 && errno==ECHILD)) {
            worker=0;
            if(visible)desktop_invalidate();
        }
    }
    // 從首次更新視窗返回時，讓桌面監督程序恢復原工作階段。
    if(media_window_opened && !visible && !worker) exit(0);
    next_read=now+(visible || worker>0 ? 200 : 3000);
    if (now>=next_check) {
        next_check=now+24ULL*60*60*1000;
        if (!install_view_active() && !busy() && !phase("done")) start(false);
    }
    const char *path="/run/agenticos-ota/status";
    struct stat st;
    if(stat(path,&st)){have_status=false;return;}
    // 狀態以 rename 整份替換。進行中的交易仍須檢查鎖，以便察覺異常中止。
    if(have_status && !busy() && st.st_dev==previous_status.st_dev && st.st_ino==previous_status.st_ino
        && st.st_size==previous_status.st_size && st.st_mtim.tv_sec==previous_status.st_mtim.tv_sec
        && st.st_mtim.tv_nsec==previous_status.st_mtim.tv_nsec)return;
    FILE *f=fopen(path,"r");if(!f)return;
    struct Update u={0};char n[32],bytes[40];
    bool ok=line(f,u.phase,sizeof u.phase)&&line(f,n,sizeof n)&&line(f,u.version,sizeof u.version)
        &&line(f,u.token,sizeof u.token)&&line(f,bytes,sizeof bytes)&&line(f,u.items,sizeof u.items)&&line(f,u.error,sizeof u.error);
    bool identified=fstat(fileno(f),&st)==0;
    fclose(f);if(!ok)return;
    u.percent=atoi(n);if(u.percent<0 || u.percent>100)return;
    u.bytes=strtoull(bytes,NULL,10);
    if (!worker && (!strcmp(u.phase,"checking") || !strcmp(u.phase,"downloading") || !strcmp(u.phase,"installing"))) {
        int fd=open("/run/agenticos-ota/lock",O_RDONLY);
        if(fd>=0){
            if(!flock(fd,LOCK_EX|LOCK_NB)){snprintf(u.phase,sizeof u.phase,"error");snprintf(u.error,sizeof u.error,"%s",tr(T_ota_interrupted));}
            close(fd);
        }
    }
    if(memcmp(&u,&update,sizeof u)) {
        if(strcmp(u.phase,update.phase))restart_focused=false;
        update=u;
        if(visible)desktop_invalidate();
    }
    if(identified){previous_status=st;have_status=true;}
    if(phase("available") && strlen(u.token)==64 && strcmp(offered,u.token)){
        memcpy(offered,u.token,sizeof offered);window_open(WIN_OTA);
    }
}
static void bar(int w,int y,unsigned title,int percent) {
    char value[12];snprintf(value,sizeof value,"%d%%",percent);
    label(25,y,tr(title),INK,1,w-76);label(w-65,y,value,DIM,1,w-15);
    rounded(25,y+25,w-50,9,4,LINE);int filled=(w-50)*percent/100;
    if(filled>0)rounded(25,y+25,filled,9,filled<8?filled/2:4,ACCENT);
}
static struct ControlRect retry_box(int w,int h) {
    return (struct ControlRect){w-54,h-48,40,36};
}
static struct ControlRect update_choice(int w,int h,bool accept) {
    return (struct ControlRect){accept ? w-212 : 12,h-48,accept ? 200 : w<480 ? 108 : 126,36};
}
static struct ControlRect restart_box(int h) {
    return (struct ControlRect){12,h-48,text_width(tr(T_ota_restart_now))+46,36};
}
void ota_view_draw(int w,int h) {
    bool transfer=phase("downloading")||phase("installing")||phase("done");
    unsigned title=phase("available")?T_ota_available:phase("current")?T_ota_current:phase("error")?T_ota_error:
        phase("done")?T_ota_done:phase("installing")?T_ota_install:phase("downloading")?T_ota_download:T_ota_check;
    int footer=h-48;
    control_card(8,8,w-16,footer-16);
    label(24,22,tr(title),INK,1,w-24);
    if(update.version[0]) {
        char description[128];snprintf(description,sizeof description,"%s   ·   %.1f MiB",update.version,update.bytes/1048576.0);
        label(24,53,description,DIM,1,w-20);
    }
    if(phase("available"))wrap(24,87,w-24,update.items,82,footer-15,INK);
    if(transfer) {
        bar(w,86,T_ota_download,phase("downloading")?update.percent:100);
        bar(w,142,T_ota_install,phase("downloading")?0:phase("done")?100:update.percent);
        if(phase("done"))wrap(24,200,w-24,tr(T_ota_restart_note),193,footer-10,DIM);
    }
    if(phase("error"))wrap(24,63,w-24,update.error,55,footer-10,DIM);
    if(!*update.phase||phase("checking"))linux_activity(w-53,20,ACCENT);
    if(phase("available")) {
        struct ControlRect later=update_choice(w,h,false), accept=update_choice(w,h,true);
        control_action(later.x,later.y,later.w,IC_CLOSE,tr(T_ota_later),false);
        control_action(accept.x,accept.y,accept.w,IC_INSTALL,tr(T_ota_accept),true);
    } else if(!busy()) {
        if(restart_ready()) {
            struct ControlRect box=restart_box(h);
            if(restart_focused)control_focus_outline(box);
            control_action(box.x,box.y,box.w,IC_RELOAD,tr(T_ota_restart_now),true);
        }
        control_icon_action(retry_box(w,h),IC_RELOAD,T_ota_retry,false);
    }
}
void ota_view_tap(int x,int y,int w,int h) {
    if(y<h-48 || y>=h-12 || busy())return;
    if(phase("available")) {
        if(control_contains(update_choice(w,h,true),x,y))start(true);
        else if(control_contains(update_choice(w,h,false),x,y))window_close(WIN_OTA);
    } else if(restart_ready() && control_contains(restart_box(h),x,y))power_restart();
    else if(control_contains(retry_box(w,h),x,y))start(false);
}
bool ota_view_key(unsigned key,bool down) {
    if(down && key==KEY_ESCAPE)window_close(WIN_OTA);
    if(down && key==KEY_F5 && !busy())start(false);
    if(down && restart_ready()) {
        if(key==KEY_TAB) {restart_focused=!restart_focused;desktop_invalidate();}
        else if(restart_focused&&(key==KEY_ENTER||key==KEY_KP_ENTER||key==KEY_SPACE)) {
            restart_focused=false;
            power_restart();
        }
    }
    return true;
}
