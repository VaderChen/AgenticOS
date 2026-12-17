#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void power_panel_open(void);
void power_panel_draw(int width);
void power_wait_draw(int width);
void power_panel_tap(int x, int y, int width);
void power_panel_key(unsigned key, bool down);
void power_restart(void);
bool power_waiting(void);
bool power_needs_frame(void);
void power_frame_presented(void);
unsigned power_idle_wait(unsigned wait_ms);
void power_poll(void);

void screen_guard_restore(void);
bool screen_local_account(char *out,size_t capacity,bool *administrator);
bool screen_guard_active(void);
bool screen_guard_authorizing(void);
enum ScreenLockResult { SCREEN_LOCK_OK, SCREEN_LOCK_NEEDS_ACCOUNT, SCREEN_LOCK_FAILED };
enum ScreenLockResult screen_lock_session(void);
bool screen_guard_authorize(unsigned action, const char *target, void (*run)(void));
/* 僅供原生工具使用。成功建立後，結束時一律回報一次，不傳出密碼。 */
bool screen_guard_request(unsigned action,const char *target,void *context,
                          void (*finish)(void *,bool));
void screen_guard_cancel_request(void *context);
void screen_guard_poll(uint64_t now);
void screen_guard_draw(int width, int height);
void screen_guard_tap(int x, int y, int width, int height);
void screen_guard_key(unsigned key, bool down);
