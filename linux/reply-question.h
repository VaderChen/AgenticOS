#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { REPLY_QUESTION_FRAME = 0x08 };
void reply_question_frame(const char *message);
void reply_question_reset(void);
void reply_question_close(void);
void reply_question_draw(int w, int h);
void reply_question_tap(int x, int y, int w, int h);
bool reply_question_input_hit(int x, int y, int w, int h);
char *reply_question_editor(void);
void reply_question_submit(void);
bool reply_question_key(unsigned key, bool down, int w, int h);
void reply_question_scroll(int lines, int w, int h);
void reply_question_hover(int x, int y, int w, int h);
bool reply_question_motion(int y, bool down, int w, int h);
void reply_question_tick(uint64_t now);
