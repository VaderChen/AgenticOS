#pragma once
#include <stdbool.h>
#include <stdint.h>
bool webview_open(const char *html, const char *script, const char *locale,
                  unsigned w, unsigned h);
void webview_close(void);
void webview_poll(void);
/* 消費協定資料。完整、有變更且已排定 ACK 的畫格傳回 true。 */
bool webview_poll_frame(void);
/* 回收閒置的解碼暫存，並讓桌面在到期時喚醒。 */
unsigned webview_idle_wait(uint64_t now, unsigned wait_ms);
void webview_desktop_ready(void);
void webview_defer_prewarm(bool defer);
int webview_descriptor(void);
short webview_events(void);
bool webview_failed(void);
bool webview_ready(void);
const uint32_t *webview_pixels(unsigned *w, unsigned *h);
void webview_resize(unsigned w, unsigned h);
void webview_tap(unsigned x, unsigned y);
void webview_key(unsigned code, unsigned symbol, bool down);
