/* 在測試用 Alpine 容器操作安裝精靈。密碼由標準輸入提供。 */
#undef NDEBUG
#include "../linux/installer/view.c"
#include <assert.h>
#include <sys/stat.h>
static unsigned provider_opens;
static bool restart_requested;
void desktop_invalidate(void) {}
unsigned desktop_locale(void) { return 0; }
void desktop_set_language(unsigned index) { (void)index; assert(0); }
void power_restart(void) { restart_requested = true; }
void linux_open_panel(enum WinId id) {
    assert(id==WIN_PROVIDER && step==TOOLS && !access(STATE "account",R_OK));
    ++provider_opens;
}
static void type(const char *text) { while (*text) install_view_character(*text++); }
int main(int argc,char **argv) {
    assert(argc==2);
    char pass[128]; assert(fgets(pass,sizeof pass,stdin)); pass[strcspn(pass,"\r\n")]=0;
    assert(!mkdir(STATE,0700));
    const int w=800,h=600;
    install_view_tap(w-250,32,w,h);
    assert(step==ACCOUNT && !show_provider_action() && !provider_opens);
    field=LOGIN; type("root"); install_view_key(KEY_ENTER,true);
    type(pass); install_view_key(KEY_ENTER,true); type(pass); install_view_key(KEY_ENTER,true);
    assert(step==ACCOUNT && account_error==T_setup_name_invalid && access(STATE "account",F_OK));
    while (*login) install_view_character('\b');
    type(argv[1]); install_view_key(KEY_ENTER,true); install_view_key(KEY_ENTER,true);
    install_view_character('x'); install_view_key(KEY_ENTER,true);
    assert(step==ACCOUNT && account_error==T_setup_pass_invalid);
    install_view_character('\b');
    assert(!mkdir(STATE "account",0700));
    install_view_key(KEY_ENTER,true);
    assert(step==ACCOUNT && account_error==T_setup_account_error && !provider_opens);
    assert(!rmdir(STATE "account"));
    install_view_key(KEY_ENTER,true);
    assert(step==TOOLS && !*password && !*repeat && provider_opens==1 && show_provider_action());
    struct stat st; assert(!stat(STATE "account",&st) && (st.st_mode&0777)==0600);
    install_view_tap(48,h-40,w,h);
    assert(step==ACCOUNT && !show_provider_action());
    install_view_tap(200,220,w,h); type(pass);
    install_view_tap(200,260,w,h); type(pass);
    install_view_tap(w-100,h-40,w,h);
    assert(step==TOOLS && provider_opens==2);
    install_view_tap(w-100,h-40,w,h);
    assert(step==DISK && provider_opens==2);
    assert(!restart_requested);
    strcpy(status,"done");
    install_view_tap(w-100,h-40,w,h);
    assert(restart_requested && access(STATE "request",F_OK));
    puts("帳密驗證、AI 供應商順序及安裝完成後的重開機流程通過。");
}
