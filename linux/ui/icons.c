#include "icons.h"
#include "font.h"
#include "coverage.h"
#include "icon-stroke.h"
#include <stdlib.h>
#include <math.h>
#include <stdbool.h>
#include <string.h>
enum { MASK_EDGE=44, CACHE_COUNT=96 };
struct Offset { uint8_t x, y; };
struct Mask {
  enum Icon id;
  int size, level;
  unsigned count;
  uint64_t *samples;
  uint8_t *alpha_rows;
};
static struct Mask masks[CACHE_COUNT];
static uint64_t scratch[MASK_EDGE * MASK_EDGE];
static unsigned replace_mask;

enum Icon linux_locale_icon(unsigned locale) {
  /* 與介面語言目錄的 en、zh-TW、ja、ko 順序一致。 */
  static const enum Icon icons[] = {IC_LANG_EN, IC_LANG_ZH, IC_LANG_JA, IC_LANG_KO};
  return locale < sizeof icons / sizeof icons[0] ? icons[locale] : IC_LANG_EN;
}

static void path(Pen p, const signed char *points, int n) {
  for (int i = 2; i < n; i += 2)
    stroke(p, points[i - 2], points[i - 1], points[i], points[i + 1], 1.8f);
}
#define PATH(...)                                                              \
  do {                                                                         \
    const signed char points[] = {__VA_ARGS__};                                \
    path(p, points, sizeof points);                                            \
  } while (0)
/* 圖示資產維持 24 單位畫布，沿用桌面的反鋸齒與著色快取。 */
#define LUCIDE_PATH(...) do { \
  static const unsigned char xy[] = {__VA_ARGS__}; \
  for (size_t i=2; i<sizeof xy; i+=2) \
    stroke(p,xy[i-2]*0.25f,xy[i-1]*0.25f,xy[i]*0.25f,xy[i+1]*0.25f,2.f); \
} while (0)
static void arc(Pen p,float cx,float cy,float rx,float ry,float start,float end,float width) {
  const float radians=0.01745329252f;
  int steps=(int)ceilf(fabsf(end-start)/9.f);
  float x=cx+rx*cosf(start*radians),y=cy+ry*sinf(start*radians);
  for(int i=1;i<=steps;i++){
    float a=(start+(end-start)*i/steps)*radians;
    float nx=cx+rx*cosf(a),ny=cy+ry*sinf(a);
    stroke(p,x,y,nx,ny,width); x=nx; y=ny;
  }
}
static void oval(Pen p,float cx,float cy,float rx,float ry) {
  arc(p,cx,cy,rx,ry,0,360,1.6f);
}
static void box(Pen p,int x,int y,int w,int h) {
  float r=2,weight=1.6f;
  stroke(p,x+r,y,x+w-r,y,weight); stroke(p,x+w,y+r,x+w,y+h-r,weight);
  stroke(p,x+w-r,y+h,x+r,y+h,weight); stroke(p,x,y+h-r,x,y+r,weight);
  arc(p,x+r,y+r,r,r,180,270,weight); arc(p,x+w-r,y+r,r,r,270,360,weight);
  arc(p,x+w-r,y+h-r,r,r,0,90,weight); arc(p,x+r,y+h-r,r,r,90,180,weight);
}
/* 快取使用筆畫形狀作為鍵，著色及畫面位置在輸出時決定。 */
static int icon_level(enum Icon id, int value) {
  switch (id) {
  case IC_VOLUME: return (value > 0) + (value > 33) + (value > 66);
  case IC_BATTERY: {
    /* 即使圖示只有 1 px，超過 72 筆也已經在右方 2 px 的取樣邊界以外。 */
    int64_t bars = (int64_t)value * 13 / 100;
    return bars <= 0 ? 0 : bars >= 72 ? 72 : (int)bars;
  }
  case IC_WIFI: return value < 0 ? -1 : value == 1 ? 1 : value == 2 ? 2 : 3;
  case IC_BLUETOOTH: case IC_CABLE: case IC_BELL: return value < 0 ? -1 : 0;
  case IC_VISIBILITY: return value != 0;
  default: return 0;
  }
}

