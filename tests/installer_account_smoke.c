/* 在測試用 Alpine 容器操作安裝精靈。密碼由標準輸入提供。 */
#undef NDEBUG
#include "../linux/installer/view.c"
#include <assert.h>
#include <sys/stat.h>
static unsigned provider_opens, language_opens;
static bool restart_requested;
void desktop_invalidate(void) {}
unsigned desktop_locale(void) { return 0; }
void desktop_set_language(unsigned index) { (void)index; assert(0); }
void power_restart(void) { restart_requested = true; }
void linux_open_panel(enum WinId id) {
    if (id==WIN_LANGUAGE) { ++language_opens; return; }
    assert(id==WIN_PROVIDER && step!=ACCOUNT && !access(STATE "account",R_OK));
    ++provider_opens;
}
static void type(const char *text) { while (*text) install_view_character(*text++); }
int main(int argc,char **argv) {
    assert(argc==2);
    char pass[128]; assert(fgets(pass,sizeof pass,stdin)); pass[strcspn(pass,"\r\n")]=0;
    assert(!mkdir(STATE,0700));
    const int w=800,h=600;
    struct ControlRect provider=header_shortcut(w,false), language=header_shortcut(w,true);
    install_view_tap(provider.x+10,provider.y+10,w,h);
    assert(step==ACCOUNT && !show_provider_action() && !provider_opens);
    assert(provider.x+provider.w<language.x);
    install_view_tap(language.x+10,language.y+10,w,h);
    assert(language_opens==1 && step==ACCOUNT);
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
    install_view_tap(provider.x+provider.w,provider.y+10,w,h);
    assert(provider_opens==1);
    install_view_tap(provider.x+10,provider.y+10,w,h);
    assert(provider_opens==2);
    struct stat st; assert(!stat(STATE "account",&st) && (st.st_mode&0777)==0600);
    install_view_tap(48,h-40,w,h);
    assert(step==ACCOUNT && !show_provider_action());
    install_view_tap(200,220,w,h); type(pass);
    install_view_tap(200,260,w,h); type(pass);
    install_view_tap(w-100,h-40,w,h);
    assert(step==TOOLS && provider_opens==3);
    install_view_tap(w-100,h-40,w,h);
    assert(step==DISK && provider_opens==3);
    struct ControlRect developer=disk_shortcut(h,3);
    install_view_tap(developer.x+2,developer.y+2,w,h);
    assert(step==TOOLS);
    install_view_tap(w-100,h-40,w,h);
    assert(step==DISK);
    count=PER_PAGE+1;
    struct ControlRect next=disk_shortcut(h,2), previous=disk_shortcut(h,1);
    install_view_tap(next.x+next.w,next.y+2,w,h);
    assert(!page);
    install_view_tap(next.x+2,next.y+2,w,h);
    assert(page==1);
    strcpy(status,"ready");
    install_view_tap(w-100,h-40,w,h);
    assert(!confirm);
    install_view_tap(next.x+2,next.y+2,w,h);
    assert(page==1);
    install_view_tap(40,TOP+8,w,h);
    snprintf(disks[PER_PAGE],sizeof disks[PER_PAGE],"/dev/sdb  64 GiB  #77");
    assert(!strcmp(capacity,"0"));
    assert(install_view_focus_input(210,CAPACITY_Y+8,w));
    assert(install_view_editing());
    type("12x");
    assert(!strcmp(capacity,"12"));
    install_view_tap(w-100,h-40,w,h);
    assert(!confirm && capacity_error && access(STATE "request",F_OK));
    assert(install_view_focus_input(210,CAPACITY_Y+8,w));
    type("\b\b32");
    assert(install_view_key(KEY_ENTER,true) && !install_view_editing() && !confirm);
    capacity_limit=31;
    install_view_tap(w-100,h-40,w,h);
    assert(!confirm && capacity_error && access(STATE "request",F_OK));
    capacity_limit=64;
    install_view_tap(w-100,h-40,w,h);
    assert(chosen==PER_PAGE && confirm);
    install_view_tap(w-100,h-40,w,h);
    char request[128]={0};
    FILE *pending=fopen(STATE "request","r");
    assert(pending && fread(request,1,sizeof request-1,pending)>0 && !fclose(pending));
    assert(!strcmp(request,"install\n/dev/sdb  64 GiB  #77\nno\n32\n"));
    assert(!unlink(STATE "request") && !confirm);
    install_view_tap(w-100,h-40,w,h);
    assert(confirm);
    install_view_tap(170,h-40,w,h);
    assert(!confirm);
    install_view_tap(previous.x+2,previous.y+2,w,h);
    assert(!page);
    struct ControlRect refresh=disk_shortcut(h,0);
    install_view_tap(refresh.x+2,refresh.y+2,w,h);
    assert(!access(STATE "request",F_OK) && !unlink(STATE "request"));
    assert(!restart_requested);
    strcpy(status,"done");
    install_view_tap(w-100,h-40,w,h);
    assert(restart_requested && access(STATE "request",F_OK));
    puts("帳密驗證、AI 供應商順序、磁碟容量選擇及重開機流程通過。");
}
