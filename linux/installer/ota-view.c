#define _POSIX_C_SOURCE 200809L
#include "ota-view.h"
#include "view.h"
#include "../ui/collection.h"
#include "../display/host-display.h"
#include "../../kernel/kernel.h"
#include "../ui/controls.h"
#include "../monitor/monitor-view.h"
#include "../shell/power.h"
#include "../ui/surface.h"
#include "strings.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/socket.h>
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

enum { HISTORY_ROWS = 24, HISTORY_COMPONENTS = 64, HISTORY_BYTES = 512*1024 };
struct HistoryRow {
    char *time, *target, *source, *components;
    unsigned outcome;
    size_t count, shown;
};
static struct {
    struct HistoryRow rows[HISTORY_ROWS];
    struct ScrollBarInput scroll;
    char *text;
    size_t used, capacity, total, selected, top, detail_top;
    uint64_t deadline;
    pid_t pid;
    int fd;
    bool open, requested, detail, failed;
} history = {.fd=-1};

static char *take_field(char **text, char separator) {
    char *field = *text;
    if (field) {
        char *end = strchr(field,separator);
        if (end) *end = 0;
        *text = end ? end+1 : NULL;
    }
    return field;
}
static bool history_decode(void) {
    if (history.used < 3 || history.text[history.used-1] != '\n') return false;
    char *next = history.text;
    if (strcmp(take_field(&next,'\n'),"v1")) return false;
    while (*next) {
        if (history.total == HISTORY_ROWS) return false;
        char *fields = take_field(&next,'\n');
        struct HistoryRow row = {0};
        row.time = take_field(&fields,'\t');
        const char *code = take_field(&fields,'\t');
        row.target = take_field(&fields,'\t');
        row.source = take_field(&fields,'\t');
        const char *count = take_field(&fields,'\t');
        row.components = take_field(&fields,'\t');
        if (!row.components || fields || !*row.time || !*row.target || !*count) return false;
        if (!strcmp(code,"pending")) row.outcome = T_ota_history_pending;
        else if (!strcmp(code,"installed")) row.outcome = T_ota_done;
        else if (!strcmp(code,"failed")) row.outcome = T_ota_error;
        else if (!strcmp(code,"interrupted")) row.outcome = T_ota_history_interrupted;
        else return false;
        char *end;
        errno = 0;
        unsigned long parsed = strtoul(count,&end,10);
        if (errno || *end || count[0] < '0' || count[0] > '9') return false;
        row.count = parsed;
        if (*row.components) {
            row.shown = 1;
            for (const char *p=row.components; (p=strchr(p,'|')); ++p) ++row.shown;
        }
        if (row.shown > HISTORY_COMPONENTS || row.shown > row.count) return false;
        history.rows[history.total++] = row;
    }
    return true;
}
static void history_close_fd(void) {
    if (history.fd >= 0) close(history.fd);
    history.fd = -1;
}
static void history_cancel(void) {
    if (history.pid > 0 && history.deadline) kill(history.pid,SIGKILL);
    history.deadline = 0;
    history_close_fd();
}
static void history_reset(void) {
    history_cancel();
    free(history.text);
    history.text = NULL;
    history.used = history.capacity = history.total = history.selected = history.top = history.detail_top = 0;
    history.scroll = (struct ScrollBarInput){0};
    history.detail = history.failed = false;
}
static void history_show(bool open) {
    history_reset();
    history.open = history.requested = open;
    desktop_invalidate();
}
static void history_refresh(void) {
    if (history.pid > 0 || history.requested) return;
    history_show(true);
}
static bool history_read(void) {
    char chunk[4096];
    for (;;) {
        ssize_t count = read(history.fd,chunk,sizeof chunk);
        if (count == 0) { history_close_fd(); return true; }
        if (count < 0) {
            if (errno == EINTR) continue;
            return errno == EAGAIN || errno == EWOULDBLOCK;
        }
        size_t needed = history.used+(size_t)count+1;
        if (needed > HISTORY_BYTES || memchr(chunk,0,(size_t)count)) return false;
        if (needed > history.capacity) {
            size_t capacity = history.capacity ? history.capacity*2 : sizeof chunk*2;
            while (capacity < needed) capacity *= 2;
            char *buffer = realloc(history.text,capacity);
            if (!buffer) return false;
            history.text = buffer;
            history.capacity = capacity;
        }
        memcpy(history.text+history.used,chunk,(size_t)count);
        history.used += (size_t)count;
        history.text[history.used] = 0;
    }
}
static void history_poll(uint64_t now) {
    if (history.pid > 0) {
        if (history.deadline && (now >= history.deadline ||
            (history.fd >= 0 && !history_read()))) history_cancel();
        if (history.fd >= 0) return;
        int status = 0;
        pid_t result = waitpid(history.pid,&status,WNOHANG);
        if (!result || (result < 0 && errno == EINTR)) return;
        history.pid = 0;
        if (history.open && !history.requested) {
            history.failed = !history.deadline || result < 0 ||
                !WIFEXITED(status) || WEXITSTATUS(status) != 0 || !history_decode();
            if (history.failed) history.total = 0;
            desktop_invalidate();
        }
        history.deadline = 0;
    }
    if (history.open && history.requested) {
        char *args[] = {"agenticos","--ota","history","--ui",NULL};
        history.requested = false;
        history.deadline = now+5000;
        history.pid = desktop_start_helper("/opt/agenticos/agenticos",args,&history.fd,false);
        if (history.pid > 0 && history.fd >= 0 && fcntl(history.fd,F_SETFL,O_NONBLOCK) == 0) {
            shutdown(history.fd,SHUT_WR);
        } else {
            history_cancel();
            history.failed = true;
            desktop_invalidate();
        }
    }
    if (history.open && scroll_bar_tick(&history.scroll,now)) desktop_invalidate();
}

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
static bool restart_ready(void) { return (phase("done") || phase("staged")) && update.percent == 100 && !busy(); }
static bool line(FILE *f, char *s, size_t cap) {
    if (!fgets(s,(int)cap,f)) return false;
    size_t n=strcspn(s,"\r\n"); if (!s[n] && !feof(f)) {int c;while((c=fgetc(f))!=EOF && c!='\n') {}}
    s[n]=0; return true;
}
static void start(bool apply) {
    if (apply && (!phase("available") || strlen(update.token)!=64)) return;
    if (linux_host_fullscreen_supported()) {
        if (apply) {
            char command[72];
            snprintf(command,sizeof command,"apply\t%s",update.token);
            send_frame((char)HOST_OTA_FRAME,command);
        } else send_frame((char)HOST_OTA_FRAME,"check");
        next_read=0;
        return;
    }
    bool media = ota_view_from_media();
    const char *key = media ? "/run/agenticos-enroll/ota-public.der" : "/etc/agenticos/ota-public.der";
    const char *client = media ? "/run/agenticos-enroll/agenticos" : "/opt/agenticos/agenticos";
    if (worker>0 || access(key,R_OK)) return;
    pid_t pid=fork();
    if (pid==0) {
        if(apply) execl(client,"agenticos","--ota","apply",update.token,(char*)NULL);
        else execl(client,"agenticos","--ota","check",(char*)NULL);
        _exit(127);
    }
    if (pid>0) {worker=pid;next_read=0;desktop_invalidate();}
}
static void restart_update(void) {
    if (linux_host_fullscreen_supported()) send_frame((char)HOST_OTA_FRAME,"restart");
    else power_restart();
}
void ota_view_open(void) {
    restart_focused=false;
    if (ota_view_from_media()) media_window_opened=true;
    if (!busy() && !phase("available") && !restart_ready()) start(false);
}
void ota_view_poll(uint64_t now) {
    if (!initialized) { initialized=true; next_check=now+(ota_view_from_media()?86400000:20000); }
    if (history.open && !window_get(WIN_OTA)->open) history_show(false);
    if (history.open || history.pid > 0) history_poll(now);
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
        if (!install_view_active() && !busy() && !restart_ready()) start(false);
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
static struct ControlRect history_box(int w) { return control_quick_button(w-53,12); }
static struct ListView history_list(int w,int h) {
    int y = history.detail ? 150 : 54;
    return list_view((struct ControlRect){14,y,w-32,h-y-12},history.detail ? 28 : 48);
}
static size_t *history_offset(void) { return history.detail ? &history.detail_top : &history.top; }
static size_t history_count(void) {
    return history.detail ? history.rows[history.selected].shown : history.total;
}
static struct ScrollBar history_bar(struct ListView list) {
    size_t count = history_count();
    size_t last = scroll_last(count,(size_t)list.rows);
    size_t *top = history_offset();
    if (*top > last) *top = last;
    return scroll_bar((struct ControlRect){list.area.x+list.area.w,list.area.y,14,list.area.h},
                      count,(size_t)list.rows,*top);
}
static void history_draw(int w,int h) {
    const struct HistoryRow *selected = &history.rows[history.selected];
    control_detail_title(16,w-61,history.detail ? selected->target : tr(T_ota_history),T_back);
    if (history.requested || (history.pid > 0 && !history.failed)) {
        linux_activity(w-53,20,ACCENT);
        row_label(16,56,w-32,42,tr(T_ota_history_loading),DIM,1,false);
        return;
    }
    control_icon_action(history_box(w),IC_RELOAD,T_hardware_refresh,false);
    if (history.failed || history.total == 0) {
        row_label(16,56,w-32,42,tr(history.failed ? T_ota_history_read_error : T_ota_history_empty),DIM,1,false);
        return;
    }
    if (history.detail) {
        char line[128];
        snprintf(line,sizeof line,"%s  ·  %s",selected->time,tr(selected->outcome));
        label(18,55,line,INK,1,w-16);
        snprintf(line,sizeof line,"%s  %s",tr(T_ota_history_source),*selected->source?selected->source:"—");
        label(18,84,line,DIM,1,w-16);
        snprintf(line,sizeof line,tr(T_ota_history_components),selected->shown,selected->count);
        label(18,115,line,DIM,1,w-16);
    }
    struct ListView list = history_list(w,h);
    struct ScrollBar bar = history_bar(list);
    size_t top = *history_offset();
    const char *part = history.detail ? selected->components : NULL;
    if (part) {
        for (size_t i=0;i<top;++i) part = strchr(part,'|')+1;
    }
    for (int i=0;i<list.rows && top+(size_t)i<history_count();++i) {
        size_t row = top+(size_t)i;
        struct ControlRect box = list_view_row(list,i);
        list_view_row_draw(box,!history.detail && row==history.selected,row%2==0);
        if (history.detail) {
            char component[160];
            size_t n = strcspn(part,"|");
            snprintf(component,sizeof component,"%.*s",(int)n,part);
            part += n + (part[n] == '|');
            row_label(box.x+8,box.y,box.w-16,box.h,component,INK,1,false);
        } else {
            const struct HistoryRow *entry = &history.rows[row];
            char line[128];
            snprintf(line,sizeof line,"%s  ·  %s",entry->time,tr(entry->outcome));
            row_label(box.x+8,box.y+3,box.w-40,22,entry->target,INK,1,false);
            row_label(box.x+8,box.y+23,box.w-40,20,line,DIM,1,false);
            linux_icon(IC_FORWARD,box.x+box.w-25,box.y+15,16,DIM,0);
        }
    }
    scroll_bar_draw(bar,&history.scroll);
}
static void history_detail(bool show) {
    history.detail = show;
    history.detail_top = 0;
    history.scroll = (struct ScrollBarInput){0};
    desktop_invalidate();
}
static void history_back(void) {
    if (history.detail) history_detail(false);
    else history_show(false);
}
static void history_tap(int x,int y,int w,int h) {
    if (control_contains(control_detail_back(16),x,y)) { history_back(); return; }
    if (control_contains(history_box(w),x,y)) { history_refresh(); return; }
    struct ListView list = history_list(w,h);
    if (scroll_bar_press(history_bar(list),&history.scroll,x,y,linux_retention_ms(),history_offset())) {
        desktop_invalidate();
        return;
    }
    int row = list_view_hit(list,x,y);
    if (!history.detail && row >= 0 && history.top+(size_t)row < history.total) {
        history.selected = history.top+(size_t)row;
        history_detail(true);
    }
}
void ota_view_scroll(int x,int y,int w,int h,int lines) {
    if (!history.open) return;
    struct ListView list = history_list(w,h);
    if (!control_contains(list.area,x,y)) return;
    struct ScrollBar bar = history_bar(list);
    if (!bar.last) return;
    size_t *top = history_offset();
    *top = scroll_step(*top,bar.last,lines);
    scroll_bar_show(&history.scroll,linux_retention_ms());
    desktop_invalidate();
}
void ota_view_hover(int x,int y,int w,int h) {
    if (history.open && scroll_bar_hover(history_bar(history_list(w,h)),&history.scroll,x,y,linux_retention_ms()))
        desktop_invalidate();
}
bool ota_view_motion(int y,int w,int h,bool down) {
    if (!history.open || !history.scroll.dragging) return false;
    scroll_bar_motion(history_bar(history_list(w,h)),&history.scroll,y,down,linux_retention_ms(),history_offset());
    desktop_invalidate();
    return true;
}
static void history_key(unsigned key,int w,int h) {
    if (key==KEY_ESCAPE || key==KEY_BACKSPACE) { history_back(); return; }
    if (key==KEY_F5) { history_refresh(); return; }
    if (!history.total) return;
    if (!history.detail && (key==KEY_ENTER || key==KEY_KP_ENTER || key==KEY_SPACE)) {
        history_detail(true);
        return;
    }
    struct ListView list = history_list(w,h);
    int page = list.rows > 0 ? list.rows : 1;
    int delta;
    switch (key) {
    case KEY_UP: delta=-1; break;
    case KEY_DOWN: delta=1; break;
    case KEY_PAGEUP: delta=-page; break;
    case KEY_PAGEDOWN: delta=page; break;
    case KEY_HOME: delta=-HISTORY_COMPONENTS; break;
    case KEY_END: delta=HISTORY_COMPONENTS; break;
    default: return;
    }
    if (history.detail) {
        struct ScrollBar bar = history_bar(list);
        history.detail_top = scroll_step(history.detail_top,bar.last,delta);
    }
    else {
        history.selected = scroll_step(history.selected,history.total-1,delta);
        if (history.selected < history.top) history.top = history.selected;
        if (history.selected >= history.top+(size_t)page) history.top = history.selected-(size_t)page+1;
    }
    scroll_bar_show(&history.scroll,linux_retention_ms());
    desktop_invalidate();
}
void ota_view_draw(int w,int h) {
    if (history.open) { history_draw(w,h); return; }
    bool show_history = !ota_view_from_media();
    bool staged=phase("staged");
    bool transfer=phase("downloading")||phase("installing")||phase("done")||staged;
    unsigned title=phase("available")?T_ota_available:phase("current")?T_ota_current:phase("error")?T_ota_error:
        phase("done")?T_ota_done:staged?T_ota_staged:phase("installing")?T_ota_install:phase("downloading")?T_ota_download:T_ota_check;
    int footer=h-48;
    control_card(8,8,w-16,footer-16);
    label(24,22,tr(title),INK,1,w-(show_history ? 64 : 24));
    if (show_history) control_icon_action(history_box(w),IC_TIME,T_ota_history,false);
    if(update.version[0]) {
        char description[128];snprintf(description,sizeof description,"%s   ·   %.1f MiB",update.version,update.bytes/1048576.0);
        label(24,53,description,DIM,1,w-20);
    }
    if(phase("available"))wrap(24,87,w-24,update.items,82,footer-15,INK);
    if(transfer) {
        bar(w,86,T_ota_download,phase("downloading")?update.percent:100);
        if(!staged)bar(w,142,T_ota_install,phase("downloading")?0:phase("done")?100:update.percent);
        if(phase("done") || staged)wrap(24,staged?144:200,w-24,tr(staged?T_ota_staged_note:T_ota_restart_note),staged?137:193,footer-10,DIM);
    }
    if(phase("error"))wrap(24,63,w-24,update.error,55,footer-10,DIM);
    if(!*update.phase||phase("checking"))linux_activity(w-(show_history ? 94 : 53),20,ACCENT);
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
    if (history.open) { history_tap(x,y,w,h); return; }
    if (!ota_view_from_media() && control_contains(history_box(w),x,y)) {
        history_show(true);
        return;
    }
    if(y<h-48 || y>=h-12 || busy())return;
    if(phase("available")) {
        if(control_contains(update_choice(w,h,true),x,y))start(true);
        else if(control_contains(update_choice(w,h,false),x,y))window_close(WIN_OTA);
    } else if(restart_ready() && control_contains(restart_box(h),x,y))restart_update();
    else if(control_contains(retry_box(w,h),x,y))start(false);
}
bool ota_view_key(unsigned key,bool down,int w,int h) {
    if (history.open) {
        if (down) history_key(key,w,h);
        return true;
    }
    if (down && key==KEY_F6 && !ota_view_from_media()) { history_show(true); return true; }
    if(down && key==KEY_ESCAPE)window_close(WIN_OTA);
    if(down && key==KEY_F5 && !busy())start(false);
    if(down && restart_ready()) {
        if(key==KEY_TAB) {restart_focused=!restart_focused;desktop_invalidate();}
        else if(restart_focused&&(key==KEY_ENTER||key==KEY_KP_ENTER||key==KEY_SPACE)) {
            restart_focused=false;
            restart_update();
        }
    }
    return true;
}
