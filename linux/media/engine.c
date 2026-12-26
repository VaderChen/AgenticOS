#define _POSIX_C_SOURCE 200809L
#include "protocol.h"
#include "audio-route.h"
#include "../audio/audio-spatial.h"
#include <mpv/client.h>
#include <mpv/render.h>
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static bool audio_server_configured(void) {
  const char *pulse = getenv("PULSE_SERVER"), *remote = getenv("PIPEWIRE_REMOTE");
  if ((pulse && *pulse) || (remote && *remote)) return true;
  const char *runtime = getenv("XDG_RUNTIME_DIR"), *pipewire = getenv("PIPEWIRE_RUNTIME_DIR");
  char fallback[64], path[4096];
  snprintf(fallback,sizeof fallback,"/run/user/%lu",(unsigned long)getuid());
  if (!runtime || !*runtime) runtime = fallback;
  if (!pipewire || !*pipewire) pipewire = runtime;
  const char *dirs[] = {pipewire,runtime};
  const char *names[] = {"pipewire-0","pulse/native"};
  for (unsigned i=0;i<2;i++) {
    struct stat metadata;
    int n = snprintf(path,sizeof path,"%s/%s",dirs[i],names[i]);
    if (n>0 && (size_t)n<sizeof path && !stat(path,&metadata) && S_ISSOCK(metadata.st_mode)) return true;
  }
  return false;
}
static bool transfer(int fd,void *buffer,size_t size,bool out) {
  unsigned char *next = buffer;
  while (size) {
    ssize_t n = out ? write(fd,next,size) : read(fd,next,size);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return false;
    next += n;
    size -= (size_t)n;
  }
  return true;
}
static bool send_packet(struct MediaPacket packet) {
  return transfer(STDOUT_FILENO,&packet,sizeof packet,true);
}
static double get_number(mpv_handle *mpv,const char *property) {
  double value = 0;
  return mpv_get_property(mpv,property,MPV_FORMAT_DOUBLE,&value) >= 0 && isfinite(value) ? value : 0;
}
static unsigned speed_percent(mpv_handle *mpv) {
  double speed=get_number(mpv,"speed");
  if (speed<0.5 || speed>2.0) return 0;
  unsigned percent=(unsigned)(speed*100+0.5);
  return media_speed_valid(percent) ? percent : 0;
}
static bool get_flag(mpv_handle *mpv,const char *property) {
  int value = 0;
  return mpv_get_property(mpv,property,MPV_FORMAT_FLAG,&value) >= 0 && value;
}
static unsigned msec(double seconds) {
  return seconds > 0 ? (unsigned)fmin(seconds * 1000,UINT32_MAX) : 0;
}
static uint64_t clock_ms(void) {
  struct timespec time;
  clock_gettime(CLOCK_MONOTONIC,&time);
  return (uint64_t)time.tv_sec*1000+(unsigned)time.tv_nsec/1000000;
}
static int64_t track_id(mpv_handle *mpv,const char *property) {
  int64_t id = 0;
  if (mpv_get_property(mpv,property,MPV_FORMAT_INT64,&id) < 0) return 0;
  return id;
}

