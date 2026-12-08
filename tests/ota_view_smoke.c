/* 使用重新開機替身，避免測試觸發主機的電源操作。 */
#define CATALOG_DATA
#undef NDEBUG
#include "../linux/installer/ota-view.c"
#include <assert.h>

static unsigned locale, drawn, restarts;
static int restart_label_x, restart_label_y;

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
        ota_view_key(KEY_ENTER,true);
        assert(restarts==locale);
        ota_view_tap(b.x+1,b.y+1,W,H);
        assert(restarts==locale+1);
    }
    locale=0;
    ota_view_key(KEY_TAB,true);
    ota_view_key(KEY_ENTER,true);
    assert(restarts==UI_LANGUAGE_COUNT+1 && !restart_focused);
    puts("OTA 完成後左下角重新開機按鈕、四語尺寸、點擊與鍵盤操作通過。");
}
