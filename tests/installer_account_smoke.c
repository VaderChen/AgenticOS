/* 在測試用 Alpine 容器操作安裝精靈。密碼由標準輸入提供。 */
#undef NDEBUG
#include "../linux/installer/view.c"
#include <assert.h>
#include <sys/stat.h>
static unsigned provider_opens, language_opens, wifi_opens;
static bool restart_requested;
static uint64_t now;
static unsigned locale=1;
static uint64_t test_millis(void) { return now; }
const Hardware hal={.millis=test_millis};
void desktop_invalidate(void) {}
unsigned desktop_locale(void) { return locale; }
const char *desktop_locale_tag(unsigned index) {
    static const char *const tags[]={"en","zh-TW","ja","ko"};
    assert(index<sizeof tags/sizeof *tags);
    return tags[index];
}
void desktop_set_language(unsigned index) { (void)index; assert(0); }
void power_restart(void) { restart_requested = true; }
void linux_open_panel(enum WinId id) {
    if (id==WIN_LANGUAGE) { ++language_opens; return; }
    if (id==WIN_WIFI) { ++wifi_opens; return; }
    assert(id==WIN_PROVIDER && step!=ACCOUNT && !access(STATE "account",R_OK));
    ++provider_opens;
}
static void type(const char *text) { while (*text) install_view_character(*text++); }
void input_paste_line(const char *text,void (*put)(char)) { while (*text) put(*text++); }
static void select_field(int w,int h,int index) {
    struct ControlRect box=account_field(w,index);
    install_view_tap(box.x+12,box.y+12,w,h);
    assert((int)field==index);
}
int main(int argc,char **argv) {
    assert(argc==2);
    char pass[128]; assert(fgets(pass,sizeof pass,stdin)); pass[strcspn(pass,"\r\n")]=0;
    assert(!mkdir(STATE,0700));
    const int w=800,h=600;
    struct ControlRect provider=header_shortcut(w,false), language=header_shortcut(w,true);
    install_view_tap(provider.x+10,provider.y+10,w,h);
    assert(step==ACCOUNT && !show_provider_action() && !provider_opens);
    assert(provider.y>language.y+language.h);
    install_view_tap(language.x+10,language.y+10,w,h);
    assert(language_opens==1 && step==ACCOUNT);
    field=LOGIN; type("root"); install_view_key(KEY_ENTER,true);
    assert(field==DISPLAY_NAME);
    install_view_paste("管理員");
    install_view_tap(language.x+10,language.y+10,w,h);
    struct ControlRect wifi=network_shortcut(w);
    install_view_tap(wifi.x+5,wifi.y+5,w,h);
    assert(wifi_opens==1 && language_opens==2 && !strcmp(display_name,"管理員") && field==DISPLAY_NAME);
    install_view_key(KEY_ENTER,true);
    type(pass); install_view_key(KEY_ENTER,true); type(pass); install_view_key(KEY_ENTER,true);
    assert(step==ACCOUNT && account_error==T_setup_name_invalid && access(STATE "account",F_OK));
    while (*login) install_view_character('\b');
    type(argv[1]); install_view_key(KEY_ENTER,true); install_view_key(KEY_ENTER,true); install_view_key(KEY_ENTER,true);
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
    FILE *account=fopen(STATE "account","r");
    char saved[128];
    assert(account && fgets(saved,sizeof saved,account) && fgets(saved,sizeof saved,account) &&
           fgets(saved,sizeof saved,account) && !strcmp(saved,"管理員\n") && !fclose(account));
    install_view_tap(w-273,h-40,w,h);
    assert(step==ACCOUNT && !show_provider_action());
    select_field(w,h,PASSWORD); type(pass);
    struct ControlRect eye=password_eye(account_field(w,PASSWORD));
    install_view_tap(eye.x+3,eye.y+3,w,h);
    assert(show_password && !install_view_copy_text());
    select_field(w,h,REPEAT); type(pass);
    install_view_tap(w-100,h-40,w,h);
    assert(step==TOOLS && provider_opens==3);
    install_view_tap(w-100,h-40,w,h);
    assert(step==DISK && provider_opens==3);
    install_view_tap(w-273,h-40,w,h);
    assert(step==TOOLS);
    install_view_tap(w-100,h-40,w,h);
    assert(step==DISK);
    count=MAX_DISK_ROWS+1;
    fit_disk_list(434);
    assert(disks_per_page==2 && disk_rows()==2 && !page);
    assert(disk_row(620,0).h>=50);
    struct ControlRect narrow_capacity=capacity_box(620), narrow_restart=restart_option(620);
    struct ControlRect narrow_help=disk_help_line(620);
    assert(narrow_capacity.y+narrow_capacity.h<narrow_help.y);
    assert(narrow_help.x==narrow_restart.x && narrow_help.y+narrow_help.h<narrow_restart.y);
    assert(narrow_restart.y+narrow_restart.h<disk_options_top()+DISK_OPTIONS_HEIGHT);
    assert(disk_row(620,1).y+disk_row(620,1).h<disk_options_top());
    assert(disk_options_top()+DISK_OPTIONS_HEIGHT<434-SETUP_FOOTER_HEIGHT-8);
    chosen=2; page=1;
    fit_disk_list(h);
    assert(disks_per_page==MAX_DISK_ROWS && !page && disk_on_page());
    chosen=0;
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
    snprintf(disks[MAX_DISK_ROWS],sizeof disks[MAX_DISK_ROWS],"/dev/sdb  64 GiB  #77");
    assert(disk_primary_enabled() && disk_primary_title()==T_setup_install_now);
    assert(!strcmp(capacity,"0"));
    struct ControlRect restart=restart_option(w);
    assert(auto_restart);
    install_view_tap(restart.x+50,restart.y+5,w,h);
    assert(!auto_restart && !restart_requested);
    install_view_key(KEY_SPACE,true);
    assert(auto_restart);
    struct ControlRect capacity_input=capacity_box(w);
    assert(install_view_focus_input(capacity_input.x+5,capacity_input.y+5,w));
    assert(install_view_editing());
    type("12x");
    assert(!strcmp(capacity,"12"));
    install_view_tap(w-100,h-40,w,h);
    assert(!confirm && capacity_error && access(STATE "request",F_OK));
    assert(install_view_focus_input(capacity_input.x+5,capacity_input.y+5,w));
    type("\b\b32");
    assert(install_view_key(KEY_ENTER,true) && !install_view_editing() && !confirm);
    capacity_limit=31;
    install_view_tap(w-100,h-40,w,h);
    assert(!confirm && capacity_error && access(STATE "request",F_OK));
    capacity_limit=64;
    install_view_tap(w-100,h-40,w,h);
    assert(chosen==MAX_DISK_ROWS && confirm && disk_primary_enabled() && disk_primary_title()==T_setup_install_now);
    install_view_tap(w-100,h-40,w,h);
    char request[128]={0};
    FILE *pending=fopen(STATE "request","r");
    assert(pending && fread(request,1,sizeof request-1,pending)>0 && !fclose(pending));
    assert(!strcmp(request,"install\n/dev/sdb  64 GiB  #77\nno\n32\n\nzh-TW\nyes\n"));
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
    const char *disk="/dev/nvme0n1  119 GiB  #83";
    FILE *inventory=fopen(STATE "disks","w");
    assert(inventory && fprintf(inventory,"%s\tpartitioned\n",disk)>0 && !fclose(inventory));
    FILE *live_status=fopen(STATE "status","w");
    assert(live_status && fputs("source\n",live_status)>=0 && !fclose(live_status));
    install_view_poll();
    assert(count==1 && disk_unavailable(0)==T_setup_disk_partitioned);
    assert(!ready_to_install() && disk_primary_enabled() && disk_primary_title()==T_setup_retry_source);
    struct ControlRect erase=method_button(w,true), primary=disk_primary_button(w,h);
    install_view_tap(erase.x+5,erase.y+5,w,h);
    assert(method==ERASE_DISK && !confirm);
    install_view_tap(primary.x+5,primary.y+5,w,h);
    pending=fopen(STATE "request","r");
    assert(pending && fgets(request,sizeof request,pending) && !fclose(pending));
    assert(!strcmp(request,"refresh\n") && !unlink(STATE "request") && !confirm);
    strcpy(status,"checking-source");
    assert(!disk_primary_enabled() && disk_primary_title()==T_setup_checking_source);
    install_view_key(KEY_ENTER,true);
    assert(access(STATE "request",F_OK) && !confirm);
    live_status=fopen(STATE "status","w");
    assert(live_status && fputs("ready\n",live_status)>=0 && !fclose(live_status));
    install_view_poll();
    assert(ready_to_install() && disk_primary_enabled() && method==ERASE_DISK &&
           disk_primary_title()==T_setup_install_now);
    install_view_key(KEY_LEFT,true);
    install_view_key(KEY_SPACE,true);
    assert(!auto_restart);
    install_view_tap(w-100,h-40,w,h);
    memset(request,0,sizeof request);
    pending=fopen(STATE "request","r");
    assert(pending && fread(request,1,sizeof request-1,pending)>0 && !fclose(pending));
    assert(!strcmp(request,"inspect\n/dev/nvme0n1  119 GiB  #83\nno\n0\n"));
    assert(!unlink(STATE "request"));
    FILE *plan=fopen(STATE "alongside-plan","w");
    assert(plan && fprintf(plan,"%s\n18\nabcdef\n",disk)>0 && !fclose(plan));
    install_view_poll();
    install_view_tap(w-100,h-40,w,h);
    assert(confirm && disk_primary_enabled() && disk_primary_title()==T_setup_install_now && access(STATE "request",F_OK));
    install_view_tap(w-100,h-40,w,h);
    memset(request,0,sizeof request);
    pending=fopen(STATE "request","r");
    assert(pending && fread(request,1,sizeof request-1,pending)>0 && !fclose(pending));
    assert(!strcmp(request,"alongside\n/dev/nvme0n1  119 GiB  #83\nno\n0\nabcdef\nzh-TW\nno\n"));
    assert(!unlink(STATE "request"));
    install_view_key(KEY_RIGHT,true);
    install_view_key(KEY_SPACE,true);
    assert(auto_restart);
    install_view_tap(w-100,h-40,w,h);
    assert(erase_dialog() && !erase_accept_focused && !install_view_editing());
    install_view_tap(primary.x+5,primary.y+5,w,h);
    assert(erase_dialog() && access(STATE "request",F_OK));
    install_view_key(KEY_ENTER,true);
    assert(!erase_dialog() && access(STATE "request",F_OK));
    install_view_tap(primary.x+5,primary.y+5,w,h);
    struct ControlRect install=erase_button(w,h,true);
    assert(erase_dialog() && disk_primary_title()==T_setup_install_now);
    locale=2;
    install_view_tap(install.x+5,install.y+5,w,h);
    memset(request,0,sizeof request);
    pending=fopen(STATE "request","r");
    assert(pending && fread(request,1,sizeof request-1,pending)>0 && !fclose(pending));
    assert(!strcmp(request,"erase\n/dev/nvme0n1  119 GiB  #83\nno\n0\nnvme0n1\nja\nyes\n"));
    assert(!unlink(STATE "request"));
    assert(!restart_requested);
    live_status=fopen(STATE "status","w");
    assert(live_status && fputs("done\n",live_status)>=0 && !fclose(live_status));
    install_view_poll();
    assert(!restart_requested);
    install_view_key(KEY_F5,true);
    install_view_tap(refresh.x+2,refresh.y+2,w,h);
    assert(access(STATE "request",F_OK) && disk_primary_title()==T_setup_restart);
    now=9999;
    install_view_poll();
    assert(!restart_requested);
    now=10000;
    install_view_poll();
    assert(!restart_requested && restart_elapsed && access(STATE "request",F_OK));
    install_view_tap(primary.x+5,primary.y+5,w,h);
    assert(restart_requested);
    puts("帳密、窄視窗分頁、自動重新啟動開關、套件來源重試、容量與磁碟確認流程通過。");
}
