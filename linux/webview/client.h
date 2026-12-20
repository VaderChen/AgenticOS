#pragma once
#include <stdbool.h>
#include <stdint.h>
bool webview_open(const char *html, const char *script, const char *locale,
                  unsigned w, unsigned h);
void webview_close(void);
void webview_poll(void);
/* 消費協定資料。完整且有變更的畫格傳回 true，隱藏時延後 ACK。 */
bool webview_poll_frame(void);
void webview_set_visible(bool visible);
/* 回收閒置的解碼暫存，並讓桌面在到期時喚醒。 */
unsigned webview_idle_wait(uint64_t now, unsigned wait_ms);
void webview_desktop_ready(void);
void webview_set_reduced_motion(bool reduced);
/* 新工作階段優先使用桌面選定的 GPU。 */
void webview_set_render_node(const char *node);
void webview_set_theme(unsigned preset);
void webview_defer_prewarm(bool defer);
int webview_descriptor(void);
short webview_events(void);
bool webview_failed(void);
bool webview_ready(void);
void webview_extent(unsigned w,unsigned h,unsigned *fw,unsigned *fh);
/* 背景輪詢及解除圖層引用時不展開壓縮畫布。 */
const uint32_t *webview_peek_pixels(unsigned *w, unsigned *h);
const uint32_t *webview_pixels(unsigned *w, unsigned *h);
struct DmaFrame;
void webview_set_dma_import(bool (*import)(const struct DmaFrame *,int));
bool webview_dma_extent(unsigned *w,unsigned *h);
void webview_fallback_dma(void);
struct WebPixelSpan;
/* 上一張有效增量畫格可能修改的連續像素範圍，長度為零表示需比較整幀。 */
struct WebPixelSpan webview_frame_damage(void);
struct LayerPatch;
unsigned webview_frame_patches(struct LayerPatch *patches,unsigned capacity);
void webview_resize(unsigned w, unsigned h);
void webview_resize_after_frame(unsigned w, unsigned h);
bool webview_drop_text(unsigned x,unsigned y,const char *text,bool drop);
void webview_tap(unsigned x, unsigned y);
bool webview_secondary_tap(unsigned x, unsigned y);
void webview_hover(int x,int y);
void webview_key(unsigned code, unsigned symbol, bool down);
const char *webview_game_request(void);
void webview_game_reply(const char *reply);
bool webview_editor_supported(void);
char *webview_editor_request(unsigned *id);
void webview_editor_reply(unsigned id,const char *reply);
void webview_editor_check_close(void);
bool webview_slide_action(const char *action);
bool webview_editor_notify_open(void);
void webview_editor_pointer(unsigned kind,unsigned x,unsigned y);

void webview_bind(unsigned slot);

/* 累計值保留到桌面程序結束，連線數與緩衝區則按查詢當下加總。 */
struct WebviewStats {
  uint64_t attached, visible, dma_active, buffers;
  uint64_t imports, rejected, raw, rle, delta, unchanged, bytes;
  uint64_t canvas_bytes, row_frames, row_bytes;
  uint64_t hidden_canvas, reclaimed;
};
struct WebviewStats webview_stats(void);
