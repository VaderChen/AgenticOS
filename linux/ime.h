#pragma once

#include <stdbool.h>
#include <stddef.h>

enum InputMethod { IME_ABC, IME_CANGJIE, IME_ZHUYIN, IME_JAPANESE, IME_KOREAN, IME_SMART_ZHUYIN };
enum { IME_CODE_MAX = 48, IME_CANDIDATE_BYTES = 3 * IME_CODE_MAX + 1 };

unsigned zhuyin_symbol(char key);
unsigned zhuyin_tone(char key);
unsigned zhuyin_candidates(const char *keys, unsigned *out, unsigned capacity);
// 游標與選字記錄依按鍵位置保存，byte 是對應組字預覽的 UTF-8 位移。
struct ZhuyinEdit {
  unsigned cursor;
  unsigned locked[IME_CODE_MAX+1];
  size_t byte[IME_CODE_MAX+1];
};
void zhuyin_render(const char *keys, char *out, size_t capacity, bool finalize, struct ZhuyinEdit *edit);
void zhuyin_sentence(const char *keys, char *out, size_t capacity, bool finalize);
void japanese_reading(const char *keys, char *out, size_t capacity, int katakana);
void korean_reading(const char *keys, char *out, size_t capacity);
void ime_reading_map(unsigned method,const char *keys,char *out,size_t cap,int katakana,size_t *offsets);
