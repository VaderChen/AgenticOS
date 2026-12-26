#pragma once
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>

enum { DESKTOP_AWAKE_SLOTS = 8, DESKTOP_REPLY_FOLLOW_SLOTS = 4 };
enum { DESKTOP_OPEN_FDS = 2+DESKTOP_AWAKE_SLOTS+DESKTOP_REPLY_FOLLOW_SLOTS, DESKTOP_PLAN_CONTROL_FRAME = 0x09 };
enum { DESKTOP_REPLY_FOLLOWUP_FRAME = 0x2f };
enum { REPLY_STEER_TEXT_LIMIT = 2048 };
void desktop_open_start(void);
unsigned char desktop_open_file(unsigned char action,const char *path);
void desktop_open_waiters(struct pollfd waiters[DESKTOP_OPEN_FDS]);
unsigned desktop_open_wait(uint64_t now,unsigned wait_ms);
void desktop_open_poll(const struct pollfd waiters[DESKTOP_OPEN_FDS],uint64_t now,bool available);
void desktop_open_plan_result(const char *text);
void desktop_open_question_saved(const char *id);
bool desktop_open_steer_pending(void);
bool desktop_open_reply_start_pending(void);
void desktop_open_steer_saved(const char *ticket);
void desktop_open_schedule_response(unsigned ticket,bool saved);
void desktop_open_awake_clear(void);
