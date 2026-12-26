#define _GNU_SOURCE
#include "power.h"
#include "../sharing/vnc-share.h"
#include "../sharing/yourdesk.h"
#include "../ui/controls.h"
#include "../ui/surface.h"
#include "strings.h"
#include "../ui/input-text.h"
#include "../input/keyboard.h"
#include "../monitor/monitor-view.h"
#include <crypt.h>
#include <grp.h>
#include <pwd.h>
#include <shadow.h>
#include <time.h>
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

enum Action { SHUT_DOWN, RESTART, LOCK, DISPLAY_OFF, ACTION_COUNT };
static const struct { enum Icon icon; unsigned label; } actions[ACTION_COUNT] = {
    {IC_POWER, T_power_shutdown}, {IC_RELOAD, T_power_restart},
    {IC_LOCK, T_power_lock}, {IC_DISPLAY, T_screen_off}
};
enum { ROW_Y = 8, ROW_H = 48 };
static int selection = -1;
static bool failed, locked, left_shift, right_shift, caps;
static enum { POWER_IDLE, POWER_WAIT_FRAME, POWER_DISPATCH, POWER_REQUESTED } power_state;
static enum Action power_request;
static pid_t power_child;
static uint64_t power_frame_start, power_sent_at;
enum { POWER_TIMEOUT_MS = 30000 };
static char owner[33], secret[256];
static unsigned hint, failures;
static uint64_t retry_at;
static struct {
    void (*run)(void);
    void (*finish)(void *,bool);
    void *context;
    uint64_t expires;
    char target[120];
    unsigned action;
} authorization;

#ifndef SCREEN_ACCOUNT_DIR
#define SCREEN_ACCOUNT_DIR "/etc/agenticos"
#endif
#define OWNER_FILE SCREEN_ACCOUNT_DIR "/local-admin"
#define LOCK_MARK SCREEN_ACCOUNT_DIR "/screen-locked"
#define LEGACY_PIN SCREEN_ACCOUNT_DIR "/screen-pin"

