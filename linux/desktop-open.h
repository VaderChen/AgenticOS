#pragma once
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>

enum { DESKTOP_OPEN_FDS = 2, DESKTOP_PLAN_CONTROL_FRAME = 0x09 };
void desktop_open_start(void);
unsigned char desktop_open_file(unsigned char action,const char *path);
void desktop_open_waiters(struct pollfd waiters[DESKTOP_OPEN_FDS]);
unsigned desktop_open_wait(uint64_t now,unsigned wait_ms);
void desktop_open_poll(const struct pollfd waiters[DESKTOP_OPEN_FDS],uint64_t now,bool available);
void desktop_open_plan_result(const char *text);
void desktop_open_question_saved(const char *id);
