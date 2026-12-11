#pragma once
#include <stdint.h>
enum {
  MEDIA_FRAME = 1, MEDIA_STATUS, MEDIA_FAILED, MEDIA_SIGNAL, MEDIA_WALLPAPER_PATCH, MEDIA_WALLPAPER_SHARE,
  MEDIA_TOGGLE = 16, MEDIA_SEEK, MEDIA_VOLUME, MEDIA_VISUAL, MEDIA_VISIBLE, MEDIA_ANALYSIS,
  MEDIA_READY = 1, MEDIA_PAUSED = 2, MEDIA_BUFFERING = 4, MEDIA_ENDED = 8,
  MEDIA_AUDIO_ONLY = 16, MEDIA_SEEKABLE = 32,
  /* 收到 MEDIA_VISIBLE=1 時，暫停及播畢也能重送目前畫格。 */
  MEDIA_REFRESH_ON_SHOW = 64,
  MEDIA_SPECTRUM = 0, MEDIA_WAVEFORM, MEDIA_BOTH, MEDIA_COLORS = 4,
  MEDIA_WIDTH = 640, MEDIA_HEIGHT = 360, MEDIA_RATE = 30, MEDIA_FRAME_IDLE_MS = 750,
  WALLPAPER_RATE = 24, MEDIA_WALLPAPER_ACK = 1,
  MEDIA_BARS = 72, MEDIA_WAVE_POINTS = 320, MEDIA_LEVELS = 128,
  MEDIA_DETAIL_POINTS = 1600,
  MEDIA_TEXT_LIMIT = 4096
};
/* PATCH 的欄位是起始像素、像素數、0。SHARE 的欄位是寬、高、宿主畫格編號。 */
struct MediaPacket { uint32_t type, first, second, third; };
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
