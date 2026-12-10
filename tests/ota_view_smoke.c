/* 使用重新開機替身，避免測試觸發主機的電源操作。 */
#define CATALOG_DATA
#undef NDEBUG
#include "../linux/installer/ota-view.c"
#include <assert.h>
#include <time.h>

static unsigned locale, drawn, restarts;
static int restart_label_x, restart_label_y;
static uint64_t ticks = 100;
static const char *history_reply;

const char *tr(unsigned id) { return catalog[locale][id]; }
int text_width(const char *s) { return (int)strlen(s)*6; }
void label(int x,int y,const char *s,uint32_t ink,int scale,int right) {
    (void)x;(void)y;(void)s;(void)ink;(void)scale;(void)right;
}
void row_label(int x,int y,int w,int h,const char *s,uint32_t ink,int scale,bool centered) {
    (void)w;(void)h;(void)ink;(void)scale;(void)centered;
    if(!strcmp(s,tr(T_ota_restart_now))) {++drawn;restart_label_x=x;restart_label_y=y;}
}
int wrap(int x,int y,int right,const char *s,int lo,int hi,uint32_t ink) {
    (void)x;(void)y;(void)right;(void)s;(void)lo;(void)hi;(void)ink;
    return 0;
}
void rounded(int x,int y,int w,int h,int radius,uint32_t ink) {
    (void)x;(void)y;(void)w;(void)h;(void)radius;(void)ink;
}
void linux_icon(enum Icon icon,int x,int y,int size,uint32_t ink,int level) {
    (void)icon;(void)x;(void)y;(void)size;(void)ink;(void)level;
}
void linux_activity(int x,int y,unsigned ink) { (void)x;(void)y;(void)ink; }
void control_hint(struct ControlRect box,unsigned id) { (void)box;(void)id; }
void window_close(enum WinId id) { assert(id==WIN_OTA); }
void desktop_invalidate(void) {}
void power_restart(void) { ++restarts; }
uint64_t linux_retention_ms(void) { return ticks; }
pid_t desktop_start_helper(const char *path,char *const args[],int *output,bool merge_errors) {
    assert(!strcmp(path,"/opt/agenticos/agenticos") && !strcmp(args[1],"--ota"));
    assert(!strcmp(args[2],"history") && !strcmp(args[3],"--ui") && !merge_errors);
    int wire[2];
    assert(socketpair(AF_UNIX,SOCK_STREAM,0,wire)==0);
    pid_t pid = fork();
    assert(pid>=0);
    if (!pid) {
        close(wire[0]);
        size_t size = strlen(history_reply);
        _exit(write(wire[1],history_reply,size) == (ssize_t)size ? 0 : 1);
    }
    close(wire[1]);
    *output = wire[0];
    return pid;
}

static void wait_for_history(void) {
    for (int step=0;step<100 && (history.requested || history.pid>0);++step) {
        history_poll(ticks+=5);
        nanosleep(&(struct timespec){.tv_nsec=5000000},NULL);
    }
    assert(!history.requested && history.pid==0);
}

static void show(const char *state,int percent,pid_t child) {
    snprintf(update.phase,sizeof update.phase,"%s",state);
    update.percent=percent;
    worker=child;
}

int main(void) {
    enum { W=360, H=290 };
    const char *waiting[]={"available","downloading","installing","error","current"};
    for(unsigned i=0;i<sizeof waiting/sizeof *waiting;++i) {
        show(waiting[i],100,0);
        ota_view_draw(W,H);
        if(strcmp(waiting[i],"available"))ota_view_tap(16,H-32,W,H);
        assert(!drawn&&!restarts);
    }
    show("done",100,1);
    ota_view_draw(W,H);
    ota_view_tap(16,H-32,W,H);
    assert(!drawn&&!restarts);
    show("done",100,0);
    for(locale=0;locale<UI_LANGUAGE_COUNT;++locale) {
        struct ControlRect b=restart_box(H);
        assert(b.x==12 && b.y+b.h==H-12 && b.x+b.w<retry_box(W,H).x);
        ota_view_draw(W,H);
        assert(drawn==locale+1 && restart_label_x < b.x+b.w && restart_label_y==b.y);
        ota_view_key(KEY_ENTER,true,W,H);
        assert(restarts==locale);
        ota_view_tap(b.x+1,b.y+1,W,H);
        assert(restarts==locale+1);
    }
    locale=0;
    ota_view_key(KEY_TAB,true,W,H);
    ota_view_key(KEY_ENTER,true,W,H);
    assert(restarts==UI_LANGUAGE_COUNT+1 && !restart_focused);

    // 更新進度畫面可以查看紀錄，返回後仍保有原交易狀態。
    show("installing",35,0);
    history_reply = "v1\n"
        "2026-12-09 05:17\tinstalled\t0503\t0416\t4\tapk 1|kernel 2|media 3|agent 4\n"
        "2026-12-09 05:10\tfailed\t0416\t\t1\tnetwork 2\n"
        "2026-12-09 05:00\tinterrupted\t0300\t0200\t1\tkernel 1\n"
        "2026-12-09 04:20\tpending\t0200\t0110\t1\tmedia 2\n"
        "2026-12-09 04:10\tinstalled\t0110\t0100\t1\tmedia 1\n"
        "2026-12-09 04:00\tinstalled\t0100\t\t1\tui 1\n";
    ota_view_tap(history_box(W).x+4,history_box(W).y+4,W,H);
    assert(history.open && history.requested);
    wait_for_history();
    assert(!history.failed && history.total==6 && history.rows[3].outcome==T_ota_history_pending);
    assert(history.rows[0].shown==4 && history.rows[2].outcome==T_ota_history_interrupted);
    for (locale=0;locale<UI_LANGUAGE_COUNT;++locale) ota_view_draw(W,H);
    locale=0;
    ota_view_scroll(40,88,W,H,2);
    assert(history.top==2);
    struct ScrollBar bar = history_bar(history_list(W,H));
    ota_view_hover(bar.track.x+1,bar.track.y,W,H);
    ota_view_tap(bar.track.x+1,bar.thumb.y+1,W,H);
    assert(history.scroll.dragging);
    assert(ota_view_motion(bar.track.y,W,H,false) && !history.scroll.dragging && !history.top);
    ota_view_key(KEY_END,true,W,H);
    ota_view_key(KEY_ENTER,true,W,H);
    assert(history.detail && history.selected==5);
    ota_view_draw(W,H);
    ota_view_key(KEY_ESCAPE,true,W,H);
    assert(history.open && !history.detail);
    history_reply = "v1\ninvalid\n";
    ota_view_key(KEY_F5,true,W,H);
    wait_for_history();
    assert(history.failed && !history.total);
    history_reply = "v1\n";
    ota_view_key(KEY_F5,true,W,H);
    wait_for_history();
    assert(!history.failed && !history.total);
    ota_view_key(KEY_ESCAPE,true,W,H);
    assert(!history.open && !history.text && phase("installing") && update.percent==35);
    puts("OTA 更新紀錄、重新開機按鈕、四語、滑鼠及鍵盤操作通過。");
}
