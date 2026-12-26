/* 未編輯時也要能切換輸入法，並驗證組合鍵送達實際桌面事件處理器的順序。 */
#undef NDEBUG
#define on_key recorded_key
#include "../linux/shell/touch-ui.c"
#undef on_key
#include <assert.h>
void on_key(unsigned,bool);
void occlusion_begin(uint32_t *,int,int);
void occlusion_finish(uint32_t *);
static int events[32],used;
void recorded_key(unsigned scan,bool down) {
  assert(used<32);
  events[used++]=down ? (int)scan : -(int)scan;
  on_key(scan,down);
}
static void tap_key(int w,int r,enum KeyAction action,char c) {
  struct TouchKey keys[16];
  int n=keyboard_row(keys,r<4 ? row(r) : "",r,w,KEYBOARD_BAR_HEIGHT,false);
  for (int i=0;i<n;++i) if (keys[i].action==action && keys[i].value==c) {
    struct ControlRect k=keys[i].box;
    assert(floating_keyboard_tap(k.x+k.w/2,k.y+k.h/2,w));
    return;
  }
  assert(0);
}
static int erased;
static void capture_erase(char c) { assert(c=='\b'); ++erased; }
static void check_erase(int w) {
  struct TouchKey keys[16];
  int n=keyboard_row(keys,row(0),0,w,KEYBOARD_BAR_HEIGHT,false);
  struct ControlRect back=keys[n-1].box;
  assert(keys[n-1].action==KEY_ERASE && back.w>=keys[0].box.w*2);
  int before=erased;
  assert(keyboard_tap(back.x+back.w/2,back.y+back.h/2,w,KEYBOARD_BAR_HEIGHT+KEYBOARD_HEIGHT,capture_erase,NULL));
  assert(erased==before+1);
  n=keyboard_row(keys,row(3),3,w,KEYBOARD_BAR_HEIGHT,false);
  assert(keys[0].action==KEY_SHIFT_MODE && keys[n-1].action==KEY_SHIFT_MODE);
  for (int j=0;j<n;++j) assert(keys[j].action!=KEY_ERASE);
  n=keyboard_row(keys,"1234567890",0,w,0,true);
  assert(keys[n-1].action==KEY_ERASE);
}
int main(void) {
  static uint32_t panel[1024*400],out[1024*400];
  assert(linux_font_load("/fonts")>=2);
  windows_size(1024,400-LINUX_STATUS_HEIGHT);
  occlusion_begin(panel,1024,400);
  window_open(WIN_WIDGET_GALLERY);
  assert(!keyboard_composer());
  const char *titles[]={"Hide","隱藏","隠す","숨기기"};
  for (unsigned lang=0;lang<4;++lang) {
    desktop_set_language(lang);
    struct ControlRect tools[KEYBOARD_TOOLS];
    keyboard_tool_layout(1024,0,window_focus(),tools);
    assert(!strcmp(keyboard_tool_label(KEYBOARD_HIDE),titles[lang]));
    assert(tools[KEYBOARD_HIDE].w==32+text_width(titles[lang]));
    assert(keyboard_tools[KEYBOARD_HIDE].title==T_hint_hide_keyboard);
  }
  desktop_set_language(1);
  int widths[]={320,540,1024};
  for (int i=0;i<3;++i) {
    int w=widths[i];
    struct TouchKey keys[16];
    int n=keyboard_row(keys,"",4,w,0,true);
    assert(n==5);
    for (int j=0;j<n;++j) assert(keys[j].action!=KEY_LANGUAGE && keys[j].action!=KEY_CTRL_MODE);
    struct ControlRect boxes[KEYBOARD_TOOLS];
    keyboard_tool_layout(w,0,window_focus(),boxes);
    assert(boxes[KEYBOARD_LANGUAGE].w>=28);
    for (int j=0;j<KEYBOARD_TOOLS;++j) if (boxes[j].w) {
      assert(boxes[j].y==KEYBOARD_TOP_INSET && boxes[j].y>=8);
      assert(boxes[j].y+boxes[j].h<=KEYBOARD_BAR_HEIGHT);
    }
    struct ControlRect target;
    assert(keyboard_tool_at(boxes[KEYBOARD_LANGUAGE].x+5,KEYBOARD_TOP_INSET-1,w,0,&target)==-1);
    assert(floating_keyboard_tap(boxes[KEYBOARD_LANGUAGE].x+5,KEYBOARD_TOP_INSET+10,w));
    assert(keyboard_popup==KEYBOARD_METHODS);
    assert(floating_keyboard_tap(boxes[KEYBOARD_LANGUAGE].x+5,KEYBOARD_TOP_INSET+10,w));
    for (unsigned m=0;m<desktop_input_count();++m) {
      check_erase(w);
      tap_key(w,4,KEY_SYMBOLS,0);
      check_erase(w);
      tap_key(w,4,KEY_LANGUAGE,0);
      assert(keyboard_popup==KEYBOARD_METHODS);
      struct ControlRect menu=keyboard_menu_box(w,KEYBOARD_BAR_HEIGHT);
      floating_keyboard_draw(w,KEYBOARD_HEIGHT+KEYBOARD_BAR_HEIGHT);
      assert(floating_keyboard_tap(menu.x+12,menu.y+12+27*m,w));
      assert(desktop_input_option()==m && !symbols && keyboard_popup==KEYBOARD_CLOSED);
    }
    desktop_select_input(0);
    tap_key(w,3,KEY_SHIFT_MODE,0);
    assert(touch_character('a')=='A');
    tap_key(w,4,KEY_CTRL_MODE,0);
    used=0;
    tap_key(w,3,KEY_CHAR,'c');
    int expected[]={KEY_LEFT_CTRL,KEY_LEFT_SHIFT,KEY_COPY,-KEY_COPY,-KEY_LEFT_SHIFT,-KEY_LEFT_CTRL};
    assert(used==6 && !memcmp(events,expected,sizeof expected));
    assert(!touch_ctrl && !shifted && !key_modifiers);
    tap_key(w,4,KEY_CTRL_MODE,0);
    used=0;
    tap_key(w,3,KEY_CHAR,'v');
    assert(used==4 && events[1]==KEY_PASTE && !touch_ctrl && !key_modifiers);
    on_key(KEY_LEFT_CTRL,true);
    tap_key(w,4,KEY_CTRL_MODE,0);
    used=0;
    tap_key(w,3,KEY_CHAR,'c');
    assert(used==2 && events[0]==KEY_COPY && events[1]==-KEY_COPY && (key_modifiers&MOD_CTRL));
    on_key(KEY_LEFT_CTRL,false);
    tap_key(w,4,KEY_CTRL_MODE,0);
    keyboard_hide();
    assert(!touch_ctrl);
  }
  /* 模擬浮動鍵盤的局部座標，檢查拖曳後四周的桌面像素。 */
  desktop_set_language(1);
  enum { W=1024,H=400,KH=KEYBOARD_HEIGHT+KEYBOARD_BAR_HEIGHT };
  const struct ControlRect frames[]={{32,34,960,KH},{0,0,W,KH}};
  for (unsigned i=0;i<sizeof frames/sizeof *frames;++i) {
    struct ControlRect f=frames[i];
    occlusion_begin(panel,W,H);
    uint32_t background=panel[LINUX_STATUS_HEIGHT*W];
    linux_viewport(f.x,f.y,f.x,f.y,f.w,f.h);
    floating_keyboard_draw(f.w,f.h);
    linux_viewport(0,0,0,0,0,0);
    occlusion_finish(out);
    for (int y=0;y<H-LINUX_STATUS_HEIGHT;++y)
      for (int x=0;x<W;++x)
        if (!control_contains(f,x,y))
          assert(out[(y+LINUX_STATUS_HEIGHT)*W+x]==(background&0xffffff));
  }
  /* 單獨擷取鍵盤時，未繪製的狀態列會透出取樣背景，不能納入輸出。 */
  if (getenv("WIDGET_CAPTURE"))
    fwrite(out+LINUX_STATUS_HEIGHT*W,sizeof *out,W*KH,stdout);
  else puts("螢幕鍵盤切換輸入法、鎖定配置、組合鍵與浮動範圍通過");
}
