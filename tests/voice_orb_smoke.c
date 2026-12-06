#include "../kernel/voice-orb.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 512, H = 240 };
static uint32_t first[H][W], next[H][W];
static void render_glow(uint32_t *p, unsigned tick, unsigned level, unsigned seed, bool ribbon) {
  for (int i = 0; i < H * W; i++)
    p[i] = ORB_SKY;
  voice_glow(p, W, W / 2, H / 2, 235, tick, level, seed, false, ribbon);
}
static void render(uint32_t *p, unsigned tick, unsigned level, unsigned seed) {
  render_glow(p,tick,level,seed,false);
}
static int difference(void) {
  int changed = 0;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      if (y < 29 || y >= 212 || x < 21 || x >= 492)
        assert(next[y][x] == ORB_SKY);
      if (next[y][x] != first[y][x])
        changed++;
    }
  return changed;
}
int main(void) {
  render(&first[0][0], 40, 0, 1234);
  render(&next[0][0], 40, 0, 1234);
  assert(!difference());
  render(&next[0][0], 40, 80, 1234);
  assert(difference() > 3000);
  render(&next[0][0], 240, 0, 1234);
  assert(difference() > 3000);
  render(&next[0][0], 40, 0, 731);
  assert(difference() > 3000);
  /* 換色週期交界只允許連續的色彩變化。 */
  render(&first[0][0], 8579, 0, 1234);
  render(&next[0][0], 8580, 0, 1234);
  long total = 0;
  for (int y = 55; y < 185; y++)
    for (int x = 40; x < W - 40; x++)
      for (int bit = 0; bit < 24; bit += 8) {
        total += abs((int)((first[y][x] >> bit) & 255) -
                     (int)((next[y][x] >> bit) & 255));
      }
  assert(total < 3L * 130 * (W - 80) * 5);
  render_glow(&first[0][0],40,0,1234,true);
  render_glow(&next[0][0],40,80,1234,true);
  assert(difference()>3000);
  for (int y=0;y<H;y++) if (abs(y-H/2)>235*VOICE_RIBBON_HEIGHT/240)
    for (int x=0;x<W;x++) assert(next[y][x]==ORB_SKY);
  render_glow(&next[0][0],40,0,731,true);
  assert(difference()>3000);
  puts("圓球範圍、音量、隨機配色與換色連續性通過");
}
