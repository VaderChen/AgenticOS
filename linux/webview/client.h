#pragma once
#include <stdbool.h>
#include <stdint.h>
bool webview_open(const char *html, const char *script, const char *locale,
                  unsigned w, unsigned h);
void webview_close(void);
void webview_poll(void);
void webview_desktop_ready(void);
void webview_defer_prewarm(bool defer);
int webview_descriptor(void);
bool webview_failed(void);
bool webview_ready(void);
const uint32_t *webview_pixels(unsigned *w, unsigned *h);
void webview_resize(unsigned w, unsigned h);
void webview_tap(unsigned x, unsigned y);
void webview_key(unsigned code, unsigned symbol, bool down);
