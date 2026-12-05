/* 使用獨立目錄與程序替身，測試不會關閉執行測試的主機。 */
#undef NDEBUG
#define SCREEN_ACCOUNT_DIR "."
#define posix_spawn smoke_spawn
#define getgrnam smoke_group
#include "../linux/power.c"
#undef posix_spawn
#undef getgrnam
#include <assert.h>

static uint64_t clock_ms;
static char command[32];
static int command_exit;
static bool closed, blank_ok, vault_closed;
static unsigned redraws;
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
void monitor_session_locked(void) { ++log_locks; }
void window_close(enum WinId id) {
    if (id == WIN_VAULT) { vault_closed = true; return; }
    assert(id == WIN_POWER_ACTIONS);
    closed = true;
}
void window_open(enum WinId id) { assert(id == WIN_POWER_ACTIONS); closed = false; }
bool linux_set_screen(bool awake) { assert(!awake); return blank_ok; }
int smoke_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *io,
                const posix_spawnattr_t *attr, char *const args[], char *const env[]) {
    assert(io && !attr && !strcmp(path,args[0]) && !args[1] && env);
    snprintf(command,sizeof command,"%s",path);
    *pid = fork();
    assert(*pid >= 0);
    if (!*pid) _exit(command_exit);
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
    assert(power_waiting() && power_needs_frame() && power_request==SHUT_DOWN && !*command);
    power_panel_key(KEY_ESCAPE,true);
    power_panel_tap(20,ROW_Y+ROW_H,340);
    assert(!closed && power_request==SHUT_DOWN);
    power_frame_presented();
    assert(power_waiting() && !power_needs_frame() && !*command);
    power_poll();
    wait_command();
    assert(!strcmp(command,"/sbin/poweroff") && !closed && !failed && power_waiting());
    power_restart();
    assert(power_waiting() && power_request==SHUT_DOWN && !power_child);
    power_state=POWER_IDLE; /* 模擬 init 已完成關機，重新開始下一個測試。 */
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
    power_frame_presented();
    power_poll();
    wait_command();
    assert(failed && !power_waiting());
    power_panel_tap(20,ROW_Y+3*ROW_H,340);
    assert(failed);
    blank_ok=true;
    power_panel_tap(20,ROW_Y+3*ROW_H,340);
    assert(!failed && closed);


    FILE *f=fopen(OWNER_FILE,"w"); assert(f); fprintf(f,"%s\n",argv[1]); assert(!fclose(f));
    power_panel_tap(20,ROW_Y+2*ROW_H,340);
    assert(screen_guard_active() && !strcmp(owner,argv[1]) && vault_closed && log_locks==1);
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
    assert(!unlink(OWNER_FILE));
    /* 既有裝置只有一個可登入使用者。 */
    start_lock(); assert(screen_guard_active() && !strcmp(owner,argv[1]));
    enter(pass); assert(!screen_guard_active());
    assert(!chdir("/") && !rmdir(dir));
    puts("電源、密碼解鎖、管理員授權與撤銷、取消和重試延遲通過");
}