static const mpv_node *field(const mpv_node *map,const char *key,mpv_format format) {
  if (map->format!=MPV_FORMAT_NODE_MAP) return NULL;
  const mpv_node_list *list=map->u.list;
  for (int i=0;i<list->num;++i)
    if (list->values[i].format==format && !strcmp(list->keys[i],key)) return &list->values[i];
  return NULL;
}
static bool send_tracks(unsigned type,struct MediaTracks *prior,struct MediaTracks *current) {
  if (!memcmp(prior,current,sizeof *current)) return true;
  *prior=*current;
  return send_packet((struct MediaPacket){type,sizeof *current,0,0}) &&
         transfer(STDOUT_FILENO,current,sizeof *current,true);
}
static bool report_tracks(mpv_handle *mpv,struct MediaTracks *prior,struct MediaTracks *subtitles) {
  mpv_node node={0};
  if (mpv_get_property(mpv,"track-list",MPV_FORMAT_NODE,&node)<0) return true;
  struct MediaTracks audio={0},subs={0};
  const int64_t aid=track_id(mpv,"aid"),sid=subtitles ? track_id(mpv,"sid") : 0;
  if (node.format==MPV_FORMAT_NODE_ARRAY) {
    for (int i=0;i<node.u.list->num;++i) {
      const mpv_node *entry=&node.u.list->values[i];
      const mpv_node *type=field(entry,"type",MPV_FORMAT_STRING);
      const mpv_node *id=field(entry,"id",MPV_FORMAT_INT64);
      if (!type || !id || id->u.int64<=0 || id->u.int64>UINT32_MAX) continue;
      bool sub=subtitles && !strcmp(type->u.string,"sub");
      if (!sub && strcmp(type->u.string,"audio")) continue;
      struct MediaTracks *list=sub ? &subs : &audio;
      if (list->count>=MEDIA_TRACK_LIMIT) continue;
      struct MediaTrack *track=&list->items[list->count++];
      track->id=(uint32_t)id->u.int64;
      if ((sub ? sid : aid)==id->u.int64) list->selected=list->count;
      const mpv_node *channels=field(entry,"demux-channel-count",MPV_FORMAT_INT64);
      if (channels && channels->u.int64>0 && channels->u.int64<=32) track->channels=(unsigned)channels->u.int64;
      const mpv_node *lang=field(entry,"lang",MPV_FORMAT_STRING);
      if (lang) {
        const char *code=lang->u.string;
        size_t n=0;
        while (n<sizeof track->language-1 && media_language_char(code[n])) ++n;
        if (!code[n]) memcpy(track->language,code,n);
      }
    }
  }
  mpv_free_node_contents(&node);
  return send_tracks(MEDIA_TRACKS,prior,&audio) &&
         (!subtitles || send_tracks(MEDIA_SUBTITLES,subtitles,&subs));
}

static unsigned track_value(mpv_handle *mpv,const char *name,unsigned limit) {
  int64_t value = 0;
  return mpv_get_property(mpv,name,MPV_FORMAT_INT64,&value) >= 0 && value>0 && value<=limit ?
         (unsigned)value : 0;
}
static struct MediaPacket source_audio(mpv_handle *mpv) {
  return (struct MediaPacket){MEDIA_AUDIO_INFO,
    track_value(mpv,"current-tracks/audio/demux-channel-count",32),
    track_value(mpv,"current-tracks/audio/demux-samplerate",768000),0};
}
static bool report_audio(mpv_handle *mpv,bool spatial,const struct MediaPacket *source,
                         struct MediaPacket *prior) {
  struct MediaPacket info = {MEDIA_AUDIO_INFO,0,0,0};
  if (source || track_id(mpv,"aid")>0) {
    info = source ? *source : source_audio(mpv);
    char *ao = mpv_get_property_string(mpv,"current-ao");
    if (ao && !strcmp(ao,"alsa"))
      info.third = spatial ? MEDIA_ROUTE_SPATIAL_DEVICE : MEDIA_ROUTE_DIRECT;
    mpv_free(ao);
  }
  if (info.first==prior->first && info.second==prior->second && info.third==prior->third) return true;
  *prior = info;
  return send_packet(info);
}

enum {
  /* BGR0 每列須對齊 64 位元組。在頻譜右側放波形，維持同一畫格的時間基準。 */
  DETAIL_WIDTH = (MEDIA_BARS+MEDIA_DETAIL_POINTS+15)&~15
};

static bool set_analysis(mpv_handle *mpv,bool detail) {
  const int64_t id = track_id(mpv,"aid");
  if (id <= 0) return false;
  char graph[640];
  /* 只在分析支線重採樣。每欄取四個頻率，涵蓋高頻對數分組中較寬的間隔。 */
  /* HLS 缺少時間戳時，以最近有效時間戳與取樣數推算，避免頻譜與波形錯位。 */
  snprintf(graph,sizeof graph,"[aid%lld]asplit=2[ao][vis];"
           "[vis]aresample=48000,asettb=1/48000,asetpts='N+if(isnan(PTS),ld(0),st(0,PTS-N))',asplit=2[s][w];"
           "[s]showcqt=s=72x128:bar_h=128:axis_h=0:sono_h=0:axis=0:fps=30:"
           "basefreq=10:endfreq=20000:count=1:fcount=4:timeclamp=0.25:tlength='min(tc,48/f)':bar_v=4:bar_g=3:"
           "cscheme=1|1|1|1|1|1,format=rgb24%s[s];"
           "[w]aformat=channel_layouts=mono,showwaves=s=%dx128:n=%d:mode=point:draw=full:colors=white,"
           "format=rgb24[w];[s][w]%s,pad=%d:ih,setsar=1[vo]",(long long)id,detail ? "" : ",pad=320:128",
           detail ? MEDIA_DETAIL_POINTS : MEDIA_WAVE_POINTS,detail ? 1 : 5,
           detail ? "hstack" : "vstack",detail ? DETAIL_WIDTH : MEDIA_WAVE_POINTS);
  return mpv_set_property_string(mpv,"lavfi-complex",graph) >= 0;
}
static bool configure_analysis(mpv_handle *mpv,bool *detail) {
  if (*detail && set_analysis(mpv,true)) return true;
  *detail = false;
  return set_analysis(mpv,false);
}
struct SpectrumHistory {
  float levels[MEDIA_BARS];
  uint64_t at;
};

