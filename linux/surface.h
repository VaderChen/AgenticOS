#pragma once
#include "../kernel/ui.h"
void linux_surface_draw(int width, int height);
bool linux_surface_tap(int x, int y, int width, int height);
void linux_draw_desktop_toolbar(void);
bool linux_control_hints_blocked(int x,int y,int w,int h);
void linux_fullscreen_draw(int width,int height);
void linux_fullscreen_tap(int x,int y,int width,int height);
bool linux_surface_key(unsigned key, bool down);
void linux_surface_frame(bool animation_only);
void linux_surface_sync(void);
struct DamageRegions;
const uint32_t *linux_surface_edge_baseline(void);
void linux_surface_edge_damage(const struct DamageRegions *logical);
void linux_surface_changed(const struct DamageRegions *source);
bool linux_surface_activity_frame(void);
bool linux_screen_awake(void);
bool linux_has_power_key(void);
bool linux_set_screen(bool awake);
int linux_brightness(void);
/* 背光接受最新的百分比要求，熄屏前會等待驅動完成。 */
bool linux_set_brightness(int percent);
void linux_volume_feedback(void);
void linux_draw_volume_feedback(int width);
unsigned desktop_animation_wait(uint64_t now, unsigned idle_ms);
uint64_t linux_retention_ms(void);
uint32_t linux_orb_seed(uint32_t fallback);
bool linux_orb_available(bool ribbon);
struct OrbSpec;
void linux_orb_frame(struct OrbSpec *out);
void linux_blit_rgb(int x,int y,int w,int h,const uint32_t *pixels,unsigned sw,unsigned sh);
void linux_image_blit(int x, int y, int w, int h, const unsigned *pixels,
                      unsigned stride, bool rgba);
void linux_image_blit_scaled(int x,int y,int w,int h,const uint32_t *pixels,unsigned sw,unsigned sh);
void linux_image_detach(const uint32_t *pixels);
void linux_draw_browser_frame(int w, int h, const uint32_t *pixels, unsigned sw, unsigned sh);
/* 後畫的系統浮層可能覆蓋或借用可局部重畫的底色。 */
void linux_protect_retained_regions(void);
void linux_protect_retained_rect(int x,int y,int w,int h);
/* 矩形內的繪圖回呼必須完整覆蓋底色，且僅在原視窗還在最上層時重用。 */
typedef void (*LinuxRegionPaint)(int x,int y,int w,int h);
void linux_retain_opaque_region(int x,int y,int w,int h,LinuxRegionPaint paint);
bool linux_refresh_opaque_region(LinuxRegionPaint paint);
bool linux_refresh_browser_frame(const uint32_t *pixels, unsigned sw, unsigned sh,
                                 const struct DamageRegions *changed);
/* 同一個非零版本表示圖層內容未變。沒有圖層時回傳版本零。 */
const uint32_t *linux_layer_info(unsigned *pixels, unsigned *rgba, uint64_t *revision);
/* 只在既有桌面仍能以同一組圖層索引呈現時，排入一次合成。 */
bool linux_refresh_image_layer(const uint32_t *previous, const uint32_t *pixels, unsigned count);
uint32_t linux_display_pixel(unsigned x,unsigned y);
void desktop_release_pointer(void);
void linux_pointer(int x, int y, bool down, bool show_cursor);
void linux_pointer_context(void);
enum { LINUX_WHEEL_LINES = 3, LINUX_WHEEL_STEPS_MAX = 16 };
void linux_pointer_wheel(int lines);
bool linux_browser_drag(int x,int y,bool down);
void desktop_invalidate(void);
void linux_activity(int x, int y, unsigned tint);
bool desktop_waiting(const char *operations);
char *desktop_editor(void);
const char *desktop_conversation_draft(void);
void linux_usage_resync(void);
void linux_open_conversation_search(void);
bool desktop_conversation_search_allowed(void);
char *thread_options_editor(void);
void thread_options_draw(int width, int height);
void thread_options_tap(int x,int y,int width);
bool thread_options_key(unsigned key,bool down,bool reverse);
bool thread_options_field_hit(int x,int y,int width);
void thread_options_accept(void);
void thread_options_close(void);
bool desktop_edit_hit(int x, int y);
const char *linux_system_value(const char *command, char *output);

enum { LINUX_STATUS_HEIGHT = 28 };
unsigned linux_desktop_bar_height(void);
void linux_status_draw(int width);
void linux_status_background(unsigned rgb, uint8_t alpha);
void linux_status_poll(void);
void linux_wifi_open(void);
void linux_wifi_close(void);
void linux_status_tap(int x, int width);
void linux_locked_status_tap(int x, int width);
bool linux_context_menu(int x, int y, int width, int height);
bool linux_context_menu_active(void);
char *desktop_clipboard_editor(void);
char *linux_network_name_editor(void);
void desktop_clipboard_paste(const char *text);
void desktop_wrap_input(int x, int y, int right, const char *text, int top, int bottom, bool focused);
int linux_edit_target(void);
bool linux_window_motion(int x, int y, bool down, int width, int height);
void linux_window_scroll_hover(int x, int y);
void linux_window_scroll(int x, int y, int lines);
void desktop_home_scroll(int x, int y, int lines);
void linux_reset_input_modifiers(void);
void linux_viewport(int offset_x, int offset_y, int clip_x, int clip_y,
                    int clip_w, int clip_h);
void linux_image_occlusion(int left, int top, int right, int bottom);

bool desktop_recording(void);
unsigned desktop_input_count(void), desktop_input_option(void);
const char *desktop_input_name(unsigned index);
void desktop_select_input(unsigned index);
bool desktop_commit_input(void), desktop_zhuyin_keyboard(void);
void desktop_discard_input(void);
void desktop_input_preview(char *buf, size_t cap);
unsigned desktop_key_legend(char key);
void desktop_cancel_input_shift(void), desktop_reset_input_keys(void);
unsigned desktop_locale(void), desktop_voice_locale(void);
bool desktop_voice_follows_system(void);
void desktop_set_language(unsigned index), desktop_set_voice(unsigned index);
const char *desktop_account_label(void);
void linux_usage_frame(const char *text);
void linux_speech_rate_frame(const char *text);
void linux_vault_frame(const char *text);
void linux_relative_pointer(int dx, int dy, bool down);