static void raster(Pen p, enum Icon id, int val) {
  switch (id) {
#include "../third_party/lucide-toolbar.h"
  case IC_SMALL_GRID:
    for (int y=5;y<=19;y+=7) for (int x=5;x<=19;x+=7) stroke(p,x-1,y,x+1,y,3.f);
    break;
  case IC_BLUETOOTH:
    PATH(6,6,17,17,11,22,11,2,17,7,6,18);
    if (val < 0) PATH(2,3,22,22);
    break;
  case IC_POWER:
    arc(p,12,13,8,8,-52,232,1.8f);
    PATH(12,2,12,12);
    break;
  case IC_LOCK:
    arc(p,12,10,5,6,180,360,1.8f);
    box(p,4,10,16,11);
    PATH(12,14,12,17);
    break;
  case IC_MONITOR:
    box(p,2,4,20,15); PATH(4,12,8,12,10,7,13,16,15,11,20,11); PATH(8,22,16,22); break;
  case IC_PLAN:
    box(p,3,3,18,18); PATH(6,9,8,11,11,7); PATH(13,9,18,9); PATH(6,16,8,18,11,14); PATH(13,16,18,16); break;
  case IC_PLAY: PATH(7,4,20,12,7,20,7,4);break;
  case IC_NIGHT_LIGHT: PATH(12,3,8,4,5,7,3,12,4,17,8,21,13,21,17,19,21,14,
                           17,15,13,13,11,9,11,6,12,3);break;
  case IC_PAUSE: PATH(8,5,8,19); PATH(16,5,16,19);break;
  case IC_STOP: box(p,6,6,12,12);break;
  case IC_UP: PATH(5,15,12,8,19,15);break;
  case IC_DOWN: PATH(5,9,12,16,19,9);break;
  case IC_BACK: PATH(14,4,6,12,14,20);break;
  case IC_FORWARD: PATH(10,4,18,12,10,20);break;
  case IC_ADD: PATH(5,12,19,12); PATH(12,5,12,19);break;
  case IC_SHUFFLE:
    PATH(3,6,6,6,9,9); PATH(15,15,18,18,22,18); PATH(19,15,22,18,19,21);
    PATH(3,18,6,18,18,6,22,6); PATH(19,3,22,6,19,9); break;
  case IC_TURN_LEFT:
    PATH(3,9,7,5,13,4,18,6,21,11,21,16); PATH(3,3,3,9,9,9);
    PATH(5,13,15,13,15,21,5,21,5,13); break;
  case IC_TURN_RIGHT:
    PATH(21,9,17,5,11,4,6,6,3,11,3,16); PATH(21,3,21,9,15,9);
    PATH(19,13,9,13,9,21,19,21,19,13); break;
  case IC_MIRROR:
    PATH(12,2,12,22); PATH(8,5,2,19,8,19,8,5); PATH(16,5,22,19,16,19,16,5); break;
  case IC_RELOAD: PATH(20,10,18,6,13,4,8,5,4,9,4,15,8,20,15,20,19,17); PATH(20,4,20,10,14,10);break;
  case IC_BROWSER: oval(p,12,12,9,9); PATH(16,7,14,14,8,17,10,10,16,7);break;
  case IC_FOLDER: PATH(3,6,10,6,12,8,21,8,21,19,3,19,3,6);break;
  case IC_FILE: PATH(6,3,14,3,19,8,19,21,6,21,6,3); PATH(14,3,14,8,19,8);break;
  case IC_MAIL:
    box(p,3,5,18,14); PATH(4,7,12,13,20,7); break;
  case IC_PAINT:
    PATH(12,3,18,5,21,9,20,13,15,13,13,15,14,19,11,21,6,18,3,13,3,9,7,4,12,3);
    oval(p,7.8f,9.4f,0.6f,0.6f); oval(p,12,6.9f,0.6f,0.6f);
    oval(p,16.6f,8.6f,0.6f,0.6f); break;
  case IC_CODE:
    PATH(8,6,3,12,8,18); PATH(16,6,21,12,16,18); PATH(14,4,10,20); break;
  case IC_BOARD:
    box(p,3,3,18,18); PATH(6,12,18,12); PATH(12,6,12,18);
    oval(p,12,12,3.2f,3.2f); break;
  case IC_GOMOKU:
    box(p,3,3,18,18); PATH(6,18,18,6);
    oval(p,8,16,1.8f,1.8f); oval(p,12,12,1.8f,1.8f); oval(p,16,8,1.8f,1.8f); break;
  case IC_MINE:
    oval(p,12,12,5.4f,5.4f); PATH(12,3,12,6); PATH(12,18,12,21);
    PATH(3,12,6,12); PATH(18,12,21,12); PATH(5,5,8,8); PATH(16,16,19,19);
    PATH(5,19,8,16); PATH(16,8,19,5); oval(p,10,10,0.6f,0.6f); break;
  case IC_FILM:
    box(p,3,8,18,12); PATH(3,8,17,3,21,8); PATH(8,6,11,8); PATH(14,4,17,7);
    PATH(10,11,15,14,10,17,10,11); break;
  case IC_PRINTER: PATH(7,8,7,3,17,3,17,8); PATH(6,17,3,17,3,9,21,9,21,17,18,17);
    PATH(7,14,17,14,17,21,7,21,7,14); PATH(17,12,18,12); break;
  case IC_LINK:
    arc(p,8,12,5,5,90,270,1.8f);
    arc(p,16,12,5,5,-90,90,1.8f);
    PATH(8,7,10,7); PATH(8,17,10,17);
    PATH(14,7,16,7); PATH(14,17,16,17);
    PATH(8,12,16,12);
    break;
  case IC_SEARCH: oval(p,10,10,6,6); PATH(15,15,21,21); break;
  case IC_COPY: box(p,8,8,12,13); PATH(4,16,4,4,15,4);break;
  case IC_CUT:
    oval(p,6,18,3,3); oval(p,18,18,3,3); PATH(8,16,19,4); PATH(16,16,5,4);break;
  case IC_PASTE: PATH(8,5,4,5,4,21,20,21,20,5,16,5); box(p,8,3,8,5);
    PATH(8,12,16,12); PATH(8,16,15,16);break;
  case IC_CHAT:
    PATH(4, 4, 18, 4, 21, 7, 21, 15, 18, 18, 10, 18, 5, 22, 5, 18, 3, 16, 3, 7,
         4, 4);
    PATH(7, 9, 16, 9);
    PATH(7, 13, 13, 13);
    break;
  case IC_APPS:
    box(p, 2, 3, 8, 8);
    box(p, 14, 3, 8, 8);
    box(p, 2, 15, 8, 7);
    box(p, 14, 15, 8, 7);
    break;
  case IC_CONSOLE:
    box(p, 2, 4, 20, 16);
    PATH(6, 9, 9, 12, 6, 15);
    PATH(12, 15, 17, 15);
    break;
  case IC_NEW:
    PATH(12, 4, 5, 4, 3, 6, 3, 19, 5, 21, 18, 21, 20, 19, 20, 13);
    PATH(8, 16, 9, 12, 18, 3, 21, 6, 12, 15, 8, 16);
    break;
  case IC_KEYBOARD:
    box(p, 2, 5, 20, 14);
    for (int j = 0; j < 2; j++)
      for (int i = 0; i < 4; i++)
        stroke(p, 5 + i * 4, 9 + j * 3, 5.6f + i * 4, 9 + j * 3, 1.4f);
    PATH(8, 16, 16, 16);
    break;
  case IC_MOUSE:
    PATH(12, 2, 8, 3, 5, 6, 4, 10, 4, 15, 5, 19, 8, 21, 12, 22,
         16, 21, 19, 19, 20, 15, 20, 10, 19, 6, 16, 3, 12, 2);
    PATH(12, 6, 12, 10);
    break;
  case IC_VOICE:
    PATH(3, 11, 3, 15);
    PATH(7, 7, 7, 18);
    PATH(11, 4, 11, 21);
    PATH(15, 8, 15, 17);
    PATH(19, 10, 19, 15);
    break;
  case IC_GLOBE:
    oval(p, 12, 12, 9, 9);
    oval(p, 12, 12, 4, 9);
    PATH(3, 12, 21, 12);
    break;
  case IC_LANG_EN: /* EN */
    PATH(10, 6, 3, 6, 3, 18, 10, 18);
    PATH(3, 12, 9, 12);
    PATH(14, 18, 14, 6, 21, 18, 21, 6);
    break;
  case IC_LANG_ZH: /* 中 */
    PATH(4, 7, 20, 7, 20, 16, 4, 16, 4, 7);
    PATH(12, 3, 12, 21);
    break;
  case IC_LANG_JA: /* あ */
    PATH(5, 7, 10, 7, 17, 6);
    PATH(11, 3, 10, 9, 10, 15, 12, 19);
    PATH(16, 9, 14, 14, 11, 17, 7, 19, 5, 18, 5, 15, 7, 13, 11, 11,
         16, 11, 19, 13, 20, 16, 19, 19, 16, 21);
    break;
  case IC_LANG_KO: /* 한 */
    PATH(7, 3, 11, 3);
    PATH(4, 6, 14, 6);
    oval(p, 9, 10.5f, 3.5f, 2.2f);
    PATH(17, 3, 17, 15);
    PATH(17, 8, 21, 8);
    PATH(8, 16, 8, 21, 18, 21);
    break;
  case IC_ACCOUNT:
    oval(p, 12, 8, 4, 4);
    PATH(4, 20, 5, 16, 8, 14, 16, 14, 19, 16, 20, 20);
    break;
  case IC_USAGE:
    PATH(3, 4, 3, 20, 21, 20);
    PATH(7, 16, 7, 13);
    PATH(12, 16, 12, 9);
    PATH(17, 16, 17, 5);
    break;
  case IC_WAVEFORM:
    PATH(2,12,6,12,9,5,13,19,16,9,19,12,22,12);
    break;
  case IC_SPECTRUM_WAVEFORM:
    PATH(2,7,6,7,9,3,13,11,16,5,19,7,22,7);
    PATH(5,20,5,16); PATH(10,20,10,14);
    PATH(15,20,15,17); PATH(20,20,20,13);
    break;
  case IC_COLORS:
    oval(p,12,8,5,5);
    oval(p,8,15,5,5);
    oval(p,16,15,5,5);
    break;
  case IC_DISK:
    PATH(3,14,6,5,18,5,21,14,21,19,3,19,3,14,21,14);
    PATH(15,17,18,17);
    break;
  case IC_IMAGE:
    box(p,3,5,18,14);
    oval(p,8,9,1.2f,1.2f);
    PATH(4,16,9,12,12,15,16,10,20,14);
    break;
  case IC_ARCHIVE:
    box(p,3,4,18,16);
    PATH(3,9,21,9);
    PATH(10,13,14,13);
    break;
  case IC_TAG:
    PATH(3,3,12,3,21,12,12,21,3,12,3,3);
    oval(p,8,8,1,1);
    break;
  case IC_EJECT:
    PATH(5,14,12,5,19,14,5,14); PATH(5,19,19,19);
    break;
  case IC_CABLE:
    PATH(6,3,18,3,18,13,15,16,9,16,6,13,6,3);
    PATH(9,4,9,8); PATH(12,4,12,8); PATH(15,4,15,8);
    PATH(12,16,12,21,16,21);
    if (val < 0) PATH(2,3,21,22);
    break;
  case IC_WIFI:
    if (val >= 3 || val <= 0) {
      arc(p,12,19,15,15,228,312,1.8f);
    }
    if (val >= 2 || val <= 0) {
      arc(p,12,19,10,10,227,313,1.8f);
    }
    arc(p,12,19,5,5,220,320,1.8f);
    stroke(p, 12, 19, 12, 19, 3);
    if (val < 0) {
      PATH(3, 3, 21, 21);
    }
    break;
  case IC_BATTERY_CHARGING:
    PATH(7,6, 3,6, 1,8, 1,16, 3,18, 6,18);
    PATH(15,6, 18,6, 20,8, 20,16, 18,18, 14,18);
    PATH(23,10, 23,14);
    PATH(12,3, 7,13, 14,11, 9,21);
    break;
  case IC_PLUGGED:
    PATH(8,3, 8,9, 16,9, 16,3);
    PATH(4,9, 20,9);
    PATH(6,9, 6,14, 9,17, 15,17, 18,14, 18,9);
    PATH(12,17, 12,22);
    break;
  case IC_BATTERY:
    box(p, 1, 7, 19, 10);
    PATH(23, 10, 23, 14);
    for (int j = 0; j < val; j++)
      stroke(p, 4 + j, 10, 4 + j, 14, 1.4f);
    break;
  case IC_CLOSE:
    PATH(6, 6, 18, 18);
    PATH(18, 6, 6, 18);
    break;
  case IC_MINIMIZE:
    PATH(5, 13, 19, 13);
    break;
  case IC_MAXIMIZE:
    box(p,5,6,14,12);
    break;
  case IC_RESTORE:
    PATH(8,6,8,3,21,3,21,15,18,15);
    box(p,4,8,13,12);
    break;
  case IC_FULLSCREEN:
    PATH(4,9,4,4,9,4); PATH(15,4,20,4,20,9);
    PATH(20,15,20,20,15,20); PATH(9,20,4,20,4,15);
    break;
  case IC_EXIT_FULLSCREEN:
    PATH(4,9,9,9,9,4); PATH(15,4,15,9,20,9);
    PATH(20,15,15,15,15,20); PATH(9,20,9,15,4,15);
    break;
  case IC_OPEN:
    PATH(6, 4, 20, 12, 6, 20, 6, 4);
    break;
  case IC_INSTALL:
    PATH(12, 3, 12, 15);
    PATH(7, 10, 12, 15, 17, 10);
    PATH(3, 16, 3, 20, 21, 20, 21, 16);
    break;
  case IC_UPLOAD:
    PATH(12, 15, 12, 3);
    PATH(7, 8, 12, 3, 17, 8);
    PATH(3, 16, 3, 20, 21, 20, 21, 16);
    break;
  case IC_DELETE:
    PATH(4, 6, 20, 6);
    PATH(8, 6, 9, 3, 15, 3, 16, 6);
    PATH(6, 7, 7, 21, 17, 21, 18, 7);
    break;
  case IC_MIC:
    arc(p,12,6,3,3,180,360,1.7f); arc(p,12,11,3,3,0,180,1.7f);
    stroke(p,9,6,9,11,1.7f); stroke(p,15,6,15,11,1.7f);
    arc(p,12,11,7,7,0,180,1.8f);
    PATH(12, 18, 12, 22);
    break;
  case IC_SEND:
    PATH(3, 3, 21, 11, 3, 21, 7, 12, 3, 3);
    PATH(7, 12, 18, 11);
    break;
  case IC_MARK:
    PATH(2, 15, 7, 5, 13, 5, 8, 15, 2, 15);
    PATH(12, 18, 17, 8, 22, 8, 17, 18, 12, 18);
    break;
  case IC_BOOKMARK:
    PATH(6, 3, 18, 3, 18, 21, 12, 17, 6, 21, 6, 3);
    break;
  case IC_MORE:
    stroke(p,5,12,5,12,2.9f);
    stroke(p,12,12,12,12,2.9f);
    stroke(p,19,12,19,12,2.9f);
    break;
  case IC_PIN:
    PATH(11,3,21,13,18,14,15,12,11,16,11,19,5,13,8,13,12,9,10,6,11,3);
    PATH(8,16,3,21);
    break;
  case IC_BRANCH:
    oval(p,6,18,2.5f,2.5f);
    oval(p,6,5,2.5f,2.5f);
    oval(p,18,5,2.5f,2.5f);
    PATH(6,8,6,15);
    PATH(18,8,17,11,14,13,8,13,6,15);
    break;
  case IC_SPLIT_COLUMNS:
  case IC_SPLIT_ROWS:
    PATH(3,5,21,5,21,19,3,19,3,5);
    if (id == IC_SPLIT_COLUMNS) PATH(12,5,12,19);
    else PATH(3,12,21,12);
    break;
  case IC_PANE_FOCUS:
    PATH(3,9,20,9,16,5);
    PATH(3,15,7,19);
    PATH(3,15,20,15);
    break;
  case IC_TREE:
    PATH(5, 5, 5, 19, 10, 19);
    PATH(5, 5, 11, 5);
    PATH(5, 12, 10, 12);
    PATH(11, 5, 21, 5);
    PATH(10, 12, 21, 12);
    PATH(10, 19, 21, 19);
    break;
  case IC_VISIBILITY:
    PATH(2,12,6,8,10,6,14,6,18,8,22,12,18,16,14,18,10,18,6,16,2,12);
    oval(p,12,12,2.5f,2.5f);
    if (!val) PATH(4,3,20,21);
    break;
  case IC_SETTINGS:
    PATH(3, 7, 8, 7);
    oval(p, 11, 7, 3, 3);
    PATH(14, 7, 21, 7);
    PATH(3, 17, 13, 17);
    oval(p, 16, 17, 3, 3);
    PATH(19, 17, 21, 17);
    break;
  case IC_INFO:
    oval(p, 12, 12, 9, 9);
    stroke(p, 12, 8, 12, 8, 2.1f);
    PATH(11, 11, 12, 11, 12, 16);
    break;
  case IC_TOOL_LOG:
    box(p,3,3,18,18);
    PATH(7,8,8,9,10,7); PATH(13,8,17,8);
    PATH(7,15,8,16,10,14); PATH(13,15,17,15);
    break;
  case IC_SMILE:
    oval(p,12,12,9,9);
    PATH(8,9,9,9);
    PATH(15,9,16,9);
    arc(p,12,12,5,5,25,155,1.6f);
    break;
  case IC_CHARACTERS:
    PATH(3,19,9,5,15,19); PATH(5,14,13,14);
    PATH(16,9,22,9); PATH(19,6,19,12);
    break;
  case IC_CALCULATOR:
    box(p,5,2,14,20);
    PATH(8,7,16,7);
    PATH(8,12,10,12); PATH(14,12,16,12);
    PATH(8,17,10,17); PATH(14,17,16,17);
    break;
  case IC_COLOR_METER:
    PATH(12,7,16,3,19,3,22,6,22,9,18,13);
    PATH(11,6,19,14);
    PATH(12,9,4,17,3,21,7,20,15,12);
    break;
  case IC_COUNTDOWN:
    arc(p,12,12,9,9,-85,235,1.8f);
    PATH(12,3,12,7); PATH(7,7,12,12); break;
  case IC_STOPWATCH:
    oval(p,12,14,8,8); PATH(10,2,14,2); PATH(12,2,12,6);
    PATH(18,7,20,5); PATH(12,9,12,14); break;
  case IC_ALARM_CLOCK:
    oval(p,12,13,8,8); PATH(12,8,12,13,8,13);
    PATH(3,6,5,3,8,2); PATH(16,2,19,3,21,6);
    PATH(7,20,5,22); PATH(17,20,19,22); break;
  case IC_TIME:
    oval(p, 12, 12, 9, 9);
    PATH(12, 6, 12, 12, 16, 14);
    break;
  case IC_BELL:
    arc(p,12,10,6,6,180,360,1.8f);
    PATH(6,10,6,14,4,17,4,18,20,18,20,17,18,14,18,10);
    PATH(10,21,12,22,14,21);
    if (val < 0) PATH(3,3,21,21);
    break;
  case IC_VOLUME:
    PATH(2,9,6,9,11,5,11,19,6,15,2,15,2,9);
    if(val<=0){PATH(15,9,21,15);PATH(21,9,15,15);}
    if(val>0)arc(p,11,12,5,5,-52,52,1.8f);
    if(val>1)arc(p,11,12,8,8,-50,50,1.8f);
    if(val>2)arc(p,11,12,11,11,-48,48,1.8f);
    break;
  case IC_DISPLAY:
    box(p,2,4,20,14);PATH(12,18,12,21);PATH(8,21,16,21);break;
  case IC_CHECK:
    PATH(4, 12, 9, 17, 20, 6);
    break;
  }
}