static void spectrum_levels(const unsigned char *pixels,unsigned width,struct SpectrumHistory *history,
                            uint64_t now,uint8_t bars[MEDIA_BARS]) {
  /* 以實際畫格間隔換算原播放器在 60 FPS 的平滑係數。波形仍直接使用當前取樣。 */
  const float retention = history->at && now > history->at ?
                          powf(0.78f,(float)(now-history->at)*0.06f) : 0;
  float peak = 0;
  for (unsigned x = 0; x < MEDIA_BARS; ++x) {
    unsigned level = 0;
    for (unsigned y = 0; y < MEDIA_LEVELS; ++y) {
      if (pixels[(y*width+x)*4] < 32) continue;
      level = MEDIA_LEVELS-y;
      break;
    }
    const float smoothed = retention*history->levels[x]+(1-retention)*(float)level;
    /* 小於 1/8 階即使套用最大增益也不會顯示。 */
    history->levels[x] = smoothed < 0.125f ? 0 : smoothed;
    if (history->levels[x] > peak) peak = history->levels[x];
  }
  history->at = now;
  /* 沿用 FastFile Viewer 的自動增益。只調整頻譜的繪圖數值，保留實際音量和波形。 */
  if (peak) {
    const float gain = fminf(1.45f,0.92f/fmaxf(0.22f,peak/MEDIA_LEVELS));
    for (unsigned x = 0; x < MEDIA_BARS; ++x) {
      const float level = history->levels[x];
      if (level) bars[x] = (uint8_t)lroundf(MEDIA_LEVELS*powf(level*gain/MEDIA_LEVELS,0.85f));
    }
  }
}
static bool send_analysis(const unsigned char *pixels,struct SpectrumHistory *history,uint64_t now,
                          bool detail,unsigned mode) {
  if (detail) {
    struct MediaDetailSignal signal = {0};
    spectrum_levels(pixels,DETAIL_WIDTH,history,now,signal.bars);
    memset(signal.wave,MEDIA_LEVELS/2,sizeof signal.wave);
    /* 每欄只有一個取樣值。連續讀取每一列，避免逐欄跨頁掃描。 */
    if (mode != MEDIA_SPECTRUM) {
      for (unsigned y = 0; y < MEDIA_LEVELS; ++y) {
        const unsigned char *line = pixels+(y*DETAIL_WIDTH+MEDIA_BARS)*4;
        for (unsigned x = 0; x < MEDIA_DETAIL_POINTS; ++x)
          if (line[x*4] >= 32) signal.wave[x] = (uint8_t)y;
      }
    }
    return send_packet((struct MediaPacket){MEDIA_SIGNAL,sizeof signal,0,0}) &&
           transfer(STDOUT_FILENO,&signal,sizeof signal,true);
  }
  struct MediaSignal signal = {0};
  spectrum_levels(pixels,MEDIA_WAVE_POINTS,history,now,signal.bars);
  pixels += MEDIA_LEVELS*MEDIA_WAVE_POINTS*4;
  for (unsigned x = 0; x < MEDIA_WAVE_POINTS; ++x) {
    unsigned top = MEDIA_LEVELS, bottom = 0;
    for (unsigned y = 0; y < MEDIA_LEVELS; ++y) {
      if (pixels[(y*MEDIA_WAVE_POINTS+x)*4] < 32) continue;
      if (top == MEDIA_LEVELS) top = y;
      bottom = y;
    }
    if (top == MEDIA_LEVELS) top = bottom = MEDIA_LEVELS/2;
    signal.wave[x].top = (uint8_t)top;
    signal.wave[x].bottom = (uint8_t)bottom;
  }
  return send_packet((struct MediaPacket){MEDIA_SIGNAL,sizeof signal,0,0}) &&
         transfer(STDOUT_FILENO,&signal,sizeof signal,true);
}
static void set_legacy_visual(mpv_handle *mpv,unsigned selection) {
  int64_t id = track_id(mpv,"aid");
  const unsigned mode = selection & ~MEDIA_COLORS;
  if (id <= 0 || mode > MEDIA_BOTH) return;
  char graph[768];
  char spectrum[192], wave[128];
  snprintf(spectrum,sizeof spectrum,
           "showfreqs=s=640x360:mode=bar:fscale=log:ascale=log:win_size=4096:rate=30:colors=%s",
           selection & MEDIA_COLORS ? "0x6aafff|0x8c83f8" : "0xced9e8");
  snprintf(wave,sizeof wave,"showwaves=s=640x360:mode=cline:rate=30:colors=%s",
           selection & MEDIA_COLORS ? "0x62c7df|0xa293ff" : "0xced9e8");
  if (mode == MEDIA_BOTH)
    snprintf(graph,sizeof graph,
      "[aid%lld]asplit=3[ao][s][w];[s]%s,scale=640:230[sp];[w]%s,scale=640:130[wv];[sp][wv]vstack[vo]",
      (long long)id,spectrum,wave);
  else snprintf(graph,sizeof graph,"[aid%lld]asplit[ao][s];[s]%s[vo]",
               (long long)id,mode == MEDIA_SPECTRUM ? spectrum : wave);
  if (mpv_set_property_string(mpv,"lavfi-complex",graph) < 0)
    mpv_set_property_string(mpv,"lavfi-complex","");
}

