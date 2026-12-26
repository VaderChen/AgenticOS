/* 以桌面實際佇列和視窗測試宿主協定，僅替代雙向通訊端點。 */
#undef NDEBUG
#define send_frame capture_frame
#define linux_host_fullscreen_supported simulated_host
#include "../linux/apps/media-view.c"
#include <assert.h>
#include "../linux/shell/desktop-open.h"

static char sent[8192];
bool simulated_host(void) { return true; }
void capture_frame(char type,const char *value) {
  if ((unsigned char)type == HOST_MEDIA_FRAME) snprintf(sent,sizeof sent,"%s",value);
}
void occlusion_begin(uint32_t *,int,int);
#include <sys/socket.h>
static void check_native_audio(bool keep) {
  int pair[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK,0,pair));
  player.fd=pair[0];
  player.stopping=false;
  struct MediaPacket packets[]={
    {MEDIA_AUDIO_INFO,2,96000,MEDIA_ROUTE_SPATIAL_DEVICE},
    {MEDIA_AUDIO_INFO,99,44100,MEDIA_ROUTE_DIRECT},
    {MEDIA_STATUS,MEDIA_READY|MEDIA_AUDIO_ONLY|MEDIA_SEEKABLE,1234,4000}
  };
  assert(send(pair[1],packets,sizeof packets,0)==sizeof packets);
  media_view_poll();
  struct MediaAudioInfo info=media_audio_info();
  assert(media_audio_visible() && info.channels==2 && info.rate==96000 && info.route==MEDIA_ROUTE_SPATIAL_DEVICE);
  struct MediaPacket status={MEDIA_STATUS,MEDIA_READY|MEDIA_ENDED,4000,4000};
  assert(send(pair[1],&status,sizeof status,0)==sizeof status);
  media_view_poll();
  assert(!media_audio_visible() && !media_audio_info().rate);
  assert(send(pair[1],&packets[2],sizeof status,0)==sizeof status);
  media_view_poll();
  assert(media_audio_visible() && media_audio_info().rate==96000);
  if (!keep) {
    assert(media_queue_control("h",1)==8 && media_queue_control("g",1)==8);
  }
  packets[2].first |= MEDIA_CAN_SET_PAUSED;
  assert(send(pair[1],&packets[2],sizeof status,0)==sizeof status);
  media_view_poll();
  if (keep) return;
  struct MediaPacket sent_packet;
  while (recv(pair[1],&sent_packet,sizeof sent_packet,0)>0) {}
  media_view_tap(800-96+45,580,800,600);
  assert(player.volume==60);
  media_view_tap(800-110,580,800,600);
  assert(!player.volume);
  assert(media_view_key(KEY_M,true,false) && media_view_key(KEY_M,false,false) && player.volume==60);
  assert(media_view_key(KEY_DOWN,true,false) && player.volume==55);
  assert(media_view_key(KEY_UP,true,false) && player.volume==60);
  queue.open=true;
  assert(media_view_key(KEY_UP,true,false) && player.volume==60);
  queue.open=false;
  assert(set_player_volume(100));
  unsigned levels[]={60,0,60,55,60,100};
  for (unsigned i=0;i<sizeof levels/sizeof *levels;i++) {
    assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet);
    assert(sent_packet.type==MEDIA_VOLUME && sent_packet.first==levels[i]);
  }
  unsigned char id[8],id2[8],values[2];
  assert(media_playback_request("t",1,id)==4 && media_playback_request("c",1,id)==4);
  assert(!media_playback_request("h",1,id));
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SET_PAUSED && sent_packet.first==1);
  assert(media_playback_observe((char *)id,values) && !values[0]);
  packets[2].first |= MEDIA_PAUSED;
  assert(send(pair[1],&packets[2],sizeof status,0)==sizeof status);
  media_view_poll();
  assert(media_playback_observe((char *)id,values) && values[0]==3);
  assert(!media_playback_request("g",1,id2));
  assert(!media_playback_observe((char *)id,values));
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SET_PAUSED && sent_packet.first==0);
  assert(media_queue_control("t",1)==0);
  assert(!media_playback_observe((char *)id2,values));
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet && sent_packet.type==MEDIA_TOGGLE);
  for (unsigned i=0;i<4;i++) {
    assert(media_queue_control(i<2 ? "h" : "g",1)==0);
    assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
           sent_packet.type==MEDIA_SET_PAUSED && sent_packet.first==(i<2));
  }
  assert(!media_playback_request("j3250",5,id));
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SEEK && sent_packet.first==3250);
  assert(media_queue_control("j4001",5)==9);
  assert(media_queue_control("j-1",3)==4);
  assert(media_queue_control("j4294967296",11)==9);
  assert(media_playback_request("P101",4,id2)==9);
  assert(media_playback_request("P-1",3,id2)==4);
  assert(!media_playback_request("P25",3,id2));
  assert(!media_playback_observe((char *)id,values));
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SEEK && sent_packet.first==1000);
  assert(!media_queue_control("J-4294967295",12));
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SEEK && sent_packet.first==0);
  assert(!media_queue_control("J+4294967295",12));
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SEEK && sent_packet.first==4000);
  assert(!media_playback_speed() && !speed_button(800,480,false).w);
  assert(media_queue_control("Rd",2)==8);
  player.status |= 100u<<MEDIA_SPEED_SHIFT;
  assert(media_playback_speed()==100 && media_queue_control("Ra",2)==4);
  const unsigned speed_keys[]={KEY_LEFTBRACE,KEY_RIGHTBRACE,KEY_EQUAL};
  const unsigned expected[]={MEDIA_SPEED_DOWN,MEDIA_SPEED_UP,100};
  for (unsigned i=0;i<3;i++) {
    assert(media_view_key(speed_keys[i],true,false));
    assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
           sent_packet.type==MEDIA_SPEED && sent_packet.first==expected[i]);
  }
  struct ControlRect rate=speed_button(800,480,false);
  assert(rate.w && rate.x>=playback_button(PLAYBACK_FULLSCREEN,480).x+38 && rate.x+rate.w<800-119);
  media_view_tap(rate.x+5,rate.y+5,800,480);
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SPEED && sent_packet.first==MEDIA_SPEED_CYCLE);
  player.status |= MEDIA_CAN_SKIP;
  open_time_field();
  const char *invalid[]={"%","101%","5.5%","+5%","-0:00","-0:60","+0:04.001","++0:01"};
  for (unsigned i=0;i<sizeof invalid/sizeof *invalid;i++) {
    strcpy(media_view_editor(),invalid[i]);
    assert(!media_view_submit() && media_view_time_field());
  }
  strcpy(media_view_editor(),"-0:01.25");
  assert(media_view_submit());
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SKIP && sent_packet.first==1250 && sent_packet.second==1);
  open_time_field();
  strcpy(media_view_editor(),"73%");
  assert(media_view_submit());
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SEEK && sent_packet.first==2920);
  const unsigned keys[]={KEY_LEFT,KEY_RIGHT,KEY_J,KEY_L};
  for (unsigned k=0;k<4;k++) {
    assert(media_view_key(keys[k],true,false));
    assert(media_view_key(keys[k],false,false));
    assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
           sent_packet.type==MEDIA_SKIP && sent_packet.first==(k<2?5000:10000) &&
           sent_packet.second==(k%2==0));
  }
  assert(media_view_key(KEY_K,true,false));
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_TOGGLE);
  player.editing=true;
  assert(!media_view_key(KEY_EQUAL,true,false));
  assert(!media_view_key(KEY_J,true,false) && !media_view_key(KEY_K,true,false) &&
         !media_view_key(KEY_L,true,false));
  player.editing=false;
  assert(media_view_key(KEY_5,true,false));
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SEEK && sent_packet.first==2000);
  assert(media_view_key(KEY_0,true,false));
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SEEK && !sent_packet.first);
  assert(media_view_key(KEY_G,true,true) && media_view_time_field());
  strcpy(media_view_editor(),"0:60");
  assert(!media_view_submit() && media_view_editor());
  strcpy(media_view_editor(),"0:04.001");
  assert(!media_view_submit() && media_view_editor());
  strcpy(media_view_editor(),"0:03.25");
  assert(media_view_submit() && !media_view_editor());
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SEEK && sent_packet.first==3250);
  media_view_tap(30,350,640,400);
  assert(media_view_time_field() && media_view_key(KEY_ESCAPE,true,false) && !media_view_editor());
  player.status=MEDIA_READY|MEDIA_SEEKABLE;
  struct MediaTracks tracks={2,1,{{4,1,"eng"},{9,6,"jpn"}}};
  struct MediaPacket header={MEDIA_TRACKS,sizeof tracks,0,0};
  assert(send(pair[1],&header,sizeof header,0)==sizeof header);
  assert(send(pair[1],&tracks,8,0)==8);
  media_view_poll();
  assert(!player.tracks.count);
  assert(send(pair[1],(char *)&tracks+8,sizeof tracks-8,0)==sizeof tracks-8);
  media_view_poll();
  assert(player.tracks.count==2 && player.tracks.selected==1);
  unsigned char reply[37];
  assert(!media_tracks_snapshot(reply,sizeof reply-1,false));
  assert(media_tracks_snapshot(reply,sizeof reply,false)==sizeof reply && !strcmp((char *)reply+21,"jpn"));
  struct ControlRect tab=track_button(800,false);
  media_view_tap(tab.x+8,tab.y+8,800,480);
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SELECT_TRACK && sent_packet.first==2 && sent_packet.second==9);
  assert(player.tracks.selected==1);
  player.tracks.selected=2;
  assert(media_view_key(KEY_A,true,false));
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SELECT_TRACK && sent_packet.first==1 && sent_packet.second==4);
  media_view_fullscreen_reveal();
  tab=fullscreen_track(fullscreen_panel(800,480),false);
  fullscreen_tap(tab.x+8,tab.y+8,800,480);
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SELECT_TRACK && sent_packet.first==1);
  struct MediaTracks subs={2,1,{{3,0,"chi"},{7,0,"eng"}}};
  struct MediaPacket sub_header={MEDIA_SUBTITLES,sizeof subs,0,0};
  assert(send(pair[1],&sub_header,sizeof sub_header,0)==sizeof sub_header);
  assert(send(pair[1],&subs,sizeof subs,0)==sizeof subs);
  media_view_poll();
  assert(player.subtitles.selected==1 && player.tracks.selected==2);
  for (int width=320;width<=1024;width+=11) {
    struct ControlRect sound=track_button(width,false),cc=track_button(width,true);
    assert(cc.w>0 && cc.x>=108 && cc.x+cc.w+8<=sound.x && sound.x+sound.w<queue_toggle(width).x);
  }
  tab=track_button(800,true);
  media_view_tap(tab.x+8,tab.y+8,800,480);
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SELECT_SUBTITLE && sent_packet.first==2 && sent_packet.second==7);
  player.subtitles.selected=2;
  assert(media_view_key(KEY_S,true,false));
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SELECT_SUBTITLE && !sent_packet.first && !sent_packet.second);
  player.subtitles.selected=0;
  tab=fullscreen_track(fullscreen_panel(800,480),true);
  fullscreen_tap(tab.x+8,tab.y+8,800,480);
  assert(recv(pair[1],&sent_packet,sizeof sent_packet,0)==sizeof sent_packet &&
         sent_packet.type==MEDIA_SELECT_SUBTITLE && sent_packet.first==1 && sent_packet.second==3);
  assert(media_tracks_snapshot(reply,sizeof reply,true)==sizeof reply && !strcmp((char *)reply+21,"eng"));
  tracks.items[0].language[0]='\n';
  assert(send(pair[1],&header,sizeof header,0)==sizeof header);
  assert(send(pair[1],&tracks,sizeof tracks,0)==sizeof tracks);
  media_view_poll();
  assert(!player.tracks.count && player.fd>=0);
  player.status|=MEDIA_CAN_SET_PAUSED;
  assert(!media_playback_request("g",1,id));
  assert(media_playback_observe((char *)id,values) && !values[0]);
  disconnect();
  assert(!player.receipt && !media_playback_observe((char *)id,values));
  close(pair[1]);
  player.status=0;
  assert(!media_audio_visible() && !player.audio.channels && !player.subtitles.count);
}
int main(int argc,char **argv) {
  static uint32_t frame[1024*768];
  assert(linux_font_load("/fonts")>=2);
  windows_size(1024,768-LINUX_STATUS_HEIGHT);
  occlusion_begin(frame,1024,768);
  bool native=argc==2 && !strcmp(argv[1],"audio");
  if (native || argc==1) check_native_audio(native);
  bool live=argc==2 && !strcmp(argv[1],"live");
  if (!native && !live) {
    media_host_command("ready");
    media_host_command("player");
  }
  if (argc==2) {
    media_host_command("queue-v1");
    bool mac=!strcmp(argv[1],"mac");
    bool failed=!strcmp(argv[1],"failed");
    if (mac || failed) {
      const char *files[]={"test.mp3"};
      media_host_command("seek-v1");
      accept_items("/media/SSD",files,1,NULL);
      assert(!strcmp(sent,"file 1 /media/SSD/test.mp3"));
      media_host_command("timeline 1 0 3 1000 216000 1");
      if (mac) {
        media_host_command("volume-v1");
        media_host_command("volume 1 0 62 62");
      }
      if (failed) {
        media_host_command("timeline 1 0 2 43000 216000 1");
        media_host_command("timeline 1 0 7 0 0 0");
        assert(media_widget_state().retry && media_widget_state().position==43000);
        media_widget_action(false);
        assert(!strcmp(sent,"file 2 /media/SSD/test.mp3") && !media_widget_state().retry);
        media_host_command("timeline 2 0 2 43000 216000 1");
        media_host_command("timeline 2 0 7 0 0 0");
        media_host_command("timeline 2 0 2 45000 216000 1");
        media_host_command("ended 2");
      }
    }
    desktop_open_start();
    struct pollfd fds[DESKTOP_OPEN_FDS+1];
    desktop_open_waiters(fds);
    assert(fds[0].fd>=0);
    puts("ready");
    fflush(stdout);
    for (;;) {
      desktop_open_waiters(fds);
      if (live) {
        media_view_poll();
        fds[DESKTOP_OPEN_FDS]=(struct pollfd){media_view_fd(),media_view_events(),0};
        int result=poll(fds,DESKTOP_OPEN_FDS+1,50);
        if (result<0 && errno==EINTR) continue;
        assert(result>=0);
      } else assert(poll(fds,DESKTOP_OPEN_FDS,30000)>0);
      desktop_open_poll(fds,hal.millis(),strcmp(argv[1],"locked")!=0);
      if (mac && !strncmp(sent,"volume ",7)) {
        unsigned ticket,serial,level;
        assert(sscanf(sent,"volume %u %u %u",&ticket,&serial,&level)==3);
        assert(ticket==1 && level<=100);
        char report[80];
        snprintf(report,sizeof report,"volume 1 %u %u %u",serial,level,level ? level : player.restore_volume);
        sent[0]=0;
        media_host_command(report);
      }
      if (mac && !strncmp(sent,"control ",8)) {
        unsigned ticket,serial,ms;
        assert(sscanf(sent,"control %u %u seek %u",&ticket,&serial,&ms)==3);
        static const unsigned targets[]={43000,108000,0,216000};
        static unsigned seen;
        assert(ticket==1 && serial==++seen && serial<=4 && ms==targets[serial-1]);
        sent[0]=0;
        if (serial==4) {
          media_host_command("ended 1");
        } else {
          char report[80];
          snprintf(report,sizeof report,"timeline 1 %u 3 %u 216000 1",serial,ms);
          media_host_command(report);
        }
      }
    }
  }
  const char *names[] = {"music A.flac","movie.mkv"};
  accept_items("/music",names,1,NULL);
  assert(!strcmp(sent,"/music/music A.flac"));
  media_host_command("queue-v1");
  media_host_command("clips");
  accept_items("/music",names,2,NULL);
  assert(queue.count==2 && !strcmp(sent,"file 1 /music/music A.flac"));
  unsigned char host_state[12], token[8], result[2];
  media_host_command("timeline 2 0 2 43000 216000 1");
  media_host_command("timeline 4294967297 0 2 43000 216000 1");
  media_host_command("timeline 1 0 2 43000 216000 1 extra");
  media_playback_snapshot(host_state);
  assert(host_state[1]==6 && media_queue_control("h",1)==8);
  assert(!can_seek_time());
  media_host_command("timeline 1 0 2 43000 216000 1");
  media_playback_snapshot(host_state);
  assert(host_state[1]==2 && host_state[3]==1 && host_state[4]==248 && host_state[5]==167 && host_state[10]==3);
  assert(!media_playback_request("h",1,token) && !strcmp(sent,"control 1 1 pause"));
  media_host_command("timeline 1 0 3 43000 216000 1");
  assert(media_playback_observe((char *)token,result) && !result[0]);
  media_host_command("timeline 1 1 3 43000 216000 1");
  assert(media_playback_observe((char *)token,result) && result[0]==3);
  assert(!media_playback_request("g",1,token) && !strcmp(sent,"control 1 2 resume"));
  media_host_command("timeline 1 2 4 43000 216000 1");
  assert(media_playback_observe((char *)token,result) && !result[0]);
  media_host_command("timeline 1 2 2 43900 216000 1");
  assert(media_playback_observe((char *)token,result) && result[0]==2);
  assert(media_queue_control("j43000",6)==9);
  media_host_command("seek-v1");
  media_playback_snapshot(host_state);
  assert(host_state[2] && media_widget_state().position==43900);
  assert(media_queue_control("j216001",7)==9);
  unsigned char level;
  assert(media_playback_volume(0,&level)==8);
  media_host_command("volume-v1");
  media_host_command("volume 1 0 101 100");
  media_host_command("volume 1 0 50 50 extra");
  media_host_command("volume 2 0 50 50");
  assert(media_playback_volume(0,&level)==8);
  media_host_command("volume 1 0 40 40");
  assert(!media_playback_volume(0,&level) && level==40);
  assert(media_view_key(KEY_M,true,false) && !strcmp(sent,"volume 1 1 0"));
  media_host_command("volume 1 0 40 40");
  assert(media_playback_volume(0,&level)==8);
  media_host_command("volume 1 1 0 40");
  assert(!media_playback_volume(0,&level) && level==0);
  assert(media_view_key(KEY_M,true,false) && !strcmp(sent,"volume 1 2 40"));
  assert(media_view_key(KEY_UP,true,false) && !strcmp(sent,"volume 1 3 45"));
  media_host_command("volume 1 3 45 45");
  media_host_command("volume 1 2 40 40");
  assert(!media_playback_volume(0,&level) && level==45 && timeline.serial==2);
  assert(!media_queue_control("P50",3) && !strcmp(sent,"control 1 3 seek 108000"));
  assert(!media_queue_control("J-5000",6) && !strcmp(sent,"control 1 4 back 5000"));
  assert(media_view_key(KEY_L,true,false) && !strcmp(sent,"control 1 5 forward 10000"));
  assert(!media_playback_request("j43000",6,token) && !strcmp(sent,"control 1 6 seek 43000"));
  media_host_command("timeline 1 5 2 44000 216000 1");
  assert(media_playback_observe((char *)token,result) && !result[0]);
  media_host_command("timeline 1 6 3 43000 216000 1");
  assert(media_playback_observe((char *)token,result) && result[0]==3);
  assert(media_widget_state().paused && media_widget_state().position==43000);
  assert(media_view_key(KEY_G,true,true) && media_view_time_field());
  media_view_draw(800,480);
  assert(!media_view_key(KEY_5,true,false) && timeline.serial==6);
  strcpy(media_view_editor(),"3:36.001");
  media_view_draw(320,240);
  assert(media_view_key(KEY_ENTER,true,false) && media_view_editor() && timeline.serial==6);
  strcpy(media_view_editor(),"1:30.25");
  assert(media_view_key(KEY_ENTER,true,false) && !media_view_editor());
  assert(!strcmp(sent,"control 1 7 seek 90250"));
  media_host_command("timeline 1 7 3 90250 216000 1");
  media_view_tap(68,20,800,480);
  assert(media_view_time_field());
  strcpy(media_view_editor(),"0:02");
  media_view_tap(756,20,800,480);
  assert(!media_view_editor() && !strcmp(sent,"control 1 8 seek 2000"));
  media_view_tap(68,20,800,480);
  media_view_tap(20,20,800,480);
  assert(!media_view_editor() && timeline.serial==8);
  media_host_command("timeline 1 8 3 2000 216000 1");
  open_time_field();
  strcpy(media_view_editor(),"+2:00");
  media_view_draw(800,480);
  assert(timeline.serial==8 && media_view_submit() && !strcmp(sent,"control 1 9 forward 120000"));
  media_host_command("timeline 1 9 3 122000 216000 1");
  open_time_field();
  strcpy(media_view_editor(),"75%");
  assert(media_view_submit() && !strcmp(sent,"control 1 10 seek 162000"));
  media_host_command("timeline 1 10 3 162000 216000 1");
  struct ControlRect tab=queue_toggle(800);
  media_view_tap(tab.x+4,tab.y+4,800,480);
  assert(queue.open);
  struct ControlRect shuffle=queue_shuffle_button(800);
  assert(shuffle.x>=156 && shuffle.x+shuffle.w<queue_repeat_button(800).x);
  media_view_tap(shuffle.x+5,shuffle.y+5,800,480);
  assert(queue.shuffle && item_at(0)==0 && host_track==1);
  assert(media_view_key(KEY_S,true,true) && !queue.shuffle);
  assert(media_view_key(KEY_S,false,true) && !queue.shuffle);
  struct ControlRect repeat=queue_repeat_button(800);
  assert(repeat.x>=156 && repeat.x+repeat.w<=782);
  media_view_tap(repeat.x+4,repeat.y+4,800,480);
  assert(media_queue_repeat()==REPEAT_ALL);
  assert(media_view_key(KEY_R,true,true) && media_queue_repeat()==REPEAT_ONE);
  assert(media_view_key(KEY_R,false,true) && media_queue_repeat()==REPEAT_ONE);
  assert(media_view_key(KEY_R,true,true) && media_queue_repeat()==REPEAT_OFF);
  assert(media_view_key(KEY_DOWN,true,true));
  assert(queue.current==1 && queue.cursor==1 && host_track==1);
  assert(!strcmp(queue.paths[1],"/music/music A.flac"));
  struct ControlRect up=queue_move_button(false);
  media_view_tap(up.x+4,up.y+4,800,480);
  assert(queue.current==0 && queue.cursor==0 && host_track==1);
  assert(!queue_move(0,2) && queue.count==2);
  assert(media_queue_control("m\1\2",3)==0 && queue.current==1);
  assert(media_queue_control("m\1\2",3)==0 && queue.current==0);
  unsigned char tiny[4];
  assert(!media_queue_snapshot(tiny,sizeof tiny));
  media_host_present(true,1024,768,LINUX_STATUS_HEIGHT);
  assert(!strcmp(sent,"hide"));
  media_view_tap(tab.x+4,tab.y+4,800,480);
  assert(!queue.open);
  assert(media_view_key(KEY_G,true,true) && media_view_time_field());
  media_host_command("ended 1");
  assert(!media_view_editor());
  assert(queue.current==1 && !strcmp(sent,"file 2 /music/movie.mkv"));
  media_host_command("ended 1");
  assert(!(player.status & MEDIA_ENDED));
  media_host_command("timeline 1 2 3 43000 216000 1");
  media_playback_snapshot(host_state);
  assert(host_state[1]==6 && !media_playback_observe((char *)token,result));
  media_host_command("volume 1 3 45 45");
  assert(media_playback_volume(0,&level)==8);

  media_host_command("timeline 2 0 7 0 0 0");
  media_playback_snapshot(host_state);
  assert(host_state[1]==7 && !host_state[2] && !host_state[3]);
  previous_item();
  media_playback_snapshot(host_state);
  assert(host_state[1]==6);
  assert(queue.current==0 && !strcmp(sent,"file 3 /music/music A.flac"));
  assert(!media_queue_control("d2",2));
  media_host_command("ended 3");
  assert(queue.current==0 && !strcmp(sent,"file 4 /music/music A.flac"));
  media_host_command("ended 3");
  assert(host_track==4);
  next_item();
  assert(queue.current==1 && host_track==5);
  assert(!media_queue_control("d1",2));
  media_host_command("ended 5");
  assert(queue.current==0 && host_track==6);
  previous_item();
  assert(queue.current==1 && host_track==7);
  remove_item(0);
  assert(!has_next() && !has_previous());
  media_host_command("ended 7");
  assert(queue.current==0 && host_track==8);
  assert(!media_queue_control("d0",2));
  media_host_command("ended 8");
  assert(host_track==8 && (player.status & MEDIA_ENDED));
  assert(!media_queue_control("d2",2));
  const char *duplicates[]={"x.flac","x.flac","a.mp3","b.flac","c.flac","d.mp3"};
  accept_items("/music",duplicates,6,NULL);
  assert(start_item(3));
  set_shuffle(true);
  assert(item_at(0)==3 && !has_previous());
  char *sequence[6];
  for (size_t i=0;i<6;i++) {
    sequence[i]=queue.paths[item_at(i)];
    for (size_t j=0;j<i;j++) assert(sequence[i]!=sequence[j]);
  }
  assert(queue_move(3,1) && queue.current==1);
  for (size_t i=0;i<6;i++) assert(queue.paths[item_at(i)]==sequence[i]);
  assert(finish_item() && queue.paths[queue.current]==sequence[0]);
  set_repeat(REPEAT_ALL);
  for (size_t i=1;i<6;i++) assert(finish_item() && queue.paths[queue.current]==sequence[i]);
  assert(finish_item() && queue.paths[queue.current]==sequence[0]);
  next_item();
  remove_item(queue.current);
  assert(queue.paths[queue.current]==sequence[2]);
  previous_item();
  assert(queue.paths[queue.current]==sequence[0]);
  assert(!media_shuffle_snapshot(tiny,sizeof tiny));
  if (!queue.open) toggle_queue();
  struct ControlRect keep=queue_keep_button(800);
  assert(keep.w>40 && keep.x+keep.w<queue_shuffle_button(800).x);
  assert(queue_keep_button(300).w==0 && queue_keep_button(440).w==40);
  unsigned prior_track=host_track;
  queue.cursor=(queue.current+1)%queue.count;
  media_view_tap(keep.x+4,keep.y+4,800,480);
  assert(queue.count==1 && queue.paths[0]==sequence[0] && queue.current==0);
  assert(queue.first==0 && queue.cursor==0 && item_at(0)==0);
  assert(queue.shuffle && queue.repeat==REPEAT_ALL && host_track==prior_track);
  assert(!media_queue_control("K",1) && queue.paths[0]==sequence[0]);
  media_host_command("netflix");
  assert(media_queue_control("K",1)==6);
  assert(media_queue_control("f1",2)==6);
  assert(media_queue_control("d0",2)==6);
  assert(!queue.count && !strcmp(sent,"netflix"));
  assert(media_queue_control("c",1)==6 && host_streaming);
  assert(!media_host_spotify());
  media_host_command("spotify");
  assert(media_host_spotify() && media_host_streaming() && !strcmp(sent,"spotify"));
  assert(media_queue_control("c",1)==6);
  media_host_command("audio 2 6 48000");
  media_host_command("audio 3 99 48000");
  assert(media_audio_visible() && media_audio_info().channels==6);
  assert(host_audio.route==2 && host_audio.channels==6 && host_audio.rate==48000);
  window_open(WIN_AUDIO_DEVICES);
  media_host_present(true,1024,768,LINUX_STATUS_HEIGHT);
  assert(!strncmp(sent,"rect ",5));
  media_view_close();
  assert(media_queue_repeat()==REPEAT_OFF && !queue.shuffle);
  assert(!media_audio_visible());
  assert(!strcmp(sent,"close") && !host_audio.route);
  puts("播放列表、舊版相容、曲終切換、音軌回報與重疊視窗通過");
  return 0;
}