static void draw_dense(const uint64_t *samples, int pitch, int x, int y, uint32_t color) {
  for (int row = 0; row < pitch; row++) for (int col = 0; col < pitch; col++) {
    uint64_t sample = samples[row * pitch + col];
    if (sample) linux_coverage(x + col - 2, y + row - 2, color, sample);
  }
}

static void draw_cached(const struct Mask *mask, int x, int y, uint32_t color) {
  if (!mask->count) return;
  const struct Offset *offsets = (const struct Offset *)(mask->samples + mask->count);
  for (unsigned i = 0; i < mask->count; i++)
    linux_coverage(x + offsets[i].x - 2, y + offsets[i].y - 2, color, mask->samples[i]);
}

/* 每列前兩個位元組保存有效區間，後面是原 64 個取樣的平均覆蓋率。
   需要四象限的輸出沿用原遮罩；顯示平均色的輸出可直接整列混色。 */
static bool draw_alpha_rows(struct Mask *mask,int x,int y,uint32_t color) {
  int pitch = mask->size+4, stride = pitch+2;
  if (!mask->alpha_rows) {
    uint8_t *rows = calloc((size_t)pitch,(size_t)stride);
    if (!rows) return false;
    const struct Offset *offsets = (const struct Offset *)(mask->samples+mask->count);
    for (unsigned i=0; i<mask->count; ++i) {
      uint8_t *row = rows+offsets[i].y*stride;
      int col = offsets[i].x;
      if (!row[1]) row[0] = col;
      row[1] = col+1;
      row[2+col] = (uint8_t)((__builtin_popcountll(mask->samples[i])*255+32)/64);
    }
    mask->alpha_rows = rows;
  }
  if (linux_try_blend_single_pass_bitmap(x-2,y-2,color,mask->alpha_rows+2,pitch,pitch,stride)) return true;
  for (int j=0; j<pitch; ++j) {
    const uint8_t *row = mask->alpha_rows+j*stride;
    int left = row[0], end = row[1];
    if (end > left) linux_blend_row(x+left-2,y+j-2,color,row+2+left,end-left);
  }
  return true;
}