int main(int argc,char **argv) {
  signal(SIGPIPE,SIG_IGN);
  char source[MEDIA_TEXT_LIMIT];
  const bool wallpaper = argc == 6 && !strcmp(argv[1],"--wallpaper");
  int frame_width = MEDIA_WIDTH, frame_height = MEDIA_HEIGHT;
  if (wallpaper) {
    char extra;
    if (strlen(argv[2]) >= sizeof source ||
        sscanf(argv[3],"%d%c",&frame_width,&extra) != 1 || frame_width < 1 || frame_width > MEDIA_WIDTH ||
        sscanf(argv[4],"%d%c",&frame_height,&extra) != 1 || frame_height < 1 || frame_height > MEDIA_HEIGHT ||
        (strcmp(argv[5],"fit") && strcmp(argv[5],"fill"))) return 2;
    strcpy(source,argv[2]);
  } else {
    uint32_t length;
    if (argc != 1 || !transfer(STDIN_FILENO,&length,sizeof length,false) || !length || length >= sizeof source ||
        !transfer(STDIN_FILENO,source,length,false) || memchr(source,0,length)) return 2;
    source[length] = 0;
  }
  const bool remote = media_url_host(source) != NULL;
  struct stat file;
  if (wallpaper && remote) return 2;
  if (!remote && (source[0] != '/' || stat(source,&file) || !S_ISREG(file.st_mode))) {
    send_packet((struct MediaPacket){MEDIA_FAILED,0,0,0});
    return 2;
  }
  mpv_handle *mpv = mpv_create();
  mpv_render_context *render = NULL;
  unsigned char *pixels = NULL;
  size_t pixel_capacity = 0;
  int result = 2;
  if (!mpv) goto done;
  mpv_set_option_string(mpv,"config","no");
  mpv_set_option_string(mpv,"terminal","no");
  mpv_set_option_string(mpv,"load-scripts","no");
  mpv_set_option_string(mpv,"ytdl","no");
  mpv_set_option_string(mpv,"autoload-files","no");
  mpv_set_option_string(mpv,"audio-display","no");
  mpv_set_option_string(mpv,"idle","yes");
  mpv_set_option_string(mpv,"keep-open","yes");
  mpv_set_option_string(mpv,"vo","libmpv");
  /* 系統合成器仍接收 BGR0。可用時以硬體解碼，再讀回既有畫格格式。 */
  mpv_set_option_string(mpv,"hwdec","auto-copy");
  mpv_set_option_string(mpv,"tls-verify","yes");
  mpv_set_option_string(mpv,"sub-auto",remote || wallpaper ? "no" : "exact");
  mpv_set_option_string(mpv,"audio-file-auto","no");
  mpv_set_option_string(mpv,"access-references",remote ? "yes" : "no");
  if (remote) {
    mpv_set_option_string(mpv,"demuxer-lavf-o","protocol_whitelist=http,https,tcp,tls,crypto");
    mpv_set_option_string(mpv,"network-timeout","15");
  }
  mpv_set_option_string(mpv,"demuxer-max-bytes",wallpaper ? "4MiB" : "16MiB");
  mpv_set_option_string(mpv,"demuxer-max-back-bytes",wallpaper ? "0" : "8MiB");
  const char *output = getenv("AGENTICOS_MEDIA_AUDIO");
  const bool spatial = !wallpaper && !(output && !strcmp(output,"null")) && audio_spatial_profile();
  struct AudioOutput preferred;
  if (wallpaper) {
    mpv_set_option_string(mpv,"aid","no");
    mpv_set_option_string(mpv,"sid","no");
    mpv_set_option_string(mpv,"loop-file","inf");
    mpv_set_option_string(mpv,"panscan",!strcmp(argv[5],"fill") ? "1" : "0");
    mpv_set_option_string(mpv,"demuxer-lavf-o","protocol_whitelist=file");
  } else if (output && !strcmp(output,"null")) mpv_set_option_string(mpv,"ao","null");
  else if (spatial) {
    mpv_set_option_string(mpv,"audio-device","alsa/default");
    /* 以虛擬裝置的配置輸出，保留僅使用側喇叭的 5.1 音軌。 */
    mpv_set_option_string(mpv,"audio-channels","7.1");
    mpv_set_option_string(mpv,"ad-lavc-downmix","no");
  }
  else if (audio_output_selected(&preferred) && (preferred.card || preferred.device ||
            access("/run/agenticos-audio-route",X_OK))) {
    char device[64];
    snprintf(device,sizeof device,"alsa/plughw:CARD=%s,DEV=%u",preferred.id,preferred.device);
    mpv_set_option_string(mpv,"audio-device",device);
  }
  else if (!access("/run/agenticos-audio-route",X_OK) &&
           !access("/opt/agenticos/voice/alsa.conf",R_OK)) {
    setenv("ALSA_CONFIG_PATH","/opt/agenticos/voice/alsa.conf",1);
    mpv_set_option_string(mpv,"audio-device","alsa/speaker");
  } else if (!audio_server_configured()) {
    /* 無桌面音訊服務時直接使用 ALSA，避免開檔時等待不存在的服務。 */
    mpv_set_option_string(mpv,"audio-device","alsa/default");
  }
  /* 等音軌與視覺化濾波器就緒才送出第一批取樣，避免重設輸出時跳過開頭。 */
  if (!wallpaper && mpv_set_option_string(mpv,"pause","yes") < 0) goto done;
  if (mpv_initialize(mpv) < 0) goto done;
  if (wallpaper || getenv("AGENTICOS_MEDIA_PROFILE"))
    mpv_observe_property(mpv,2,"hwdec-current",MPV_FORMAT_STRING);
  mpv_render_param init[] = {{MPV_RENDER_PARAM_API_TYPE,(void *)MPV_RENDER_API_TYPE_SW},{0}};
  if (mpv_render_context_create(&render,mpv,init) < 0) goto done;
  const char *load[] = {"loadfile",source,"replace",NULL};
  if (mpv_command_async(mpv,1,load) < 0) goto done;
  memset(source,0,sizeof source);
  uint64_t report_at = 0, frame_at = 0, release_at = 0;
  struct MediaTracks tracks={0},subtitles={0};
  bool watch_subtitles=false;
  bool watch_tracks=false,tracks_changed=false;
  bool wants_info = false, info_changed = false;
  struct MediaPacket prior_info = {0}, music_source = {0};
  bool start_paused = false, started = false, pause_pending = false;
  bool ready = false, audio = false, ended = false, pending_frame = false;
  bool visible = true, analysis_requested = false, analysis = false, detail = false;
  unsigned visual = MEDIA_BOTH|MEDIA_COLORS;
  struct SpectrumHistory spectrum = {0};
  for (;;) {
    struct pollfd io = {STDIN_FILENO,POLLIN,0};
    uint64_t tick = clock_ms();
    int delay = pending_frame && frame_at <= tick ? 0 :
                pending_frame && frame_at-tick < 15 ? (int)(frame_at-tick) : 15;
    int count = poll(&io,1,delay);
    if (count < 0 && errno == EINTR) continue;
    if (count < 0 || (io.revents & (POLLHUP|POLLERR|POLLNVAL))) break;
    if (io.revents & POLLIN) {
      struct MediaPacket packet;
      if (!transfer(STDIN_FILENO,&packet,sizeof packet,false)) break;
      if (packet.type == MEDIA_SET_PAUSED && packet.first <= 1 && !wallpaper) {
        if (!started) {
          start_paused = packet.first != 0;
          pause_pending = ready;
        } else if (!ended && !get_flag(mpv,"eof-reached")) {
          int pause = (int)packet.first;
          mpv_set_property_async(mpv,0,"pause",MPV_FORMAT_FLAG,&pause);
        }
      } else if (packet.type == MEDIA_TOGGLE) {
        if (!started && !wallpaper) {
          start_paused = !start_paused;
          pause_pending = ready;
        } else if (ended || get_flag(mpv,"eof-reached")) {
          const char *seek[] = {"seek","0","absolute",NULL};
          mpv_command_async(mpv,0,seek);
          int pause = 0;
          mpv_set_property_async(mpv,0,"pause",MPV_FORMAT_FLAG,&pause);
          ended = false;
        } else {
          const char *pause[] = {"cycle","pause",NULL};
          mpv_command_async(mpv,0,pause);
        }
      } else if ((packet.type == MEDIA_SEEK ||
                  (packet.type == MEDIA_SKIP && packet.first && packet.second <= 1)) &&
                 ready && get_flag(mpv,"seekable")) {
        char position[32];
        bool relative = packet.type == MEDIA_SKIP;
        snprintf(position,sizeof position,"%s%u.%03u",relative && packet.second ? "-" : "",
                 packet.first/1000,packet.first%1000);
        const char *seek[] = {"seek",position,relative ? "relative+exact" : "absolute",NULL};
        mpv_command_async(mpv,0,seek);
        ended = false;
      } else if (packet.type==MEDIA_SPEED && ready && !wallpaper) {
        // 連續按鍵以引擎目前值計算，避免桌面還沒收到上一筆回報。
        unsigned value=packet.first;
        if (value<=MEDIA_SPEED_UP) {
          unsigned current=speed_percent(mpv);
          if (!current) continue;
          if (value==MEDIA_SPEED_DOWN) value=current>50 ? current-25 : 50;
          else if (value==MEDIA_SPEED_UP) value=current<200 ? current+25 : 200;
          else value=current==200 ? 50 : current+25;
        }
        if (media_speed_valid(value)) {
          double speed=value/100.0;
          mpv_set_property(mpv,"speed",MPV_FORMAT_DOUBLE,&speed);
        }
      } else if (packet.type == MEDIA_VOLUME && packet.first <= 100) {
        double volume = packet.first;
        mpv_set_property_async(mpv,0,"volume",MPV_FORMAT_DOUBLE,&volume);
      } else if (packet.type == MEDIA_VISUAL && (packet.first & ~MEDIA_COLORS) <= MEDIA_BOTH) {
        visual = packet.first;
        if (audio && !analysis) set_legacy_visual(mpv,visual);
      } else if (packet.type == MEDIA_ANALYSIS && packet.first == sizeof(struct MediaSignal)) {
        if (!wallpaper && packet.third == MEDIA_AUDIO_INFO && !wants_info) {
          wants_info = info_changed = true;
          mpv_observe_property(mpv,3,"current-tracks/audio",MPV_FORMAT_NONE);
          mpv_observe_property(mpv,3,"current-ao",MPV_FORMAT_NONE);
        }
        if (!analysis_requested) {
          detail = packet.second == sizeof(struct MediaDetailSignal);
          if (audio) analysis = configure_analysis(mpv,&detail);
          analysis_requested = true;
        }
      } else if (packet.type==MEDIA_WATCH_TRACKS && !wallpaper && !watch_tracks &&
                 packet.first==sizeof tracks) {
        watch_tracks=tracks_changed=true;
        /* 舊桌面只要求音軌，避免傳送無法識別的字幕封包。 */
        watch_subtitles=packet.second==MEDIA_SUBTITLES;
        if (watch_subtitles) mpv_observe_property(mpv,4,"sid",MPV_FORMAT_NONE);
        mpv_observe_property(mpv,4,"track-list",MPV_FORMAT_NONE);
        mpv_observe_property(mpv,4,"aid",MPV_FORMAT_NONE);
      } else if ((packet.type==MEDIA_SELECT_TRACK || packet.type==MEDIA_SELECT_SUBTITLE) &&
                 ready && !audio && watch_tracks) {
        bool sub=packet.type==MEDIA_SELECT_SUBTITLE;
        const struct MediaTracks *list=sub ? &subtitles : &tracks;
        if (sub && watch_subtitles && !packet.first && !packet.second) {
          char *off="no";
          mpv_set_property_async(mpv,0,"sid",MPV_FORMAT_STRING,&off);
        } else if (packet.first && packet.first<=list->count) {
          int64_t id=list->items[packet.first-1].id;
          if (id==packet.second) mpv_set_property_async(mpv,0,sub ? "sid" : "aid",MPV_FORMAT_INT64,&id);
        }
      } else if (packet.type == MEDIA_VISIBLE) {
        const bool show = packet.first != 0;
        if (show && !visible) spectrum.at = 0;
        if (!show && visible && pixels) release_at = clock_ms()+MEDIA_FRAME_IDLE_MS;
        if (show) release_at = 0;
        visible = show;
        if (visible) pending_frame = true;
      }
      report_at = 0;
    }
    for (;;) {
      mpv_event *event = mpv_wait_event(mpv,0);
      if (event->event_id == MPV_EVENT_NONE) break;
      if (event->event_id == MPV_EVENT_FILE_LOADED) {
        started = false;
        ready = tracks_changed = info_changed = true;
        int64_t video = 0;
        mpv_get_property(mpv,"vid",MPV_FORMAT_INT64,&video);
        if (wallpaper && video <= 0) goto done;
        audio = video <= 0 && track_id(mpv,"aid") > 0;
        spectrum.at = 0;
        if (audio) {
          /* lavfi-complex 接管音軌後 aid 可能清空，須在掛上視覺化之前讀取來源。 */
          music_source = source_audio(mpv);
          /* 純音訊的第一張視覺化畫格較晚產生，不能為了對齊它裁掉開頭的音訊。 */
          mpv_set_property_string(mpv,"initial-audio-sync","no");
          analysis = analysis_requested && configure_analysis(mpv,&detail);
          if (!analysis) set_legacy_visual(mpv,visual);
        }
        if (!wallpaper && !start_paused && mpv_set_property_string(mpv,"pause","no") < 0) goto done;
        report_at = 0;
      } else if (event->event_id == MPV_EVENT_PROPERTY_CHANGE && event->reply_userdata == 2) {
        const mpv_event_property *property = event->data;
        if (property->format == MPV_FORMAT_STRING && property->data)
          fprintf(stderr,"%s_hwdec=%s\n",wallpaper ? "wallpaper" : "media",*(char *const *)property->data);
      } else if (event->event_id==MPV_EVENT_PROPERTY_CHANGE && event->reply_userdata==4) {
        tracks_changed=info_changed=true;
      } else if (event->event_id == MPV_EVENT_AUDIO_RECONFIG ||
                 (event->event_id == MPV_EVENT_PROPERTY_CHANGE && event->reply_userdata == 3)) {
        info_changed = true;
      } else if (event->event_id == MPV_EVENT_PLAYBACK_RESTART) {
        /* 掛上視覺化會重新初始化播放。第一個播放時段就緒後才接受桌面控制。 */
        if (ready && !started) {
          started = true;
          if (pause_pending) {
            int pause = start_paused;
            mpv_set_property_async(mpv,0,"pause",MPV_FORMAT_FLAG,&pause);
            pause_pending = false;
          }
          report_at = 0;
        }
        spectrum.at = 0;
      } else if (event->event_id == MPV_EVENT_END_FILE) {
        const mpv_event_end_file *end = event->data;
        if (end->reason == MPV_END_FILE_REASON_ERROR) goto done;
        ended = end->reason == MPV_END_FILE_REASON_EOF;
        report_at = 0;
      } else if ((event->event_id == MPV_EVENT_COMMAND_REPLY && event->reply_userdata == 1 && event->error < 0) ||
                 event->event_id == MPV_EVENT_SHUTDOWN) goto done;
    }
    if (watch_tracks && ready && !audio && tracks_changed) {
      if (!report_tracks(mpv,&tracks,watch_subtitles ? &subtitles : NULL)) break;
      tracks_changed=false;
    }
    if (wants_info && ready && info_changed) {
      if (!report_audio(mpv,spatial,audio ? &music_source : NULL,&prior_info)) break;
      info_changed = false;
    }
    uint64_t now = clock_ms();
    if (release_at && now >= release_at) {
      free(pixels);
      pixels = NULL;
      pixel_capacity = 0;
      release_at = 0;
    }
    pending_frame |= !!(mpv_render_context_update(render) & MPV_RENDER_UPDATE_FRAME);
    if (pending_frame && now >= frame_at) {
      pending_frame = false;
      frame_at = now+1000/(wallpaper ? WALLPAPER_RATE : MEDIA_RATE);
      int block = 0;
      if (!visible || !ready) {
        int skip = 1;
        mpv_render_param discard[] = {{MPV_RENDER_PARAM_SKIP_RENDERING,&skip},
                                      {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME,&block},{0}};
        mpv_render_context_render(render,discard);
      } else {
        int size[] = {analysis ? (detail ? DETAIL_WIDTH : MEDIA_WAVE_POINTS) : frame_width,
                      analysis ? (detail ? MEDIA_LEVELS : 2*MEDIA_LEVELS) : frame_height};
        size_t stride = (size_t)size[0]*4;
        const size_t needed = stride*(size_t)size[1];
        /* 純音訊只配置分析尺寸。影片或舊協定才需要完整畫格。 */
        if (needed > pixel_capacity) {
          free(pixels);
          pixels = NULL;
          if (posix_memalign((void **)&pixels,64,needed)) goto done;
          pixel_capacity = needed;
        }
        mpv_render_param target[] = {
          {MPV_RENDER_PARAM_SW_SIZE,size},{MPV_RENDER_PARAM_SW_FORMAT,(void *)"bgr0"},
          {MPV_RENDER_PARAM_SW_STRIDE,&stride},{MPV_RENDER_PARAM_SW_POINTER,pixels},
          {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME,&block},{0}
        };
        if (mpv_render_context_render(render,target) >= 0) {
          const bool sent = analysis ? send_analysis(pixels,&spectrum,now,detail,visual & ~MEDIA_COLORS) :
                            send_packet((struct MediaPacket){MEDIA_FRAME,(unsigned)frame_width,(unsigned)frame_height,0}) &&
                            transfer(STDOUT_FILENO,pixels,needed,true);
          if (!sent) break;
        }
      }
    }
    if (!wallpaper && now >= report_at) {
      report_at = now+250;
      unsigned status = (speed_percent(mpv)<<MEDIA_SPEED_SHIFT) | MEDIA_REFRESH_ON_SHOW | MEDIA_CAN_SET_PAUSED | MEDIA_CAN_SKIP |
                        (started || ended ? MEDIA_READY : 0) | (audio ? MEDIA_AUDIO_ONLY : 0) |
                        (get_flag(mpv,"pause") ? MEDIA_PAUSED : 0) |
                        (get_flag(mpv,"paused-for-cache") ? MEDIA_BUFFERING : 0) |
                        (get_flag(mpv,"seekable") ? MEDIA_SEEKABLE : 0) |
                        (ended || get_flag(mpv,"eof-reached") ? MEDIA_ENDED : 0);
      if (!send_packet((struct MediaPacket){MEDIA_STATUS,status,
                       msec(get_number(mpv,"time-pos")),msec(get_number(mpv,"duration"))})) break;
    }
  }
  result = 0;
done:
  if (result) send_packet((struct MediaPacket){MEDIA_FAILED,0,0,0});
  if (render) mpv_render_context_free(render);
  if (mpv) mpv_terminate_destroy(mpv);
  free(pixels);
  return result;
}
