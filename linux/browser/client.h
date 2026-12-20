#pragma once
#include <stdbool.h>
#include <stdint.h>
enum { BROWSER_URL_LIMIT = 4095, APP_STREAMING_FRAME = 0x2e };
#define NETFLIX_APP_ID "media.netflix"
void browser_open(void),browser_close(void),browser_poll(void),browser_draw(int w,int h);
unsigned browser_idle_wait(uint64_t now, unsigned wait);
#define SPOTIFY_APP_ID "media.spotify"
enum BrowserService { BROWSER_NORMAL, BROWSER_NETFLIX, BROWSER_SPOTIFY };
enum BrowserService browser_service(void);
const char *browser_streaming_id(void);
bool browser_streaming(void);
unsigned char browser_open_streaming(enum BrowserService service);
void browser_press(int x,int y,int w,int h);
bool browser_key(unsigned key,bool down);
void browser_release_sticky_modifier(unsigned key);
enum BrowserAction { BROWSER_DOWNLOADS, BROWSER_UPLOAD, BROWSER_IMAGE, BROWSER_COPY, BROWSER_PASTE, BROWSER_ACTIONS };
unsigned browser_action_caption(enum BrowserAction action);
bool browser_action_can(enum BrowserAction action);
void browser_action_run(enum BrowserAction action);
void browser_pointer_hover(int x,int y,int w,int h);
bool browser_pointer_drag(int x,int y,int w,int h,bool down);
bool browser_pointer_middle(int x,int y,int w,int h);
bool browser_pointer_context(int x,int y,int w,int h);
void browser_pointer_scroll(int x,int y,int w,int h,int lines);
void browser_pointer_cancel(void);
void browser_clipboard_shortcut(bool paste,bool ctrl);
void browser_enter(void);
void browser_screen_changed(bool awake);
int browser_update_fd(void);
/* 傳回 xdg-open 狀態。成功代表桌面已收下開啟要求。 */
unsigned char browser_open_url(const char *url);
/* 僅提供工作階段狀態，排除分頁內容及網址。 */
struct BrowserBuffers { uint64_t frame,previous,scratch,hidden_canvas,reclaimed; };
struct BrowserBuffers browser_buffers(void);
enum { BROWSER_PERF_BYTES = 2 + 8 * 8, BROWSER_PERF_V2_BYTES = 2 + 11 * 8,
       BROWSER_PERF_V3_BYTES = 2 + 13 * 8 };
unsigned browser_performance(unsigned char *payload,unsigned version);
void browser_status(unsigned char payload[9]);
