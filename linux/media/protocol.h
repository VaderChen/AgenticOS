#pragma once
#include <stdint.h>
enum {
  MEDIA_FRAME = 1, MEDIA_STATUS, MEDIA_FAILED, MEDIA_SIGNAL, MEDIA_WALLPAPER_PATCH, MEDIA_WALLPAPER_SHARE,
  /* 僅在 MEDIA_ANALYSIS 第三欄要求後傳送，依序是來源聲道數、Hz、播放路徑。 */
  MEDIA_AUDIO_INFO, MEDIA_TRACKS, MEDIA_SUBTITLES,
  MEDIA_TOGGLE = 16, MEDIA_SEEK, MEDIA_VOLUME, MEDIA_VISUAL, MEDIA_VISIBLE, MEDIA_ANALYSIS, MEDIA_WATCH_TRACKS, MEDIA_SELECT_TRACK,
  MEDIA_SELECT_SUBTITLE, MEDIA_SET_PAUSED, MEDIA_SKIP, MEDIA_SPEED,
  /* 狀態第 16 至 23 位為實際倍速百分比，零表示未提供。 */
  MEDIA_SPEED_SHIFT = 16, MEDIA_SPEED_CYCLE = 0, MEDIA_SPEED_DOWN = 1, MEDIA_SPEED_UP = 2,
  MEDIA_READY = 1, MEDIA_PAUSED = 2, MEDIA_BUFFERING = 4, MEDIA_ENDED = 8,
  MEDIA_AUDIO_ONLY = 16, MEDIA_SEEKABLE = 32,
  /* 收到 MEDIA_VISIBLE=1 時，暫停及播畢也能重送目前畫格。 */
  MEDIA_REFRESH_ON_SHOW = 64,
  /* 支援 MEDIA_SET_PAUSED，第一欄 1 暫停、0 繼續。 */
  MEDIA_CAN_SET_PAUSED = 128,
  /* MEDIA_SKIP 第一欄為毫秒幅度，第二欄 1 往回、0 往前。 */
  MEDIA_CAN_SKIP = 256,
  MEDIA_SPECTRUM = 0, MEDIA_WAVEFORM, MEDIA_BOTH, MEDIA_COLORS = 4,
  MEDIA_WIDTH = 640, MEDIA_HEIGHT = 360, MEDIA_RATE = 30, MEDIA_FRAME_IDLE_MS = 750,
  WALLPAPER_RATE = 24, MEDIA_WALLPAPER_ACK = 1,
  MEDIA_BARS = 72, MEDIA_WAVE_POINTS = 320, MEDIA_LEVELS = 128,
  MEDIA_DETAIL_POINTS = 1600,
  MEDIA_TRACK_LIMIT = 32, MEDIA_TEXT_LIMIT = 4096
};
/* PATCH 的欄位是起始像素、像素數、0。SHARE 的欄位是寬、高、宿主畫格編號。 */
enum { MEDIA_ROUTE_NONE, MEDIA_ROUTE_DIRECT, MEDIA_ROUTE_PROTECTED, MEDIA_ROUTE_HRTF,
       MEDIA_ROUTE_SPATIAL_DEVICE };
static inline int media_speed_valid(unsigned percent) {
  return percent>=50 && percent<=200 && percent%25==0;
}
struct MediaPacket { uint32_t type, first, second, third; };
/* 只有訂閱後才會收到固定大小的音軌清單。selected 從 1 起算，0 表示未選。 */
struct MediaTrack { uint32_t id, channels; char language[16]; };
struct MediaTracks { uint32_t count, selected; struct MediaTrack items[MEDIA_TRACK_LIMIT]; };
static inline int media_language_char(unsigned char c) {
  return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='-';
}
struct MediaSignal {
  uint8_t bars[MEDIA_BARS];
  struct { uint8_t top, bottom; } wave[MEDIA_WAVE_POINTS];
};
/* MEDIA_ANALYSIS 的第二欄選填此結構大小，可與既有 320 點協定相容。 */
struct MediaDetailSignal {
  uint8_t bars[MEDIA_BARS];
  uint8_t wave[MEDIA_DETAIL_POINTS];
};
static inline const char *media_url_host(const char *url) {
  const char *host = 0;
  const char *http = "http://", *https = "https://";
  const char *a = url, *b = http;
  while (*b && *a == *b) { a++; b++; }
  if (!*b) host = a;
  else {
    a = url; b = https;
    while (*b && *a == *b) { a++; b++; }
    if (!*b) host = a;
  }
  if (!host || !*host || *host == '/' || *host == '?' || *host == '#') return 0;
  for (const unsigned char *p = (const unsigned char *)host; *p; p++)
    if (*p <= 32 || *p == 127 || *p == '\\') return 0;
  for (const char *p = host; *p && *p != '/' && *p != '?' && *p != '#'; p++)
    if (*p == '@') return 0;
  return host;
}
