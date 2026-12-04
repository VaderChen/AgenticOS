#pragma once

#include <stdbool.h>
#include <stddef.h>

enum InputMethod { IME_ABC, IME_CANGJIE, IME_ZHUYIN, IME_JAPANESE, IME_KOREAN, IME_SMART_ZHUYIN };
enum { IME_CODE_MAX = 48, IME_CANDIDATE_BYTES = 3 * IME_CODE_MAX + 1 };

unsigned zhuyin_symbol(char key);
unsigned zhuyin_tone(char key);
unsigned zhuyin_candidates(const char *keys, unsigned *out, unsigned capacity);
void zhuyin_sentence(const char *keys, char *out, size_t capacity, bool finalize);
void japanese_reading(const char *keys, char *out, size_t capacity, int katakana);
void korean_reading(const char *keys, char *out, size_t capacity);