static void save_mask(enum Icon id, int size, int level, int pitch) {
  unsigned count = 0;
  for (int i = 0; i < pitch * pitch; i++) count += scratch[i] != 0;
  uint64_t *samples = NULL;
  if (count) {
    /* 同一配置前段保存完整的 8×8 遮罩，後段保存對應的兩個座標。 */
    samples = malloc(count * (sizeof *samples + sizeof(struct Offset)));
    if (!samples) return;
    struct Offset *offsets = (struct Offset *)(samples + count);
    unsigned n = 0;
    for (int row = 0; row < pitch; row++) for (int col = 0; col < pitch; col++) {
      uint64_t sample = scratch[row * pitch + col];
      if (sample) {
        samples[n] = sample;
        offsets[n++] = (struct Offset){col, row};
      }
    }
  }
  struct Mask *mask = &masks[replace_mask++ % CACHE_COUNT];
  free(mask->samples);
  free(mask->alpha_rows);
  *mask = (struct Mask){.id=id,.size=size,.level=level,.count=count,.samples=samples};
}

void linux_icon(enum Icon id, int x, int y, int size, uint32_t color, int value) {
  if (size <= 0 || size > 4096) return;
  int pitch = size + 4, level = icon_level(id, value);
  if (pitch > MASK_EDGE) {
    uint64_t *samples = calloc((size_t)pitch * pitch, sizeof *samples);
    if (!samples) return;
    raster((Pen){x,y,size,color,samples,pitch}, id, level);
    draw_dense(samples, pitch, x, y, color);
    free(samples);
    return;
  }
  for (unsigned i = 0; i < CACHE_COUNT; i++) {
    if (masks[i].id == id && masks[i].size == size && masks[i].level == level) {
      if (masks[i].count && linux_coverage_uses_average() &&
          draw_alpha_rows(&masks[i],x,y,color)) return;
      draw_cached(&masks[i], x, y, color);
      return;
    }
  }
  memset(scratch, 0, (size_t)pitch * pitch * sizeof *scratch);
  raster((Pen){x,y,size,color,scratch,pitch}, id, level);
  save_mask(id, size, level, pitch);
  draw_dense(scratch, pitch, x, y, color);
}
