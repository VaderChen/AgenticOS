#ifndef AGENTICOS_LINUX
#define AGENTICOS_LINUX
#endif
#include "../linux/audio/audio-devices-view.c"
#include "../linux/audio/volume-layout.h"
#undef NDEBUG
#include <assert.h>

static void deliver_devices(const char *data) {
  query.reply=strdup(data);
  query.used=strlen(data);
  assert(query.reply && parse());
}

static void verify_hotplug(void) {
  direction=OUTPUT;
  deliver_devices("v2\tA:0\tMIC:2\tstandard\noutput\tA:0\tA\noutput\tB:1\tB\ninput\tMIC:2\tMic\n");
  assert(cursor==1 && device_index(&snapshot,INPUT,"MIC:2")==1);
  cursor=2;
  deliver_devices("v2\tA:0\tMIC:2\tstandard\noutput\tB:1\tB\noutput\tA:0\tA\n");
  assert(cursor==1 && !strcmp(snapshot.items[cursor-1].id,"B:1"));
  deliver_devices("v2\tA:0\tMIC:2\tstandard\noutput\tB:1\tB\n");
  assert(!cursor && !snapshot.connected[OUTPUT]);
  deliver_devices("v2\tA:0\tMIC:2\tstandard\noutput\tB:1\tB\noutput\tA:0\tA\n");
  assert(cursor==2 && snapshot.connected[OUTPUT]);
  deliver_devices("v1\tauto\tauto\n");
  assert(!cursor && !snapshot.spatial_supported);
  snapshot_free(&snapshot);
}

static void verify_slider(int w,bool panel) {
  struct VolumeLayout v=volume_layout_for(w,32,panel,58);
  struct ControlRect t=v.track;
  assert(t.w>0 && t.x>v.speaker.x+v.speaker.w);
  assert(!volume_track_hit(v,v.speaker.x+15,50));
  assert(!volume_track_hit(v,v.slider.x+v.slider.w-25,50));
  assert(!volume_track_hit(v,v.mute.x+1,v.mute.y+1));
  assert(volume_track_hit(v,t.x,50) && volume_track_hit(v,t.x+t.w,50));
  assert(volume_percent_at(t,t.x-10)==0 && volume_percent_at(t,t.x+t.w+10)==100);
  int last=0;
  for (int i=0;i<=t.w;++i) {
    int level=volume_percent_at(t,t.x+i);
    assert(level>=last && level<=100);
    last=level;
  }
}

/* 驗證分段最右側的餘數像素也能命中，列高切換不碰到底部狀態。 */
static void verify_streams(void) {
  struct AudioOutput address;
  assert(audio_endpoint_parse("Intel:65535",&address) && address.device==65535);
  assert(!strcmp(address.id,"Intel"));
  assert(!audio_endpoint_parse("Intel:65536",NULL));
  assert(!audio_endpoint_parse("Intel:00",NULL));
  assert(!audio_endpoint_parse("../card:1",NULL));
  deliver_devices("v2\tauto\tauto\toff\noutput\tA:0\tA\noutput\tB:1\tB\ninput\tC:0\tC\n");
  for (int i=0;i<3;i++) snapshot.items[i].streams=3;
  top=1;
  last_rows=1;
  assert(sample_devices_visible());
  assert(snapshot.items[0].streams==-1 && snapshot.items[1].streams==3 && snapshot.items[2].streams==3);
  assert(!sample_devices_visible());
  direction=INPUT;
  assert(sample_devices_visible() && snapshot.items[2].streams==-1 && snapshot.items[1].streams==3);
  snapshot_free(&snapshot);
}

/* 在測試機上以 --ui 的內容檢查實際開啟的端點。 */
static void verify_live(const char *expected) {
  char data[MAX_REPLY];
  size_t bytes=fread(data,1,sizeof data-1,stdin);
  assert(bytes && feof(stdin));
  data[bytes]=0;
  deliver_devices(data);
  last_rows=(int)entries();
  assert(sample_devices_visible());
  size_t opened=0;
  for (size_t i=0;i<snapshot.count[OUTPUT];i++) {
    struct Device *item=&snapshot.items[i];
    assert(item->streams>=0);
    if (item->streams) {
      assert(!strcmp(item->id,expected));
      opened++;
    }
  }
  assert(opened==(size_t)!!strcmp(expected,"idle"));
  snapshot_free(&snapshot);
  printf("PCM_UI_OK %s\n",expected);
}

static void verify_delayed_poll(void) {
  int pair[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
  query.fd=pair[0];
  assert(!fcntl(query.fd,F_SETFL,O_NONBLOCK));
  const char *header="v2\tauto\tauto\toff\n";
  assert(write(pair[1],header,strlen(header))==(ssize_t)strlen(header));
  drain_audio_reply();
  assert(query.fd>=0 && query.used==strlen(header) && !query.failed);
  for(int i=0;i<180;i++) assert(dprintf(pair[1],"output\tPCH:%d\tAnalog speaker\n",i)>0);
  close(pair[1]);
  drain_audio_reply();
  assert(query.fd<0 && !query.failed && query.used>4096 && parse());
  assert(snapshot.count[OUTPUT]==180);
  snapshot_free(&snapshot);
  query.capacity=query.used=0;
}

int main(int argc,char **argv) {
  if (argc==2) { verify_live(argv[1]); return 0; }
  verify_delayed_poll();
  verify_streams();
  verify_hotplug();
  for (int w=316;w<=1024;++w) {
    verify_slider(w,true);
    verify_slider(w,false);
    struct ControlRect out=tab(OUTPUT,w), in=tab(INPUT,w);
    assert(out.x+out.w==in.x && in.x+in.w<=spatial_button(w).x);
    int x=12;
    for (int i=0;i<SPATIAL_MODES;++i) {
      struct ControlRect r=spatial_option(i,w);
      assert(r.x==x && control_contains(r,x+r.w-1,r.y+r.h-1));
      x+=r.w;
    }
    assert(x==w-12);
  }
  snapshot.spatial_supported=true;
  for (direction=OUTPUT;direction<DIRECTIONS;++direction) {
    int previous=0;
    for (int h=276;h<=800;++h) {
      struct ListView v=list(400,h);
      assert(v.rows>=1 && v.area.y+v.area.h<=h-40);
      assert(v.rows==list(0,h).rows && v.rows>=previous);
      assert(v.row_height>=40 && v.row_height<=52);
      previous=v.rows;
      for (int i=0;i<v.rows;++i) {
        struct ControlRect r=list_view_row(v,i);
        assert(list_view_hit(v,r.x,r.y+r.h-1)==i);
      }
    }
  }
}
