#pragma once
#include <stdbool.h>
#include <stdint.h>

void calculator_draw(int width,int height);
void calculator_tap(int x,int y,int width,int height);
bool calculator_input_hit(int x,int y,int width);
bool calculator_key(unsigned key,bool down,bool shift);
void calculator_character(char c);
void calculator_submit(void);
void calculator_close(void);
void calculator_paste(const char *text);
const char *calculator_copy_text(void);
void calculator_tick(uint64_t now);
unsigned calculator_wait(unsigned idle_ms);
