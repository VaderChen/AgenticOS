#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
  REPLY_QUESTION_FRAME = 0x08, REPLY_QUESTION_ID_BYTES = 24,
  REPLY_QUESTION_STATUS_BYTES = 1100, REPLY_QUESTION_REQUEST_LIMIT = 2800,
};
enum ReplyQuestionPhase { REPLY_QUESTION_NONE, REPLY_QUESTION_WAITING, REPLY_QUESTION_SUBMITTING };
enum ReplyQuestionPhase reply_question_phase(void);
uint64_t reply_question_wait_ms(uint64_t now);
bool reply_question_can_reveal(void);
bool reply_question_reveal(void);
size_t reply_question_status(char *output, size_t size);
unsigned char reply_question_cli_answer(const char *message,char id[REPLY_QUESTION_ID_BYTES]);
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
