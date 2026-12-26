/* 使用獨立目錄與程序替身，測試不會關閉執行測試的主機。 */
#undef NDEBUG
#define SCREEN_ACCOUNT_DIR "."
#define posix_spawn smoke_spawn
#define getgrnam smoke_group
#include "../linux/shell/power.c"
#undef posix_spawn
#undef getgrnam
#define SCREEN_IDLE_DIR "."
#include "../linux/shell/screen-idle.c"
#include <assert.h>

static uint64_t clock_ms;
static char command[32];
static int command_exit;
static int gate[2] = {-1,-1};
static bool closed, blank_ok, vault_closed;
static unsigned redraws, blank_calls, stopped_shares, stopped_yourdesk_shares;
static char *administrator;
static unsigned authorized, log_locks;
struct group *smoke_group(const char *name) {
    static char *members[2];
    static struct group group = {.gr_gid=(gid_t)-1,.gr_mem=members};
    assert(!strcmp(name,"agenticos-admin"));
    members[0]=administrator;
    return &group;
}
static void confirm_service(void) {
    assert(!screen_guard_active() && !*secret);
    ++authorized;
}
static uint64_t test_millis(void) { return clock_ms; }
const Hardware hal = {.millis=test_millis};
void desktop_invalidate(void) { ++redraws; }
void vnc_share_close(void) { assert(!screen_guard_active()); ++stopped_shares; }
void yourdesk_host_close(void) { assert(!screen_guard_active()); ++stopped_yourdesk_shares; }
void monitor_session_locked(void) { ++log_locks; }
void window_close(enum WinId id) {
    if (id == WIN_VAULT) { vault_closed = true; return; }
    assert(id == WIN_POWER_ACTIONS);
    closed = true;
}
void window_open(enum WinId id) { assert(id == WIN_POWER_ACTIONS); closed = false; }
bool linux_set_screen(bool awake) { assert(!awake); ++blank_calls; return blank_ok; }
bool window_content_visible(enum WinId id) { assert(id == WIN_DISPLAY); return false; }
int smoke_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *io,
                const posix_spawnattr_t *attr, char *const args[], char *const env[]) {
    assert(io && !attr && !strcmp(path,args[0]) && !args[1] && env);
    snprintf(command,sizeof command,"%s",path);
    *pid = fork();
    assert(*pid >= 0);
    if (!*pid) {
        if (gate[0]>=0) {
            char byte;
            close(gate[1]);
            assert(read(gate[0],&byte,1)==0);
        }
        _exit(command_exit);
    }
    return 0;
}
static void wait_command(void) {
    for (int i=0; i<500 && power_child; ++i) { usleep(2000); power_poll(); }
    assert(!power_child);
}
void keyboard_reset(void) {}
void input_caret_reset(void) {}
static void enter(const char *word) {
    while (*word) password_char(*word++);
    screen_guard_key(KEY_ENTER,true);
}
static void test_idle(const char *user,const char *password) {
    char report[80];
    unsigned initial = blank_calls;
    screen_idle_start(clock_ms=1000);
    assert(screen_idle_line(report,sizeof report) && !strcmp(report,"v1\t0\t0\t0\tnone\n"));
    screen_idle_poll(clock_ms+=60000,false);
    assert(blank_calls == initial);
    assert(!screen_idle_set_request("999\t1"));
    assert(!screen_idle_set_request("1\t1\t0"));
    assert(screen_idle_set_request("1\t1"));
    screen_idle_start(clock_ms);
    assert(screen_idle_line(report,sizeof report) && !strcmp(report,"v1\t1\t1\t0\tnone\n"));
    assert(screen_idle_wait(clock_ms+59999,80) == 1);
    screen_idle_poll(clock_ms+=60000,true);
    assert(blank_calls == initial && !screen_guard_active());
    screen_idle_poll(clock_ms+=60000,false);
    screen_idle_activity(clock_ms+=59000);
    screen_idle_poll(clock_ms+=59999,false);
    assert(blank_calls == initial && !screen_guard_active());
    screen_idle_poll(++clock_ms,false);
    assert(blank_calls == initial+1 && screen_guard_active() && screen_idle_was_automatic());
    assert(!strcmp(owner,user));
    screen_idle_woke(++clock_ms);
    assert(!screen_idle_was_automatic() && screen_guard_active());
    enter(password);
    assert(!screen_guard_active());

    FILE *account = fopen(OWNER_FILE,"w");
    assert(account && fputs("invalid-idle-test-user\n",account) >= 0 && !fclose(account));
    screen_idle_poll(clock_ms+=60000,false);
    assert(blank_calls == initial+1 && !screen_guard_active());
    assert(screen_idle_line(report,sizeof report) && strstr(report,"\tno_account\n"));
    screen_idle_poll(clock_ms+=120000,false);
    assert(blank_calls == initial+1);
    assert(screen_idle_set_request("1\t0"));
    screen_idle_poll(clock_ms+=60000,false);
    assert(blank_calls == initial+2 && !screen_guard_active() && screen_idle_was_automatic());
    assert(!unlink(OWNER_FILE) && !unlink(IDLE_CONFIG));
}
static void result(void *ctx,bool ok) {
    assert(!screen_guard_active() && !*secret);
    *(int *)ctx+=ok?10:1;
}
int main(int argc,char **argv) {
    assert(argc==2);
    char pass[128]; assert(fgets(pass,sizeof pass,stdin)); pass[strcspn(pass,"\r\n")]=0;
    char dir[]="/tmp/agenticos-power.XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    screen_guard_restore();
    assert(!screen_guard_active());
    power_panel_open();
    power_panel_key(KEY_ENTER,true);
    power_panel_tap(20,ROW_Y+ROW_H-1,340);
    assert(!*command);
    power_panel_key(KEY_DOWN,true);
    power_panel_key(KEY_ENTER,true);
    power_poll();
    assert(power_waiting() && power_needs_frame() && power_request==SHUT_DOWN && !*command &&
           stopped_shares==1 && stopped_yourdesk_shares==1);
    power_panel_key(KEY_ESCAPE,true);
    power_panel_tap(20,ROW_Y+ROW_H,340);
    assert(!closed && power_request==SHUT_DOWN);
    power_frame_presented();
    assert(power_idle_wait(30000) == 0);
    assert(power_waiting() && !power_needs_frame() && !*command);
    power_poll();
    wait_command();
    assert(!strcmp(command,"/sbin/poweroff") && !closed && !failed && power_waiting());
    power_restart();
    assert(power_waiting() && power_request==SHUT_DOWN && !power_child);
    assert(power_idle_wait(60000)==30000);
    clock_ms += 29999;
    power_poll();
    assert(power_waiting() && power_idle_wait(60000)==1);
    ++clock_ms;
    power_poll();
    assert(!power_waiting() && failed && hint==T_power_timeout && selection==-1);
    power_panel_key(KEY_ESCAPE,true);
    assert(closed);
    assert(!pipe(gate));
    power_restart();
    power_frame_presented();
    power_poll();
    assert(power_child>0);
    clock_ms += 30000;
    power_poll();
    assert(!power_waiting() && failed && hint==T_power_timeout);
    pid_t pending = power_child;
    assert(pending>0);
    power_panel_tap(20,ROW_Y,340);
    assert(power_child==pending && !power_waiting() && power_request==RESTART);
    close(gate[0]);
    close(gate[1]);
    gate[0]=gate[1]=-1;
    wait_command();
    assert(failed && !power_waiting());
    command_exit=1;
    power_panel_open();
    power_panel_tap(20,ROW_Y+ROW_H,340);
    assert(power_waiting() && power_needs_frame() && power_request==RESTART);
    power_frame_presented();
    power_poll();
    wait_command();
    assert(!strcmp(command,"/sbin/reboot") && failed && !power_waiting());
    power_restart();
    assert(!closed && !failed && power_waiting() && power_request==RESTART);
    assert(power_idle_wait(30000) == 1500 && power_idle_wait(25) == 25);
    clock_ms += 1499;
    assert(power_idle_wait(30000) == 1);
    power_poll();
    assert(power_needs_frame() && !power_child);
    ++clock_ms;
    assert(power_idle_wait(30000) == 0);
    power_poll();
    assert(!power_needs_frame() && !strcmp(command,"/sbin/reboot"));
    wait_command();
    assert(failed && !power_waiting());
    assert(power_idle_wait(30000) == 30000);
    power_panel_tap(20,ROW_Y+3*ROW_H,340);
    assert(failed);
    blank_ok=true;
    power_panel_tap(20,ROW_Y+3*ROW_H,340);
    assert(!failed && closed);


    FILE *f=fopen(OWNER_FILE,"w"); assert(f); fprintf(f,"%s\n",argv[1]); assert(!fclose(f));
    char account[33];
    bool is_admin;
    administrator=argv[1];
    assert(screen_local_account(account,sizeof account,&is_admin) && is_admin && !strcmp(account,argv[1]));
    administrator=NULL;
    assert(screen_local_account(account,sizeof account,&is_admin) && !is_admin && !strcmp(account,argv[1]));
    unsigned shares_before = stopped_shares, yourdesk_before = stopped_yourdesk_shares;
    power_panel_tap(20,ROW_Y+2*ROW_H,340);
    assert(screen_guard_active() && !strcmp(owner,argv[1]) && vault_closed && log_locks==1);
    assert(stopped_shares==shares_before+1 && stopped_yourdesk_shares==yourdesk_before+1);
    struct stat st;
    assert(!stat(LOCK_MARK,&st) && (st.st_mode&0777)==0600);
    locked=false;
    screen_guard_restore();
    screen_guard_key(KEY_ESCAPE,true);
    assert(screen_guard_active());
    enter("incorrect");
    assert(screen_guard_active() && !*secret && hint==T_lock_retry);
    enter(pass);
    assert(screen_guard_active());
    unsigned before = redraws;
    screen_guard_poll(retry_at - 1);
    assert(retry_at && redraws == before);
    clock_ms=retry_at;
    screen_guard_poll(clock_ms);
    assert(!retry_at && redraws == before + 1);
    screen_guard_poll(clock_ms);
    assert(redraws == before + 1);
    enter(pass);
    assert(!screen_guard_active() && access(LOCK_MARK,F_OK));
    /* 舊版已鎖定時，舊 PIN 失效，必須輸入目前帳號密碼。 */
    f=fopen(LEGACY_PIN,"w"); assert(f); fputs("$6$legacy",f); assert(!fclose(f));
    assert(!link(LEGACY_PIN,LOCK_MARK));
    screen_guard_restore();
    enter("123456"); assert(screen_guard_active());
    clock_ms=retry_at; enter(pass);
    assert(!screen_guard_active() && access(LEGACY_PIN,F_OK));
    assert(!screen_guard_authorize(T_services_start,"test-daemon",confirm_service));
    administrator=argv[1];
    assert(screen_guard_authorize(T_services_start,"test-daemon",confirm_service));
    assert(screen_guard_active() && !locked && access(LOCK_MARK,F_OK));
    enter("incorrect");
    uint64_t delay=retry_at;
    screen_guard_key(KEY_ESCAPE,true);
    assert(!screen_guard_active() && !authorized && !*secret);
    assert(screen_guard_authorize(T_services_restart,"test-daemon",confirm_service));
    enter(pass);
    assert(screen_guard_active() && retry_at == delay && !authorized);
    clock_ms=delay;
    administrator=NULL;
    enter(pass);
    assert(screen_guard_active() && !authorized && !*secret);
    administrator=argv[1];
    clock_ms=retry_at;
    enter(pass);
    assert(!screen_guard_active() && authorized == 1 && access(LOCK_MARK,F_OK));
    int decisions=0;
    assert(screen_guard_request(T_services_start,"test",&decisions,result));
    assert(!screen_guard_request(T_services_start,"test",&decisions,result));
    screen_guard_cancel_request(pass);
    enter(pass);
    assert(decisions==10);
    assert(screen_guard_request(T_services_start,"test",&decisions,result));
    screen_guard_key(KEY_ESCAPE,true);
    assert(decisions==11);
    assert(screen_guard_request(T_services_start,"test",&decisions,result));
    screen_guard_cancel_request(&decisions);
    screen_guard_cancel_request(&decisions);
    assert(decisions==12);
    assert(screen_guard_request(T_services_start,"test",&decisions,result));
    clock_ms+=90001;
    screen_guard_poll(clock_ms);
    assert(decisions==13);
    assert(!unlink(OWNER_FILE));
    /* 既有裝置只有一個可登入使用者。 */
    assert(screen_lock_session() == SCREEN_LOCK_OK && screen_guard_active() && !strcmp(owner,argv[1]));
    enter(pass); assert(!screen_guard_active());
    test_idle(argv[1],pass);
    assert(!chdir("/") && !rmdir(dir));
    puts("電源、密碼解鎖、管理員授權、閒置熄屏及鎖定失敗保護通過");
}

void desktop_open_awake_clear(void) {}
uint64_t linux_retention_ms(void) { return clock_ms; }
bool linux_screen_awake(void) { return true; }
