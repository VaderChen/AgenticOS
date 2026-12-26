// 和熄屏共用活動時間，但兩個期限互不延後。未安裝的場景不可啟動。
#include "../display/host-display.h"
#define AQ_SUBMIT linux_host_aquarium
#include "../wallpaper/aquarium.inc"
#undef AQ_SUBMIT
#include "../wallpaper/day-cycle.inc"
enum { DAY_SCENE=3, LAST_SCENE=DAY_SCENE };
#define SAVER_CONFIG SCREEN_IDLE_DIR "/screen-saver.conf"
static struct {
  unsigned mask,scene,delay,wall,playing,choice,focus;
  unsigned cursor;
  bool menu,panel,visible,used,failed;
  uint64_t next, resume;
} saver;
static const char *const scenes[]={"off","freshwater","marine","day-cycle"};
static bool installed_scene(unsigned scene) { return scene==DAY_SCENE || (scene && scene<=2 && (saver.mask&scene)); }
bool screen_saver_active(void) { return saver.playing && !power_waiting() && !screen_guard_active(); }
bool screen_saver_wallpaper(void) { return installed_scene(saver.wall); }

static void saver_load(void) {
  saver.scene=saver.wall=0;
  saver.delay=2;
  int fd=open(SAVER_CONFIG,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if(fd<0)return;
  char buf[7];
  ssize_t n=read(fd,buf,sizeof buf);
  close(fd);
  if(n==6 && buf[0]>='0' && buf[0]<='3' && buf[1]==' ' && buf[2]>='1' && buf[2]<='5' &&
     buf[3]==' ' && buf[4]>='0' && buf[4]<='3' && buf[5]=='\n'){
    saver.scene=buf[0]-'0'; saver.delay=buf[2]-'0'; saver.wall=buf[4]-'0';
  }
}
static bool saver_save(unsigned scene,unsigned delay,unsigned wall) {
  char tmp[]=SCREEN_IDLE_DIR "/.screen-saver.XXXXXX";
  int fd=mkstemp(tmp);
  bool ok=false;
  if(fd>=0){
    bool written=dprintf(fd,"%u %u %u\n",scene,delay,wall)==6 && fsync(fd)==0;
    ok=close(fd)==0 && written && rename(tmp,SAVER_CONFIG)==0;
    if(!ok)unlink(tmp);
  }
  if(ok){
    saver.scene=scene;saver.delay=delay;saver.wall=wall;
    screen_idle_activity(hal.millis());
  }
  saver.failed=!ok;
  desktop_invalidate();
  return ok;
}
void screen_saver_clear_wallpaper(void) {
  if(saver.wall)saver_save(saver.scene,saver.delay,0);
}
void screen_saver_install(unsigned mask) {
  saver.mask=mask&3;
  if(saver.playing && !installed_scene(saver.playing))saver.playing=0;
  if((saver.scene && !installed_scene(saver.scene)) || (saver.wall && !installed_scene(saver.wall)))
    saver_save(installed_scene(saver.scene)?saver.scene:0,saver.delay,installed_scene(saver.wall)?saver.wall:0);
  desktop_invalidate();
}
static uint64_t saver_remaining(uint64_t now) {
  uint64_t duration=(uint64_t)delays[saver.delay].minutes*60000;
  uint64_t elapsed=now>idle.last_activity?now-idle.last_activity:0;
  return elapsed>=duration?0:duration-elapsed;
}
static void saver_play(unsigned scene) {
  saver.playing=scene;
  saver.next=0;
  desktop_invalidate();
}
static void saver_poll(uint64_t now) {
  if(!idle.armed || idle.inhibited || screen_guard_active() || power_waiting()) {
    if(saver.playing)saver_play(0);
    return;
  }
  if(!saver.playing && installed_scene(saver.scene) && !saver_remaining(now))saver_play(saver.scene);
}
void screen_saver_begin_frame(void){
  day_used=false;
  saver.used=false;
  saver.visible=false;
}
void screen_saver_end_frame(void){
  // 前一畫格的保留圖層已解除，現在才可釋放影像。
  if(!day_used && day)day_release();
  if(!saver.used && tank.base){free(tank.depth);free(tank.base);memset(&tank,0,sizeof tank);}
}
void screen_saver_thumbnail(int x,int y,int w,int h){
  const uint32_t *image=saver.wall==DAY_SCENE?day_render(hal.millis(),false):aq_still(saver.wall);
  if(saver.wall!=DAY_SCENE)saver.used=true;
  if(image)linux_image_blit_scaled(x,y,w,h,image,AQUA_W,AQUA_H);
}
/* 只延後動態桌布。閒置計時與全螢幕預覽不受輸入節流影響。 */
void screen_saver_input(uint64_t now) {
  if (!saver.playing && saver.visible) saver.resume=now+150;
}
void screen_saver_draw(int w,int h,bool fullscreen,bool animate) {
  unsigned scene=fullscreen?saver.playing:saver.wall;
  uint64_t now=hal.millis();
  bool advance=animate && (fullscreen || now>=saver.resume);
  const uint32_t *image;
  if(scene==DAY_SCENE){
    image=day_render(now,advance);
    saver.visible=animate || !image;
    saver.next=day_fd>=0?now+16:!image?now+1000:(now/125+1)*125;
  }else{
    image=advance?aq_render(scene,now):aq_still(scene);
    saver.used=true;
    saver.visible=animate;
    saver.next=aq_frame_start(aq_frame_at(now)+1);
  }
  if(!image){rect(0,0,w,h,0x09304a);return;}
  int width=w,height=h;
  if((int64_t)w*AQUA_H>(int64_t)h*AQUA_W)height=(w*AQUA_H+AQUA_W-1)/AQUA_W;
  else width=(h*AQUA_W+AQUA_H-1)/AQUA_H;
  // 海水場景在超寬螢幕保留底部沙床，避免把前景整列裁掉。
  int top=scene==2?h-height:(h-height)/2;
  linux_image_blit_scaled((w-width)/2,top,width,height,image,AQUA_W,AQUA_H);
}
size_t screen_saver_request(const char *request,char *out,size_t cap){
  bool valid=!strcmp(request,"status");
  for(unsigned i=0;i<=LAST_SCENE && !valid;i++){
    if(i && !installed_scene(i))continue;
    char cmd[48];
    snprintf(cmd,sizeof cmd,"wallpaper\t%s",scenes[i]);
    if(!strcmp(request,cmd))valid=saver_save(saver.scene,saver.delay,i);
    snprintf(cmd,sizeof cmd,"preview\t%s",scenes[i]);
    if(!strcmp(request,cmd) && !screen_guard_active() && !power_waiting()){
      screen_idle_activity(hal.millis());saver_play(i);valid=true;
    }
    snprintf(cmd,sizeof cmd,"set\t%s\tkeep",scenes[i]);
    if(!strcmp(request,cmd))valid=saver_save(i,saver.delay,saver.wall);
    for(unsigned d=1;d<DELAY_COUNT;d++){
      snprintf(cmd,sizeof cmd,"set\t%s\t%s",scenes[i],delays[d].wire);
      if(!strcmp(request,cmd))valid=saver_save(i,d,saver.wall);
    }
  }
  if(!valid)return 0;
  int n=snprintf(out,cap,"{\"freshwater_installed\":%s,\"marine_installed\":%s,\"screen_saver\":\"%s\",\"minutes\":%u,\"wallpaper\":\"%s\",\"active\":%s,\"playing\":\"%s\",\"max_fps\":%d,\"width\":%d,\"height\":%d}\n",
    installed_scene(1)?"true":"false",installed_scene(2)?"true":"false",
    scenes[saver.scene],delays[saver.delay].minutes,scenes[saver.wall],screen_saver_active()?"true":"false",
    scenes[screen_saver_active()?saver.playing:0],(saver.playing?saver.playing:saver.scene)==DAY_SCENE?8:AQUA_FPS,AQUA_W,AQUA_H);
  return n>0 && (size_t)n<cap?(size_t)n:0;
}

enum { AQ_BACK, AQ_TYPE, AQ_PREVIEW, AQ_SAVER, AQ_WALL, AQ_TIME, AQ_COUNT=AQ_TIME+DELAY_COUNT-1 };
void screen_saver_panel(unsigned scene) {
  linux_open_display_idle();
  saver.panel=true;
  saver.choice=scene?scene:saver.scene?saver.scene:saver.wall?saver.wall:installed_scene(1)?1:installed_scene(2)?2:DAY_SCENE;
  saver.menu=false;
  saver.focus=AQ_TYPE;
  desktop_invalidate();
}
static struct ControlRect saver_box(unsigned i,int w) {
  if(i==AQ_BACK)return (struct ControlRect){14,8,40,36};
  int left=w/3;
  if(i==AQ_TYPE)return (struct ControlRect){left,58,w-left-112,38};
  if(i==AQ_PREVIEW)return (struct ControlRect){w-104,58,90,38};
  if(i<AQ_TIME)return (struct ControlRect){14,104+((int)i-AQ_SAVER)*43,w-28,39};
  int col=(w-44)/5;
  return (struct ControlRect){14+((int)i-AQ_TIME)*(col+4),226,col,38};
}
static unsigned saver_label(unsigned scene){
  return scene==DAY_SCENE?T_day_cycle:scene==1?T_aquarium_fresh:T_aquarium_marine;
}
static struct ControlRect saver_item(unsigned scene,int w){
  struct ControlRect r=saver_box(AQ_TYPE,w);
  r.y+=r.h+4+(scene-1)*36;
  r.h=36;
  return r;
}
static void saver_panel_draw(int w){
  bool available=installed_scene(saver.choice);
  if(saver.focus!=AQ_TYPE)control_focus_outline(saver_box(saver.focus,w));
  control_icon_action(saver_box(AQ_BACK,w),IC_BACK,T_back,false);
  row_label(66,8,w-80,36,tr(T_aquarium_title),INK,1,false);
  row_label_pixels(16,58,w/3-20,38,tr(T_aquarium_type),INK,14,false);
  for(unsigned i=1;i<AQ_COUNT;i++){
    struct ControlRect r=saver_box(i,w);
    if(i==AQ_TYPE){
      control_field(r.x,r.y,r.w,r.h,saver.focus==i);
      row_label_pixels(r.x+9,r.y,r.w-37,r.h,tr(saver_label(saver.choice)),INK,14,false);
      linux_icon(saver.menu?IC_UP:IC_DOWN,r.x+r.w-24,r.y+11,16,DIM,0);
      control_hint(r,T_aquarium_type);
    }else if(i==AQ_SAVER || i==AQ_WALL){
      control_switch_row(r,tr(i==AQ_SAVER?T_aquarium_saver:T_aquarium_wallpaper),
                         (i==AQ_SAVER?saver.scene:saver.wall)==saver.choice,saver.focus==i);
    }else{
      unsigned label=i==AQ_PREVIEW?T_aquarium_preview:delays[i-AQ_TIME+1].label;
      bool on=i>=AQ_TIME && i-AQ_TIME+1==saver.delay;
      control_face(r.x,r.y,r.w,r.h,on);
      row_label_pixels(r.x+2,r.y,r.w-4,r.h,tr(label),on?ON_ACCENT:i==AQ_PREVIEW&&!available?DIM:INK,13,true);
      control_hint(r,label);
    }
  }

  row_label_pixels(16,191,w-32,30,tr(T_aquarium_start),DIM,14,false);
  unsigned info=saver.failed?T_screen_idle_save_failed:!available?T_aquarium_install:
    saver.scene && idle.delay && idle.delay<=saver.delay?T_aquarium_late:0;
  if(info)row_label_pixels(16,271,w-32,35,tr(info),DIM,13,false);
  if(saver.menu){
    struct ControlRect first=saver_item(1,w);
    control_field(first.x-2,first.y-2,first.w+4,36*LAST_SCENE+4,false);
    for(unsigned scene=1;scene<=LAST_SCENE;scene++){
      struct ControlRect r=saver_item(scene,w);
      control_row(r.x,r.y,r.w,r.h,saver.cursor==scene);
      row_label_pixels(r.x+9,r.y,r.w-35,r.h,tr(saver_label(scene)),installed_scene(scene)?INK:DIM,14,false);
      if(saver.choice==scene)linux_icon(IC_CHECK,r.x+r.w-23,r.y+10,16,ACCENT,0);
      control_hint(r,saver_label(scene));
    }
  }
}
static void saver_choose(unsigned i){
  saver.focus=i;
  if(i==AQ_BACK){saver.panel=false;idle.focus=SAVER_CHOICE;}
  else if(i==AQ_TYPE){saver.cursor=saver.choice;saver.menu=true;}
  else if(i>=AQ_TIME)saver_save(saver.scene,i-AQ_TIME+1,saver.wall);
  else if(installed_scene(saver.choice)){
    if(i==AQ_PREVIEW)saver_play(saver.choice);
    if(i==AQ_SAVER)saver_save(saver.scene==saver.choice?0:saver.choice,saver.delay,saver.wall);
    if(i==AQ_WALL)saver_save(saver.scene,saver.delay,saver.wall==saver.choice?0:saver.choice);
  }
  desktop_invalidate();
}
// 全螢幕動畫沿用上次的裁切與縮放索引。桌面失效、圖層混色或無法保留時仍完整重繪。
bool screen_saver_refresh(uint64_t now){
  if(!screen_saver_active() || !saver.used || !saver.visible || now<saver.next ||
     saver.playing==DAY_SCENE || tank.type!=saver.playing || !tank.image ||
     !linux_refresh_image_layer_range(tank.image,tank.image,AQUA_SIZE,0,AQUA_SIZE))return false;
  aq_render(saver.playing,now);
  saver.next=aq_frame_start(aq_frame_at(now)+1);
  return true;
}
unsigned screen_saver_wait(uint64_t now,unsigned wait){
  if(!saver.visible)return wait;
  uint64_t due=saver.next;
  if(!saver.playing && due<saver.resume)due=saver.resume;
  if(now>=due)return 0;
  return due-now<wait?(unsigned)(due-now):wait;
}
