#pragma once
#include <stdint.h>

// 以單調時鐘換算絕對幀號，避免固定 33 毫秒的累積誤差。落後時直接跳到當前幀。
enum { AQUA_FPS=30 };
static inline uint64_t aq_frame_at(uint64_t ms){
  return ms/1000*AQUA_FPS + ms%1000*AQUA_FPS/1000;
}
static inline uint64_t aq_frame_start(uint64_t frame){
  return frame/AQUA_FPS*1000 + (frame%AQUA_FPS*1000+AQUA_FPS-1)/AQUA_FPS;
}
