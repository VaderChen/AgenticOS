#undef NDEBUG
#define YOURDESK_SETTINGS_DIR "/tmp"
#include "../linux/sharing/remote-viewer.c"
#include "../kernel/hal.h"
#include "../linux/ui/font.h"
#include "../linux/shell/desktop-open.h"
#include <assert.h>
#include "../linux/sharing/screen-share.h"

void occlusion_begin(uint32_t *panel,int w,int h);
void occlusion_draw_scene(void);
static uint32_t canvas[960*600];

static void expect_event(int fd,unsigned kind,unsigned down) {
  struct Packet event;
  assert(recv(fd,&event,sizeof event,MSG_DONTWAIT)==sizeof event);
  assert(event.kind==kind && (kind==KEY ? event.y : event.w)==down);
}

// 測試畫布只含隔離帳號和範例站台，依指定選項輸出 BGRA 像素。
static void sample_frame(void) {
  if (getenv("AOS_YD_SAMPLE")) assert(fwrite(canvas+960*LINUX_STATUS_HEIGHT,4,960*540,stdout)==960*540);
}
int main(int argc,char **argv) {
  assert(argc>=2 && linux_font_load(argv[1])>=2);
  char uid[SITE_BYTES];
  assert(site_address("yd-abcd-efgh-ijkl-mnop-234a",uid));
  assert(!strcmp(uid,"YD-ABCD-EFGH-IJKL-MNOP-234A"));
  assert(!site_address("YD-ABCD-EFGH-IJKL-MNOP-2340",uid));
  assert(!site_address("YD-ABCD-EFGH-IJKL-MNOP",uid));
  desktop_set_language(1);
  windows_size(960,600-LINUX_STATUS_HEIGHT);
  occlusion_begin(canvas,960,600);
  window_open(WIN_YOURDESK);
  struct RemoteViewer *v=remote_viewer(WIN_YOURDESK);
  if (argc==3 && !strcmp(argv[2],"--pairing-settings")) {
    // 僅供沒有既有設定的隔離測試帳號執行。
    assert(getenv("AOS_YD_TEST_HOME") && !strcmp(getenv("HOME"),"/home/ydtest"));
    remote_viewer_draw(v,768,500);
    for (int i=0;i<1000 && yourdesk_host_reaping();i++) { yourdesk_host_poll(0,true); usleep(5000); }
    assert(strlen(yourdesk_local_id())==27 && yourdesk_sharing_label()==T_yd_sharing_off);
    assert(!site_change("192.0.2.21","設計工作站"));
    assert(!site_set_group("192.0.2.21","辦公室"));
    assert(!site_change("YD-ABCD-EFGH-IJKL-MNOP-234A","測試主機"));
    assert(!site_change("192.0.2.42","家庭電腦"));
    assert(!site_set_group("192.0.2.42","家用"));
    remote_viewer_draw(v,960,540);
    sample_frame();
    remote_viewer_tap(v,46,224,960,540);
    assert(!strcmp(v->filter_group,"辦公室") && yd_matches(v).count==1);
    remote_viewer_tap(v,240,170,960,540);
    assert(v->page==YD_LOGIN && v->field==PASSWORD);
    remote_viewer_character(v,'q');
    remote_viewer_key(v,KEY_ESCAPE,true,false,false);
    assert(v->page==YD_HOME && !*v->password);
    remote_viewer_tap(v,yd_item_action(yd_item(960,0),1).x+12,170,960,540);
    assert(v->page==YD_EDIT && v->field==SITE_NAME);
    remote_viewer_character(v,'A');
    remote_viewer_tap(v,570,248,960,540);
    assert(v->page==YD_HOME && !strcmp(sites.items[0].label,"設計工作站A"));
    remote_viewer_tap(v,910,67,960,540);
    assert(v->page==YD_EDIT);
    strcpy(v->address,"192.0.2.123");
    strcpy(v->site_name,"新增測試");
    strcpy(v->group_name,"驗證");
    remote_viewer_accept(v);
    assert(sites.count==4 && !strcmp(sites.items[3].group,"驗證"));
    remote_viewer_draw(v,620,300);
    remote_viewer_tap(v,yd_copy(768).x+10,18,768,500);
    char pasted[CLIPBOARD_CAPACITY];
    assert(clipboard_paste(pasted) && !strcmp(pasted,yourdesk_local_id()));
    remote_viewer_tap(v,25,67,768,500);
    assert(window_focus()==WIN_YOURDESK_HOST);
    assert(window_get(WIN_YOURDESK)->open && !window_get(WIN_YOURDESK)->minimized);
    yourdesk_host_draw(696,540);
    for (int i=0;i<1000 && yourdesk_host_reaping();i++) { yourdesk_host_poll(0,true); usleep(5000); }
    for (int tab=0;tab<8;tab++) {
      yourdesk_host_tap(32,24+36*tab,696,540);
      yourdesk_host_draw(696,540);
      if (tab==2 || tab==4 || tab==7) sample_frame();
      if (tab==1) {
        bool original=yourdesk_original_size();
        yourdesk_host_tap(310,80,696,540);
        assert(yourdesk_original_size()!=original);
        yourdesk_host_tap(310,80,696,540);
      }
    }
    yourdesk_host_tap(40,96,696,540);
    yourdesk_host_draw(696,540);
    for (int i=0;i<1000 && yourdesk_host_reaping();i++) { yourdesk_host_poll(0,true); usleep(5000); }
    yourdesk_host_tap(650,28,696,540);
    assert(clipboard_paste(pasted) && !strcmp(pasted,yourdesk_local_id()));
    yourdesk_host_tap(460,300,570,330);
    assert(!yourdesk_host_reaping());
    yourdesk_host_tap(250,142,696,540);
    assert(yourdesk_host_editing());
    for (const char *p="Test-";*p;p++) yourdesk_host_character(*p);
    yourdesk_host_key(KEY_ENTER,true,false);
    assert(yourdesk_host_editing() && !yourdesk_host_reaping());
    yourdesk_host_character('9');
    yourdesk_host_key(KEY_ENTER,true,false);
    assert(!yourdesk_host_editing() && yourdesk_host_reaping());
    for (int i=0;i<1000 && yourdesk_host_reaping();i++) { yourdesk_host_poll(0,true); usleep(5000); }
    assert(!yourdesk_host_sharing() && yourdesk_sharing_label()==T_yd_sharing_off);
    assert(!access("/home/ydtest/.config/YourDesk/pairing.key",R_OK));
    yourdesk_host_tap(520,142,570,330);
    assert(!yourdesk_host_reaping());
    yourdesk_host_tap(520,142,570,330);
    for (int i=0;i<1000 && yourdesk_host_reaping();i++) { yourdesk_host_poll(0,true); usleep(5000); }
    assert(access("/home/ydtest/.config/YourDesk/pairing.key",F_OK) && errno==ENOENT);
    // 未設定預設密碼時，不能開始共享。
    yourdesk_host_tap(460,74,570,330);
    for (int i=0;i<1000 && yourdesk_host_reaping();i++) { yourdesk_host_poll(0,true); usleep(5000); }
    assert(!yourdesk_host_enabled() && !yourdesk_host_sharing());
    char state[512];
    assert(yourdesk_view_request("status",state,sizeof state));
    assert(strstr(state,"\"host_state\":\"off\"") && strstr(state,"\"host_mode\":\"none\""));
    // 外部程序已建立金鑰，但介面仍記得剛才的清除結果。
    int fd=open("/home/ydtest/.config/YourDesk/pairing.key",O_CREAT|O_EXCL|O_WRONLY,0600);
    assert(fd>=0 && write(fd,"fixture-key-only",16)==16 && !close(fd));
    yourdesk_host_tap(460,74,570,330);
    assert(!strcmp(yourdesk_host_state(),"checking") && !strcmp(yourdesk_host_mode(),"device_id"));
    yourdesk_host_close();
    for (int i=0;i<1000 && yourdesk_host_reaping();i++) { yourdesk_host_poll(0,true); usleep(5000); }
    assert(!yourdesk_host_sharing() && !strcmp(yourdesk_host_state(),"off"));
    // 關窗不停止，鎖定停止傳輸，解鎖恢復。測試在隔離網路內使用 IP 直連。
    yourdesk_host_tap(162,74,570,330);
    yourdesk_host_tap(460,74,570,330);
    for (int i=0;i<1000 && yourdesk_host_reaping();i++) { yourdesk_host_poll(0,true); usleep(5000); }
    assert(yourdesk_host_enabled() && yourdesk_host_sharing() && !strcmp(yourdesk_host_mode(),"direct"));
    window_close(WIN_YOURDESK_HOST);
    assert(yourdesk_host_sharing());
    yourdesk_host_poll(0,false);
    assert(!yourdesk_host_sharing() && yourdesk_host_enabled());
    for (int i=0;i<1000 && yourdesk_host_reaping();i++) { yourdesk_host_poll(0,false); usleep(5000); }
    yourdesk_host_poll(0,true);
    assert(yourdesk_host_sharing());
    yourdesk_host_poll(POLLHUP,true);
    assert(!strcmp(yourdesk_host_state(),"retrying"));
    for (int i=0;i<600 && !yourdesk_host_sharing();i++) { yourdesk_host_poll(0,true); usleep(5000); }
    assert(yourdesk_host_sharing());
    yourdesk_host_open();
    yourdesk_host_tap(460,74,570,330);
    for (int i=0;i<1000 && yourdesk_host_reaping();i++) { yourdesk_host_poll(0,true); usleep(5000); }
    assert(!yourdesk_host_enabled() && !yourdesk_host_sharing());
    // 重新讀取後，已辨識到外部設定，清除需要確認兩次。
    yourdesk_host_tap(520,142,570,330);
    yourdesk_host_tap(520,142,570,330);
    assert(yourdesk_host_reaping());
    for (int i=0;i<1000 && yourdesk_host_reaping();i++) { yourdesk_host_poll(0,true); usleep(5000); }
    assert(access("/home/ydtest/.config/YourDesk/pairing.key",F_OK) && errno==ENOENT);
    fprintf(stderr,"YourDesk 站台、群組、快速連線、設定分頁、密碼與常駐共享通過\n");
    return 0;
  }
  const int sw=520,sh=302;
  /* 僅在隔離測試環境新建檔案，絕不覆寫既有資料。 */
  int bad=open(SITE_FILE,O_WRONLY|O_CREAT|O_EXCL,0600);
  if (bad>=0) {
    assert(write(bad,"incomplete",10)==10 && !close(bad));
    assert(site_change("192.0.2.1","不得覆寫")==T_yd_site_io);
    bad=open(SITE_FILE,O_RDONLY|O_NOFOLLOW);
    char original[11]={0};
    assert(bad>=0 && read(bad,original,sizeof original)==10 && !strcmp(original,"incomplete"));
    assert(!close(bad) && !unlink(SITE_FILE));
    sites_loaded=false;
  }
  char result[8192];
  assert(yourdesk_view_request("sites",result,sizeof result) && !strcmp(result,"{\"sites\":[]}"));
  assert(yourdesk_view_request("save\tyd-abcd-efgh-ijkl-mnop-234a\t測試站",result,sizeof result));
  sites_loaded=false;
  memset(&sites,0,sizeof sites);
  assert(yourdesk_view_request("sites\tefgh",result,sizeof result) && strstr(result,"YD-ABCD-EFGH-IJKL-MNOP-234A"));
  assert(yourdesk_view_request("remove\tYD-ABCD-EFGH-IJKL-MNOP-234A",result,sizeof result) && !sites.count);
  int link_pair[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM,0,link_pair));
  struct ScreenShare share={.channel=link_pair[0]};
  const char id[]="YD-ABCD-EFGH-IJKL-MNOP-234A";
  for (int i=0;i<4;i++) {
    assert(write(link_pair[1],"U",1)==1);
    screen_share_poll(&share,POLLIN,true);
    assert(share.pairing_bytes==(unsigned)i*7 && !share.connected);
    assert(write(link_pair[1],id+i*7,7)==7);
    screen_share_poll(&share,POLLIN,true);
  }
  assert(!strcmp(share.pairing_id,id) && !share.connected);
  screen_share_close(&share);
  assert(!share.pairing_bytes && !*share.pairing_id);
  close(link_pair[1]);
  assert(!yourdesk_view_request("save\t192.0.2.3:65536\tbad",result,sizeof result));
  assert(!yourdesk_view_request("save\t192.0.2.3\tbad\nname",result,sizeof result));
  strcpy(v->address,"192.0.2.7:47823");
  strcpy(v->password,"never-save");
  struct ControlRect name=field_box(SITE_NAME,sw,true);
  remote_viewer_tap(v,name.x+5,name.y+10,sw,sh);
  assert(v->field==SITE_NAME && remote_viewer_paste_name(v,"測試站台"));
  remote_viewer_character(v,'\b');
  assert(!strcmp(v->site_name,"測試站"));
  remote_viewer_tap(v,site_save_button(sw).x+8,140,sw,sh);
  assert(sites.count==1 && !strcmp(sites.items[0].address,"192.0.2.7"));
  assert(!site_change("192.0.2.7","桌面一"));
  assert(!site_change("[2001:db8::7]:5555","桌面二"));
  assert(!site_change("192.0.2.8","桌面三"));
  sites_loaded=false;
  assert(yourdesk_view_request("sites",result,sizeof result) && sites.count==3);
  assert(strstr(result,"桌面一") && !strstr(result,"never-save"));
  remote_viewer_draw(v,sw,sh);
  remote_viewer_tap(v,site_arrow(sw,true).x+8,188,sw,sh);
  assert(site_page==1);
  remote_viewer_tap(v,30,188,sw,sh);
  assert(v->field==SITE_SEARCH && remote_viewer_paste_name(v,"桌面二"));
  assert(!site_page && site_search(v->query).count==1);
  remote_viewer_draw(v,sw,sh);
  assert(yourdesk_view_request("sites\t192.0.2",result,sizeof result));
  assert(strstr(result,"桌面三") && !strstr(result,"桌面二") && !strcmp(v->query,"桌面二"));
  assert(!remote_viewer_accept(v) && !strcmp(v->address,"[2001:db8::7]:5555"));
  assert(!*v->password && v->field==PASSWORD && v->fd<0);
  remote_viewer_tap(v,30,188,sw,sh);
  remote_viewer_character(v,'\b');
  assert(!strcmp(v->query,"桌面") && site_search(v->query).count==3);
  remote_viewer_tap(v,site_clear(sw).x+2,188,sw,sh);
  assert(!*v->query && remote_viewer_paste_name(v,".8"));
  strcpy(v->password,"never-save");
  remote_viewer_tap(v,40,230,sw,sh);
  assert(v->field==PASSWORD && !*v->password && !strcmp(v->address,"192.0.2.8"));
  struct ControlRect row=list_view_row(site_list(sw,sh,sites.count),0);
  int folder=site_group_button(row).x+8;
  remote_viewer_tap(v,folder,230,sw,sh);
  assert(v->field==SITE_GROUP && !*v->group_name);
  assert(remote_viewer_paste_name(v,"研發"));
  remote_viewer_draw(v,sw,sh);
  remote_viewer_tap(v,site_arrow(sw,false).x+4,188,sw,sh);
  assert(v->field==SITE_SEARCH && !site_search("研發").count);
  remote_viewer_tap(v,folder,230,sw,sh);
  assert(remote_viewer_paste_name(v,"研發"));
  assert(!site_first("[2001:db8::7]:5555"));
  assert(!remote_viewer_accept(v));
  sites_loaded=false;
  sites_load();
  assert(site_search("研發").count==1 && !strcmp(sites.items[2].group,"研發"));
  assert(!site_first("192.0.2.7"));
  remote_viewer_draw(v,sw,sh);
  remote_viewer_tap(v,folder,230,sw,sh);
  assert(!strcmp(remote_viewer_copy_text(v),"研發"));
  remote_viewer_character(v,'\b');
  remote_viewer_character(v,'\b');
  remote_viewer_tap(v,site_arrow(sw,true).x+4,188,sw,sh);
  assert(!site_search("研發").count && sites.count==3);
  int erase=site_row_button(row,false).x+8;
  remote_viewer_tap(v,erase,230,sw,sh);
  assert(sites.count==3 && site_confirm==3);
  remote_viewer_tap(v,site_row_button(row,true).x+8,230,sw,sh);
  assert(!site_confirm && sites.count==3 && site_find("192.0.2.8")==2);
  remote_viewer_tap(v,site_row_button(row,true).x+8,230,sw,sh);
  sites_loaded=false;
  sites_load();
  assert(!sites_failed && sites.count==3 && site_find("192.0.2.8")==0);
  assert(site_find("192.0.2.7")==1 && site_find("[2001:db8::7]:5555")==2);
  assert(!strcmp(v->query,".8") && !strcmp(v->address,"192.0.2.8"));
  remote_viewer_tap(v,erase,230,sw,sh);
  remote_viewer_tap(v,erase,230,sw,sh);
  assert(sites.count==2 && !site_page);
  assert(!site_search(v->query).count && site_search("DB8").count==1);
  remote_viewer_tap(v,site_clear(sw).x+2,188,sw,sh);
  assert(!site_change("[2001:db8::7]:5555",NULL) && !site_change("192.0.2.7",NULL));
  assert(!sites.count);
  for (unsigned i=0;i<SITE_LIMIT;++i) {
    char address[SITE_BYTES];
    snprintf(address,sizeof address,"192.0.2.%u",i+1);
    assert(!site_change(address,"測試"));
  }
  assert(site_change("192.0.2.250","超出上限")==T_yd_site_full);
  assert(!site_change("192.0.2.1","滿額也能改名"));
  assert(yourdesk_view_request("sites",result,sizeof result) && strstr(result,"滿額也能改名"));
  while (sites.count) assert(!site_change(sites.items[0].address,NULL));
  v->field=ADDRESS;
  int pair[2];
  assert(socketpair(AF_UNIX,SOCK_STREAM,0,pair)==0);
  v->fd=pair[0];
  const struct Packet frames[]={{SIZE,0,0,320,240},{FRAME,2048,1,0,0},{FRAME,4096,21|64,0,0}};
  assert(write(pair[1],frames,sizeof frames)==sizeof frames);
  receive_updates(v);
  assert(v->ready && v->stream.can_refresh && v->stream.measured);
  assert(!strcmp(yourdesk_decoder(),"H.264 · VA-API"));
  assert(yourdesk_view_request("status",result,sizeof result) && strstr(result,"\"decoder\":\"VA-API\""));
  assert(strstr(result,"\"codec\":\"H.264\"") && strstr(result,"\"host_encoder\":null"));
  sample_stream(v,v->stream.since+1000);
  assert(v->stream.fps==2 && v->stream.kib==6);
  const struct Packet clip={YD_CLIPBOARD,6,0,0,0};
  assert(write(pair[1],&clip,sizeof clip)==sizeof clip);
  assert(write(pair[1],"接收",2)==2);
  receive_updates(v);
  assert(v->copied==2);
  assert(write(pair[1],&"接收"[2],4)==4);
  receive_updates(v);
  char text[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(text) && !strcmp(text,"接收"));
  assert(send_clipboard(v,false));
  assert(clipboard_copy("貼上"));
  on_key(KEY_LEFT_CTRL,true);
  on_key(KEY_PASTE,true);
  struct Packet key;
  assert(recv(pair[1],&key,sizeof key,MSG_DONTWAIT)==sizeof key);
  assert(key.kind==KEY && key.w==(KEY_LEFT_CTRL|(2<<8)));
  assert(recv(pair[1],&key,sizeof key,MSG_DONTWAIT)==sizeof key);
  assert(key.kind==YD_CLIPBOARD && key.x==6);
  assert(recv(pair[1],text,6,MSG_DONTWAIT)==6 && !memcmp(text,"貼上",6));
  expect_event(pair[1],KEY,1);
  on_key(KEY_PASTE,false);
  on_key(KEY_LEFT_CTRL,false);
  expect_event(pair[1],KEY,0);
  expect_event(pair[1],KEY,0);
  // 純文字貼上必須先傳剪貼簿，Ctrl+Alt+V 則只送按鍵。
  for (int paste=0;paste<2;++paste) {
    unsigned second=paste ? KEY_RIGHT_SHIFT : KEY_RIGHT_ALT;
    on_key(KEY_RIGHT_CTRL,true);
    on_key(second,true);
    on_key(KEY_PASTE,true);
    expect_event(pair[1],KEY,1);
    expect_event(pair[1],KEY,1);
    if (paste) {
      assert(recv(pair[1],&key,sizeof key,MSG_DONTWAIT)==sizeof key);
      assert(key.kind==YD_CLIPBOARD && key.x==6);
      assert(recv(pair[1],text,6,MSG_DONTWAIT)==6 && !memcmp(text,"貼上",6));
    }
    assert(recv(pair[1],&key,sizeof key,MSG_DONTWAIT)==sizeof key);
    assert(key.kind==KEY && key.y==1 && key.w==(KEY_PASTE|((paste?3u:6u)<<8)));
    on_key(KEY_PASTE,true);
    assert(recv(pair[1],&key,sizeof key,MSG_DONTWAIT)==sizeof key);
    assert(key.kind==KEY && (key.w&(1u<<16)));
    remote_viewer_cancel_input(v);
    for (int up=0;up<3;up++) expect_event(pair[1],KEY,0);
    on_key(KEY_A,true);
    assert(recv(pair[1],&key,sizeof key,MSG_DONTWAIT)==sizeof key);
    assert(key.kind==KEY && key.w==KEY_A);
    on_key(KEY_A,false);
    expect_event(pair[1],KEY,0);
  }
  on_key(194,true);
  assert(recv(pair[1],&key,sizeof key,MSG_DONTWAIT)==sizeof key);
  assert(key.kind==KEY && key.w==194 && key.y==1);
  remote_viewer_cancel_input(v);
  expect_event(pair[1],KEY,0);
  const struct Packet apple={FRAME,2048,45,0,0};
  assert(write(pair[1],&apple,sizeof apple)==sizeof apple);
  receive_updates(v);
  assert(!strcmp(yourdesk_decoder(),"HEVC · VideoToolbox"));
  assert(yourdesk_view_request("status",result,sizeof result) && strstr(result,"\"decoder\":\"VideoToolbox\"") && strstr(result,"\"codec\":\"HEVC\""));
  occlusion_draw_scene();
  const int w=768,h=420;
  remote_viewer_key(v,KEY_A,true,false,false);
  remote_viewer_tap(v,350,220,w,h);
  expect_event(pair[1],KEY,1);
  expect_event(pair[1],POINTER,1);
  remote_viewer_tap(v,watch_action(w).x+10,20,w,h);
  assert(v->watch && !v->left);
  expect_event(pair[1],POINTER,0);
  expect_event(pair[1],KEY,0);
  occlusion_draw_scene();
  remote_viewer_key(v,KEY_B,true,false,false);
  remote_viewer_tap(v,350,220,w,h);
  remote_viewer_hover(v,370,221,w,h);
  remote_viewer_wheel(v,350,220,w,h,1);
  assert(!remote_viewer_context(v,350,220,w,h));
  remote_viewer_tap(v,refresh_action(w).x+10,20,w,h);
  expect_event(pair[1],REFRESH_FRAME,0);
  remote_viewer_tap(v,watch_action(w).x+10,20,w,h);
  remote_viewer_key(v,KEY_A,true,false,false);
  expect_event(pair[1],KEY,1);
  sample_stream(v,v->stream.since+1000);
  assert(v->stream.fps==1 && v->stream.kib==2);
  sample_stream(v,v->stream.since+1000);
  assert(!v->stream.fps && !v->stream.kib);
  const struct Packet first={FRAME,1024,1,1,2}, second={FRAME,1024,3,2,2};
  assert(write(pair[1],&first,sizeof first)==sizeof first);
  receive_updates(v);
  expect_event(pair[1],KEY,0);
  occlusion_draw_scene();
  remote_viewer_tap(v,display_action(&v->stream,400,1).x+10,20,400,h);
  struct Packet request;
  assert(recv(pair[1],&request,sizeof request,MSG_DONTWAIT)==sizeof request);
  assert(request.kind==SELECT_DISPLAY && request.x==2 && request.h==1);
  assert(write(pair[1],&first,sizeof first)==sizeof first);
  receive_updates(v);
  assert(v->stream.pending==2);
  remote_viewer_key(v,KEY_A,true,false,false);
  remote_viewer_tap(v,350,220,w,h);
  assert(recv(pair[1],&request,sizeof request,MSG_DONTWAIT)<0 && errno==EAGAIN);
  assert(write(pair[1],&second,sizeof second)==sizeof second);
  receive_updates(v);
  assert(v->stream.display==2 && !v->stream.pending);
  struct StreamStats narrow={.count=4,.can_refresh=true};
  assert(zoom_action(&narrow,400).x>=4);
  assert(zoom_action(&narrow,400).x+42<display_action(&narrow,400,0).x);
  const int zoom=zoom_action(&v->stream,w).x+10;
  remote_viewer_tap(v,zoom,20,w,h);
  assert(v->native_size && load_native_size());
  struct ControlRect box=viewport(v,w,h);
  assert(box.w==320 && box.h==240 && box.x==(w-320)/2);
  assert(resize(v,(struct Packet){SIZE,0,0,1280,720}));
  v->ready=true;
  box=viewport(v,w,h);
  assert(box.w==w-22 && box.h==h-68);
  remote_viewer_tap(v,watch_action(w).x+10,20,w,h);
  assert(v->watch);
  remote_viewer_tap(v,400,220,w,h);
  assert(remote_viewer_drag(v,300,160,w,h,true));
  assert(remote_viewer_drag(v,300,160,w,h,false));
  assert(v->origin[0]==100 && v->origin[1]==60);
  remote_viewer_wheel(v,300,160,w,h,1);
  assert(v->origin[1]==84);
  remote_viewer_tap(v,300,160,w,h);
  assert(remote_viewer_drag(v,600,300,w,h,false));
  assert(!v->origin[0] && !v->origin[1] && !v->panning);
  assert(recv(pair[1],&request,sizeof request,MSG_DONTWAIT)<0 && errno==EAGAIN);
  remote_viewer_tap(v,box.x+2,box.y+box.h+5,w,h);
  assert(remote_viewer_drag(v,w,h,w,h,false));
  remote_viewer_tap(v,box.x+box.w+5,box.y+2,w,h);
  assert(remote_viewer_drag(v,w,h,w,h,false));
  assert(v->origin[0]==1280u-box.w && v->origin[1]==720u-box.h);
  remote_viewer_draw(v,w,h);
  remote_viewer_tap(v,watch_action(w).x+10,20,w,h);
  assert(!v->watch);
  remote_viewer_tap(v,box.x+box.w-1,box.y+box.h-1,w,h);
  assert(recv(pair[1],&request,sizeof request,MSG_DONTWAIT)==sizeof request);
  assert(request.kind==POINTER && request.x==1279 && request.y==719 && request.h==2);
  assert(remote_viewer_drag(v,w,h,w,h,false));
  expect_event(pair[1],POINTER,0);
  viewport(v,1200,700);
  assert(v->origin[0]<=102 && v->origin[1]<=88);
  assert(write(pair[1],&first,sizeof first)==sizeof first);
  receive_updates(v);
  assert(!v->origin[0] && !v->origin[1]);
  remote_viewer_tap(v,zoom,20,w,h);
  assert(!v->native_size && !load_native_size());
  remote_viewer_tap(v,fullscreen_action(&v->stream,w).x+10,20,w,h);
  assert(window_fullscreen_id()==WIN_YOURDESK);
  occlusion_draw_scene();
  linux_pointer(480,300,false,true);
  expect_event(pair[1],POINTER,0);
  linux_pointer(480,300,true,true);
  expect_event(pair[1],POINTER,1);
  linux_pointer(530,340,true,true);
  assert(recv(pair[1],&request,sizeof request,MSG_DONTWAIT)==sizeof request);
  box=viewport(v,960,600);
  assert(request.kind==POINTER && request.w==1 && request.x==(530-box.x)*1280u/box.w &&
         request.y==(340-box.y)*720u/box.h);
  linux_pointer(530,340,false,true);
  expect_event(pair[1],POINTER,0);
  linux_pointer_context();
  expect_event(pair[1],POINTER,4);
  expect_event(pair[1],POINTER,0);
  linux_pointer_wheel(1);
  expect_event(pair[1],POINTER,8);
  expect_event(pair[1],POINTER,0);
  linux_pointer(fullscreen_action(&v->stream,960).x+10,20,true,true);
  assert(window_fullscreen_id()==WIN_NONE);
  linux_pointer(10,20,false,false);
  if (argc==3 && (!strcmp(argv[2],"--api") || !strcmp(argv[2],"--locked"))) {
    if (getenv("AOS_YD_APPLE_CODEC")) {
      const struct Packet video_frame={FRAME,2048,45,1,2};
      assert(write(pair[1],&video_frame,sizeof video_frame)==sizeof video_frame);
      receive_updates(v);
    }
    desktop_open_start();
    struct pollfd fds[DESKTOP_OPEN_FDS];
    desktop_open_waiters(fds);
    assert(fds[0].fd>=0);
    puts("ready");
    fflush(stdout);
    for (;;) {
      desktop_open_waiters(fds);
      assert(poll(fds,DESKTOP_OPEN_FDS,15000)>0);
      desktop_open_poll(fds,hal.millis(),strcmp(argv[2],"--locked")!=0);
    }
  }
  char state[512];
  assert(!yourdesk_view_request("display:02",state,sizeof state));
  assert(!yourdesk_view_request("display:3",state,sizeof state));
  assert(!yourdesk_view_request("display:2+",state,sizeof state));
  assert(yourdesk_view_request("display:2",state,sizeof state));
  assert(strstr(state,"\"pending\":2"));
  assert(!yourdesk_view_request("display:1",state,sizeof state));
  expect_event(pair[1],SELECT_DISPLAY,0);
  assert(yourdesk_view_request("fullscreen",state,sizeof state));
  remote_viewer_close(v);
  assert(window_fullscreen_id()==WIN_NONE);
  assert(yourdesk_view_request("status",state,sizeof state) && strstr(state,"disconnected"));
  assert(!yourdesk_view_request("refresh",state,sizeof state));
  close(pair[1]);
  assert(!v->stream.since && !v->stream.can_refresh);
  if (argc==3) {
    v->binary=argv[2];
    strcpy(v->address,"127.0.0.1:47823");
    strcpy(v->password,"agenticos-fixture-only");
    assert(remote_viewer_accept(v));
    uint64_t deadline=hal.millis()+18000;
    const char *displays=getenv("YOURDESK_TEST_DISPLAYS");
    bool requested=false, multi=displays && !strcmp(displays,"2"), switched=false;
    bool single=displays && !strcmp(displays,"1"), legacy_sent=false;
    unsigned received=0;
    while (hal.millis()<deadline && v->fd>=0) {
      struct pollfd wake={.fd=v->fd,.events=POLLIN};
      assert(poll(&wake,1,100)>=0 || errno==EINTR);
      remote_viewer_poll(v,wake.revents,true);
      if (!v->ready || !v->stream.can_refresh) continue;
      if (!requested) {
        remote_viewer_tap(v,refresh_action(w).x+10,20,w,h);
        requested=true;
      }
      if (single && !legacy_sent && v->stream.count==1) {
        const struct Packet old_key={KEY,'a',1,0,0};
        assert(send_message(v,&old_key,sizeof old_key));
        legacy_sent=true;
      }
      if (multi && !switched && v->stream.count==2) {
        assert(v->stream.display==1 && (v->pixels[0]&255)>110);
        remote_viewer_tap(v,display_action(&v->stream,w,1).x+10,20,w,h);
        switched=true;
      }
      if (multi && (!switched || v->stream.pending)) continue;
      if (multi) {
        assert(v->stream.display==2 && (v->pixels[0]&255)<90);
        if (!received++) remote_viewer_key(v,KEY_B,true,false,false);
        if (received<8) continue;
      }
      if (v->stream.fps && v->stream.kib) break;
    }
    assert(!single || legacy_sent);
    assert(!multi || (switched && received>=8));
    assert(requested && v->stream.fps && v->stream.kib);
    printf("本機回送 %u FPS，%u KiB/s\n",v->stream.fps,v->stream.kib);
    remote_viewer_close(v);
  }
  puts("YourDesk 站台管理、全螢幕、顯示偏好、原始大小、雙向捲動、遠端座標、工具列、釋放輸入、僅觀看、手動更新與閒置歸零通過");
}