static bool human(const struct passwd *pw) {
    return pw && pw->pw_uid>=1000 && pw->pw_uid<65534 && *pw->pw_name &&
        strlen(pw->pw_name)<sizeof owner && strcmp(pw->pw_name,"agenticos") &&
        strncmp(pw->pw_name,"agenticos-",10) && pw->pw_shell && *pw->pw_shell &&
        !strstr(pw->pw_shell,"nologin") && strcmp(pw->pw_shell,"/bin/false");
}
static const char *account_verifier(const char *user) {
    if (!human(getpwnam(user))) return NULL;
    const struct spwd *sp=getspnam(user);
    long today=(long)(time(NULL)/86400);
    if (!sp || !sp->sp_pwdp || !*sp->sp_pwdp || sp->sp_pwdp[0]=='!' || sp->sp_pwdp[0]=='*' ||
        (sp->sp_expire>=0 && today>=sp->sp_expire) || sp->sp_lstchg==0 ||
        (sp->sp_max>=0 && sp->sp_lstchg>0 && today-sp->sp_lstchg>sp->sp_max)) return NULL;
    return sp->sp_pwdp;
}
/* 先使用安裝時選定的帳號。舊系統只有一個可登入的一般帳號時可直接沿用。 */
static bool resolve_owner(char account[sizeof owner]) {
    account[0]=0;
    FILE *f=fopen(OWNER_FILE,"r");
    if (f) {
        bool ok=fgets(account,sizeof owner,f)!=NULL;
        fclose(f); account[strcspn(account,"\r\n")]=0;
        return ok && account_verifier(account);
    }
    if (errno!=ENOENT) return false;
    setpwent();
    struct passwd *pw;
    while ((pw=getpwent())) {
        if (!human(pw)) continue;
        char name[sizeof owner]; snprintf(name,sizeof name,"%s",pw->pw_name);
        const struct spwd *sp=getspnam(name);
        if (!sp || !sp->sp_pwdp || !*sp->sp_pwdp || sp->sp_pwdp[0]=='!' || sp->sp_pwdp[0]=='*') continue;
        if (*account) { account[0]=0; break; }
        snprintf(account,sizeof owner,"%s",name);
    }
    endpwent();
    return *account && account_verifier(account);
}
static bool account_is_admin(const char *account) {
    const struct passwd *pw=getpwnam(account);
    if (!human(pw)) return false;
    gid_t primary=pw->pw_gid;
    const struct group *group=getgrnam("agenticos-admin");
    if (!group) return false;
    if (primary == group->gr_gid) return true;
    for (char **member=group->gr_mem; member && *member; ++member)
        if (!strcmp(*member,account)) return true;
    return false;
}
bool screen_local_account(char *out,size_t capacity,bool *administrator) {
    char account[sizeof owner];
    if (!capacity) return false;
    *out=0;
    *administrator=false;
    if (!resolve_owner(account) || strlen(account)>=capacity) return false;
    memcpy(out,account,strlen(account)+1);
    *administrator=account_is_admin(account);
    return true;
}
static void clear_input(void) {
    explicit_bzero(secret,sizeof secret);
    left_shift=right_shift=caps=false;
    keyboard_reset();
}
void screen_guard_restore(void) {
    struct stat st;
    locked=lstat(LOCK_MARK,&st)==0 || errno!=ENOENT;
    if (!locked) return;
    owner[0]=0;
    FILE *f=fopen(LOCK_MARK,"r");
    char line[64];
    if (f) {
        if (fgets(line,sizeof line,f)) {
            line[strcspn(line,"\r\n")]=0;
            if (!strncmp(line,"user=",5) && strlen(line+5)<sizeof owner) strcpy(owner,line+5);
            else if (!strncmp(line,"$6$",3)) resolve_owner(owner);
        }
        fclose(f);
    }
    clear_input();
}
bool screen_guard_authorizing(void) { return authorization.run || authorization.finish; }
bool screen_guard_active(void) { return locked || screen_guard_authorizing(); }
static bool begin_authorization(unsigned action,const char *target) {
    if (!target || geteuid() || screen_guard_active() || power_waiting() ||
        !resolve_owner(owner) || !account_is_admin(owner)) return false;
    vnc_share_close();
    yourdesk_host_close();
    authorization.action=action;
    snprintf(authorization.target,sizeof authorization.target,"%s",target);
    hint=hal.millis()<retry_at ? T_lock_retry : 0;
    clear_input();
    desktop_invalidate();
    return true;
}
bool screen_guard_authorize(unsigned action,const char *target,void (*run)(void)) {
    if (!run || !begin_authorization(action,target)) return false;
    authorization.run=run;
    return true;
}
bool screen_guard_request(unsigned action,const char *target,void *context,
                          void (*finish)(void *,bool)) {
    if (!context || !finish || !target || !*target || strlen(target)>=sizeof authorization.target ||
        !begin_authorization(action,target)) return false;
    authorization.context=context;
    authorization.finish=finish;
    authorization.expires=hal.millis()+90000;
    return true;
}
static void end_authorization(bool accepted) {
    void (*finish)(void *,bool)=authorization.finish;
    void *context=authorization.context;
    bool approved=accepted && (!authorization.expires || hal.millis()<authorization.expires);
    memset(&authorization,0,sizeof authorization);
    hint=0;
    clear_input();
    desktop_invalidate();
    if (finish) finish(context,approved);
}
void screen_guard_cancel_request(void *context) {
    if (context && authorization.context==context) end_authorization(false);
}
void screen_guard_poll(uint64_t now) {
    if (authorization.expires && now>=authorization.expires) end_authorization(false);
    if (screen_guard_active() && retry_at && now >= retry_at) {
        retry_at = 0;
        desktop_invalidate();
    }
}
enum ScreenLockResult screen_lock_session(void) {
    if (locked) return SCREEN_LOCK_OK;
    if (screen_guard_authorizing()) return SCREEN_LOCK_FAILED;
    if (!resolve_owner(owner)) return SCREEN_LOCK_NEEDS_ACCOUNT;
    char tmp[]=SCREEN_ACCOUNT_DIR "/.lock.XXXXXX";
    int fd=mkstemp(tmp);
    if (fd<0) return SCREEN_LOCK_FAILED;
    bool ok=dprintf(fd,"user=%s\n",owner)>0 && fsync(fd)==0;
    if (close(fd)) ok=false;
    if (ok) ok=link(tmp,LOCK_MARK)==0 || errno==EEXIST;
    unlink(tmp);
    if (!ok) return SCREEN_LOCK_FAILED;
    int dir=open(SCREEN_ACCOUNT_DIR,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    if (dir>=0) { fsync(dir); close(dir); }
    vnc_share_close();
    yourdesk_host_close();
    screen_guard_restore();
    if (locked) {
        monitor_session_locked();
        window_close(WIN_VAULT);
        window_close(WIN_POWER_ACTIONS);
    }
    return locked ? SCREEN_LOCK_OK : SCREEN_LOCK_FAILED;
}
static void unlock(void) {
    if (!screen_guard_active() || hal.millis()<retry_at) return;
    const bool admin=screen_guard_authorizing();
    const char *stored=!admin || account_is_admin(owner) ? account_verifier(owner) : NULL;
    const char *digest=stored && *secret ? crypt(secret,stored) : NULL;
    bool ok=digest && digest[0]!='*' && strlen(digest)==strlen(stored);
    if (ok) {
        unsigned diff=0;
        for (size_t i=0;stored[i];++i) diff|=(unsigned char)(digest[i]^stored[i]);
        ok=diff==0;
    }
    explicit_bzero(secret,sizeof secret);
    if (ok && admin) {
        void (*run)(void)=authorization.run;
        failures=0; retry_at=0;
        end_authorization(true);
        if (run) run();
        return;
    }
    if (ok && unlink(LOCK_MARK)==0) {
        unlink(LEGACY_PIN);
        locked=false; hint=failures=0; retry_at=0;
        clear_input();
    } else {
        if (failures<5) failures++;
        retry_at=hal.millis()+(1000u<<failures);
        hint=T_lock_retry;
    }
    desktop_invalidate();
}
static void password_char(char c) {
    if (hal.millis()<retry_at) return;
    size_t n=strlen(secret);
    if (c=='\b' && n) secret[n-1]=0;
    else if (c>=32 && c<127 && n+1<sizeof secret) { secret[n]=c; secret[n+1]=0; }
    hint=0; input_caret_reset(); desktop_invalidate();
}
void screen_guard_key(unsigned key,bool down) {
    if (key==KEY_LEFT_SHIFT) { left_shift=down; return; }
    if (key==KEY_RIGHT_SHIFT) { right_shift=down; return; }
    if (!down) return;
    if (screen_guard_authorizing() && key==KEY_ESCAPE) { end_authorization(false); return; }
    if (key==KEY_CAPSLOCK) { caps=!caps; return; }
    if (key==KEY_ENTER || key==KEY_KP_ENTER) { unlock(); return; }
    char c=text_key(key,left_shift || right_shift);
    if (caps && ((c>='a' && c<='z') || (c>='A' && c<='Z'))) c^=32;
    if (c) password_char(c);
}
static int guard_top(int h) {
    return (h-(keyboard_visible()?KEYBOARD_HEIGHT:0)-188-(screen_guard_authorizing() ? 28 : 0))/2;
}
void screen_guard_draw(int w,int h) {
    const bool admin=screen_guard_authorizing();
    unsigned button=admin ? T_admin_authorize : T_unlock;
    int y=guard_top(h), x=(w-368)/2;
    rect(0,0,w,h,NAV);
    control_card(x,y,368,188+(admin ? 28 : 0));
    row_label(x+12,y+8,344,32,tr(admin ? authorization.action : T_unlock_password),INK,1,true);
    if (admin) {
        row_label(x+12,y+39,344,25,authorization.target,INK,1,true);
        y+=28;
    }
    char account[128];
    if (admin) snprintf(account,sizeof account,"%s · %s",tr(T_password),owner);
    const struct passwd *profile=admin?NULL:getpwnam(owner);
    if (!admin) {
        const char *display=profile && profile->pw_gecos ? profile->pw_gecos : "";
        int length=(int)strcspn(display,",");
        snprintf(account,sizeof account,"%.*s",length?length:(int)strlen(owner),length?display:owner);
    }
    row_label(x+12,y+40,344,27,account,DIM,1,true);
    bool ready = hal.millis() >= retry_at;
    control_field(x+28,y+70,312,36,ready);
    char mask[30]; size_t len=strlen(secret); if(len>=sizeof mask)len=sizeof mask-1;
    memset(mask,'*',len); mask[len]=0;
    row_label(x+34,y+70,300,36,mask,INK,1,true);
    if (ready)
        input_caret(x+184+text_width(mask)/2,y+76,2,22,ACCENT,NULL);
    if (hint) row_label(x+8,y+110,352,32,tr(hint),DIM,1,true);
    if (admin) control_action(x+28,y+143,148,IC_CLOSE,tr(T_cancel_action),false);
    control_action(x+(admin ? 192 : 110),y+143,148,IC_LOCK,tr(button),true);
    if (keyboard_visible()) keyboard_draw(w,h,tr(button));
}
void screen_guard_tap(int x,int y,int w,int h) {
    if (keyboard_visible() && keyboard_tap(x,y,w,h,password_char,unlock)) {
        desktop_invalidate();
        return;
    }
    bool admin=screen_guard_authorizing();
    int top=guard_top(h)+(admin ? 28 : 0), left=(w-368)/2;
    if (y>=top+143 && y<top+179) {
        int confirm=left+(admin ? 192 : 110);
        if (x>=confirm && x<confirm+148) unlock();
        else if (admin && x>=left+28 && x<left+176) end_authorization(false);
    } else input_caret_reset();
    desktop_invalidate();
}

bool power_waiting(void) { return power_state != POWER_IDLE; }
bool power_needs_frame(void) { return power_state == POWER_WAIT_FRAME; }
void power_panel_open(void) { selection = -1; failed = false; hint=0; }
void power_wait_draw(int width) {
    control_card(12,12,width-24,104);
    linux_activity(30,33,ACCENT);
    label(62,35,tr(power_request == RESTART ? T_power_restarting : T_power_shutting_down),INK,1,width-30);
    wrap(30,70,width-60,tr(T_power_wait),68,108,DIM);
}
void power_panel_draw(int width) {
    for (int i=0; i<ACTION_COUNT; ++i) {
        int y = ROW_Y+i*ROW_H;
        control_row(12,y,width-24,ROW_H-4,selection==i);
        linux_icon(actions[i].icon,24,y+10,24,ACCENT,0);
        row_label(60,y,width-78,ROW_H-4,tr(actions[i].label),INK,1,false);
    }
    if (failed) row_label(12,ROW_Y+ROW_H*ACTION_COUNT,width-24,32,tr(hint ? hint : T_power_failed),DIM,1,true);
}
static void request_power(enum Action action) {
    if (power_child > 0) {
        failed = true;
        hint = T_power_timeout;
        desktop_invalidate();
        return;
    }
    vnc_share_close();
    yourdesk_host_close();
    power_request = action;
    power_frame_start = hal.millis();
    power_state = POWER_WAIT_FRAME;
    window_open(WIN_POWER_ACTIONS);
}
void power_restart(void) {
    if (power_waiting()) return;
    power_panel_open();
    request_power(RESTART);
}
static void activate(enum Action action) {
    if (power_waiting()) return;
    failed = false; hint=0;
    if (action == LOCK) {
        enum ScreenLockResult result = screen_lock_session();
        failed = result != SCREEN_LOCK_OK;
        if (result == SCREEN_LOCK_NEEDS_ACCOUNT) hint = T_lock_need_account;
    }
    else if (action == DISPLAY_OFF) {
        if (linux_set_screen(false)) window_close(WIN_POWER_ACTIONS);
        else failed = true;
    } else request_power(action);
    desktop_invalidate();
}
void power_frame_presented(void) {
    if (power_state == POWER_WAIT_FRAME) power_state = POWER_DISPATCH;
}
static void dispatch_power(void) {
    /* 等待畫面提交後，才交由 init 正常停止服務及卸載磁碟。 */
    char *path = power_request == RESTART ? "/sbin/reboot" : "/sbin/poweroff";
    char *args[] = {path,NULL};
    posix_spawn_file_actions_t io;
    int err = posix_spawn_file_actions_init(&io);
    if (!err) {
        err = posix_spawn_file_actions_addopen(&io,0,"/dev/null",O_RDONLY,0);
        if (!err) err = posix_spawn_file_actions_adddup2(&io,2,1);
        pid_t child;
        if (!err) err = posix_spawn(&child,path,&io,NULL,args,environ);
        if (!err) power_child = child;
        posix_spawn_file_actions_destroy(&io);
    }
    power_state = err ? POWER_IDLE : POWER_REQUESTED;
    if (!err) power_sent_at = hal.millis();
    if (err) { failed = true; desktop_invalidate(); }
}
static unsigned frame_wait_ms(void) {
    uint64_t elapsed = hal.millis() - power_frame_start;
    return elapsed >= 1500 ? 0 : 1500 - (unsigned)elapsed;
}
static unsigned power_remaining(void) {
    uint64_t elapsed = hal.millis() - power_sent_at;
    return elapsed >= POWER_TIMEOUT_MS ? 0 : POWER_TIMEOUT_MS - (unsigned)elapsed;
}
unsigned power_idle_wait(unsigned wait_ms) {
    /* 熄屏時也要準時派送，不讓桌面進入長時間等待。 */
    if (power_state == POWER_DISPATCH) return 0;
    if (power_state == POWER_WAIT_FRAME) {
        unsigned remaining = frame_wait_ms();
        if (remaining < wait_ms) return remaining;
    }
    if (power_state == POWER_REQUESTED) {
        unsigned remaining = power_remaining();
        if (remaining < wait_ms) wait_ms = remaining;
    }
    return power_child > 0 && wait_ms > 80 ? 80 : wait_ms;
}
void power_poll(void) {
    /* WebView 或顯示裝置未送出最後畫面時，仍交由 init 正常關機。 */
    if (power_state == POWER_WAIT_FRAME && !frame_wait_ms())
        power_state = POWER_DISPATCH;
    if (power_state == POWER_DISPATCH) dispatch_power();
    /* 指令成功只表示已送出要求。系統仍在執行時，恢復操作且不自動重送。 */
    if (power_state == POWER_REQUESTED && !power_remaining()) {
        power_state = POWER_IDLE;
        failed = true;
        hint = T_power_timeout;
        selection = -1;
        desktop_invalidate();
    }
    if (power_child <= 0) return;
    int status;
    pid_t result = waitpid(power_child,&status,WNOHANG);
    if (result == 0 || (result < 0 && errno == EINTR)) return;
    power_child = 0;
    if (power_state != POWER_REQUESTED) return;
    failed = result < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0;
    if (failed) {
        power_state = POWER_IDLE;
        desktop_invalidate();
    }
}
void power_panel_tap(int x, int y, int w) {
    if (power_waiting()) return;
    int pos = y-ROW_Y;
    if (x<12 || x>=w-12 || pos<0 || pos>=ACTION_COUNT*ROW_H || pos%ROW_H>=ROW_H-4) return;
    selection = pos/ROW_H;
    activate(selection);
}
void power_panel_key(unsigned key, bool down) {
    if (!down || power_waiting()) return;
    if (key == KEY_ESCAPE) window_close(WIN_POWER_ACTIONS);
    else if (key == KEY_DOWN || key == KEY_TAB) selection = (selection+1)%ACTION_COUNT;
    else if (key == KEY_UP) selection = selection<=0 ? ACTION_COUNT-1 : selection-1;
    else if ((key == KEY_ENTER || key == KEY_KP_ENTER) && selection >= 0) activate(selection);
    desktop_invalidate();
}
