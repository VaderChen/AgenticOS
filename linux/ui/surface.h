#pragma once
#include "../../kernel/ui.h"
#include "../display/display-cursor.h"
void linux_draw_behind_chat(void);
void linux_surface_draw(int width, int height);
bool linux_surface_tap(int x, int y, int width, int height);
bool desktop_chat_framed(void);
int desktop_chat_preview_fd(void);
bool desktop_chat_preview_pending(void);
struct DockWorkspace desktop_chat_workspace(int width,int height);
int agent_sidebar_width(int width);
void linux_draw_desktop_toolbar(int side,int height);
void linux_desktop_clock_text(const char **time,const char **date);
struct DesktopIndicators { bool wireless,connected; int network,charge,volume; };
struct DesktopIndicators linux_desktop_indicators(void);
void linux_backdrop_panel(int x,int y,int w,int h,int radius,unsigned border,
                          unsigned tint,uint8_t opacity,bool blur);
void linux_backdrop_title(int x,int y,int w,int h,int radius,unsigned border,
                          unsigned tint,uint8_t opacity,bool blur);
bool linux_control_hints_blocked(int x,int y,int w,int h);
struct ControlRect;
unsigned linux_overlay_control_hint(int x,int y,int w,int h,struct ControlRect *target);
void linux_fullscreen_draw(int width,int height);
void linux_fullscreen_tap(int x,int y,int width,int height);
bool linux_surface_key(unsigned key, bool down);
void linux_surface_frame(bool animation_only);
bool linux_surface_busy(void);
enum CursorOutput linux_surface_cursor(const struct DesktopCursor *,bool defer);
void linux_surface_sync(void);
struct DamageRegions;
bool linux_surface_uses_edge_patches(void);
const uint32_t *linux_surface_edge_baseline(void);
void linux_surface_edge_damage(const struct DamageRegions *logical);
void linux_surface_changed(const struct DamageRegions *source, bool animate_orb);
bool linux_surface_activity_frame(void);
bool linux_screen_awake(void);
bool linux_has_power_key(void);
bool linux_set_screen(bool awake);
int linux_brightness(void);
int linux_brightness_status(bool *pending);
/* 手勢預覽只更新背光，完成操作時一併儲存百分比。 */
bool linux_set_brightness(int percent,bool persist);
enum { DEVICE_LEVEL_REQUEST_LIMIT = 14, DEVICE_LEVEL_REPLY_LIMIT = 64 };
size_t linux_device_levels_request(const char *request, char *reply, size_t capacity);
void linux_volume_feedback(void);
void linux_draw_volume_feedback(int width);
unsigned desktop_animation_wait(uint64_t now, unsigned idle_ms);
unsigned linux_ui_refresh_millihertz(void);
uint64_t linux_ui_next_frame(uint64_t current);
uint64_t linux_retention_ms(void);
uint32_t linux_orb_seed(uint32_t fallback);
bool linux_orb_available(bool ribbon);
struct OrbSpec;
void linux_orb_frame(struct OrbSpec *out);
void linux_blit_rgb(int x,int y,int w,int h,const uint32_t *pixels,unsigned sw,unsigned sh);
void linux_image_blit(int x, int y, int w, int h, const uint32_t *pixels,
                      unsigned stride, bool rgba, bool retain);
/* 在同一個影像圖層上繪製不同矩形。first 是來源的第一個像素。 */
void linux_image_blit_region(int x,int y,int w,int h,const uint32_t *pixels,
                             unsigned count,unsigned first,unsigned stride,bool retain);
void linux_image_blit_clipped(int x,int y,int w,int h,const uint32_t *pixels,unsigned sw,unsigned sh,
                              int left,int top,int width_px,int height_px,bool retain);
void linux_image_blit_scaled(int x,int y,int w,int h,const uint32_t *pixels,unsigned sw,unsigned sh);
struct RgbaSprite;
bool linux_draw_rgba_sprite(int x,int y,unsigned w,unsigned h,const uint8_t *pixels,
                            unsigned sw,unsigned sh,struct RgbaSprite **cache);
bool linux_image_blit_dma(int x,int y,int w,int h,unsigned sw,unsigned sh);
bool linux_refresh_dma_layer(unsigned pixels);
bool linux_layer_dma(void);
bool linux_layer_dma_needs_pixels(void);
bool linux_upload_video_effects(void);
struct DamageRegions linux_dma_frame_regions(void);
void linux_video_preview_drawn(void);
void linux_video_effect_counts(unsigned *glass,unsigned *previews);
/* 圖層像素唯讀期間沿用版本，由呼叫端在換圖時清除。 */
void linux_image_keep_revision(const uint32_t *pixels,uint64_t *revision);
void linux_image_detach(const uint32_t *pixels);
void linux_draw_browser_frame(int w, int h, const uint32_t *pixels, unsigned sw, unsigned sh);
/* 後畫的系統浮層可能覆蓋或借用可局部重畫的底色。 */
void linux_protect_retained_regions(void);
void linux_protect_retained_rect(int x,int y,int w,int h);
/* 矩形內的繪圖回呼必須完整覆蓋底色，且僅在原視窗還在最上層時重用。 */
typedef void (*LinuxRegionPaint)(int x,int y,int w,int h);
void linux_retain_opaque_region(int x,int y,int w,int h,LinuxRegionPaint paint);
bool linux_refresh_opaque_region(LinuxRegionPaint paint);
/* 座標相對於已保留區域。重畫範圍須包含游標的舊位置和新位置。 */
bool linux_refresh_opaque_rows_caret(LinuxRegionPaint paint,int first,int end);
bool linux_refresh_browser_frame(const uint32_t *pixels, unsigned sw, unsigned sh,
                                 const struct DamageRegions *changed);
/* 同一個非零版本表示圖層內容未變。沒有圖層時回傳版本零。 */
const uint32_t *linux_layer_info(unsigned *pixels, unsigned *rgba, uint64_t *revision);
struct LayerUpdate;
struct LayerPatch;
bool linux_refresh_image_patches(const uint32_t *previous,const uint32_t *pixels,unsigned count,
                                 unsigned first,unsigned length,const struct LayerPatch *patches,unsigned n);
struct LayerUpdate linux_layer_update(void);
/* 只在既有桌面仍能以同一組圖層索引呈現時，排入一次合成。 */
bool linux_refresh_image_layer(const uint32_t *previous, const uint32_t *pixels, unsigned count);
bool linux_refresh_image_layer_range(const uint32_t *previous, const uint32_t *pixels, unsigned count,
                                     unsigned first, unsigned length);
void linux_track_wallpaper_samples(const uint32_t *pixels);
bool linux_refresh_wallpaper_frame(const uint32_t *previous,const uint32_t *incoming,
                                   unsigned count,unsigned first,unsigned length,bool patch);
uint32_t linux_display_pixel(unsigned x,unsigned y);
void desktop_release_pointer(void);
void linux_pointer(int x, int y, bool down, bool show_cursor);
void linux_pointer_middle(void);
void linux_pointer_context(void);
enum { LINUX_WHEEL_LINES = 3, LINUX_WHEEL_STEPS_MAX = 16 };
void linux_pointer_wheel(int lines);
bool linux_remote_pointer_drag(int x,int y,bool down);
bool linux_dock_drag_press(int x,int y,int width,int height);
void desktop_invalidate(void);
void linux_desktop_relayout(void);
enum StatusParts {
  STATUS_CLOCK = 1u << 0, STATUS_NETWORK = 1u << 1, STATUS_VOLUME = 1u << 2,
  STATUS_BATTERY = 1u << 3, STATUS_ALL = 1u << 4, STATUS_KEYBOARD = 1u << 5,
  STATUS_PLAN = 1u << 6
};
void desktop_status_invalidate(unsigned parts);
void linux_activity(int x, int y, unsigned tint);
bool desktop_waiting(const char *operations);
char *desktop_editor(void);
const char *desktop_conversation_draft(void);
void desktop_workbench_draw_input(int x,int y,int right,bool focused);
void desktop_workbench_send(void);
const char *desktop_quote_target(void);
bool desktop_pending_reply_search(void);
bool desktop_parked_reply_search(void);
bool desktop_archived_conversation_search(void);
bool desktop_quote_excerpt(const char *target,const char *title,size_t message,const char *snippet);
bool desktop_reply_busy(void);
bool desktop_reply_can_stop(void);
bool desktop_reply_is_stopping(void);
bool desktop_request_reply_stop(void);
bool desktop_reply_stop_run(const char *run);
unsigned char desktop_reply_steer_run(const char *run,const char *text,unsigned ticket);
size_t desktop_reply_live_status(char *out,size_t capacity,bool detailed);
bool desktop_reply_selection(char *out,size_t capacity);
void linux_usage_resync(void);
const char *linux_usage_model(void);
void linux_usage_model_frame(const char *model);
void linux_open_conversation_search(void);
void linux_open_pending_reply_search(void);
void linux_open_settings_search(void);
enum KeyboardPage {
  KEYBOARD_INPUT, KEYBOARD_REPEAT, KEYBOARD_SLOW, KEYBOARD_BOUNCE,
  KEYBOARD_STICKY, KEYBOARD_SHORTCUTS, KEYBOARD_PAGE_COUNT
};
bool linux_open_keyboard(enum KeyboardPage page);
bool linux_open_shortcuts(void);
char *linux_keyboard_editor(void);
bool linux_open_recent_files(void);
bool linux_open_display_idle(void);
bool linux_open_keep_awake(void);
bool linux_open_display_colors(void);
bool linux_open_display_magnifier(void);
bool linux_open_display_motion(void);
bool linux_open_display_text(void);
bool linux_open_night_light(void);
bool desktop_conversation_search_allowed(void);
struct ChatMessageTarget {
  size_t message;
  unsigned revision;
  char thread[24];
  bool has_trace;
  bool editable_prompt;
};
bool desktop_chat_message_at(int x,int y,struct ChatMessageTarget *target);
bool desktop_chat_message_available(const struct ChatMessageTarget *target,bool trace);
void desktop_chat_fork(const struct ChatMessageTarget *target,bool edit_prompt);
void desktop_chat_copy_reference(const struct ChatMessageTarget *target);
char *thread_options_editor(void);
void thread_options_draw(int width, int height);
void thread_options_tap(int x,int y,int width);
bool thread_options_key(unsigned key,bool down,bool reverse);
bool thread_options_field_hit(int x,int y,int width);
void thread_options_accept(void);
void thread_options_close(void);
bool linux_thread_menu(int x,int y,int w,int h);
/* 對話工具列與既有右鍵選單共用捲動、鍵盤導覽與螢幕邊界處理。 */
enum { CHAT_CHOICE_LIMIT = 20 };
struct ChatChoices {
    unsigned title, headings, checked;
    int count, selected;
    bool above;
    char labels[CHAT_CHOICE_LIMIT][96];
    void (*choose)(int row);
};
void linux_chat_choices(const struct ChatChoices *choices,int x,int y,int w,int h);
void linux_close_chat_choices(void);
bool thread_menu_quick(void);
int thread_menu_count(void);
unsigned thread_menu_caption(int row);
unsigned thread_menu_icon(int row);
bool thread_menu_available(void);
void thread_menu_activate(int row);
bool desktop_edit_hit(int x, int y);
const char *desktop_chat_selection(void);
const char *linux_system_value(const char *command, char *output);

enum { LINUX_STATUS_HEIGHT = 28 };
unsigned linux_desktop_bar_height(void);
void linux_status_draw(int width,unsigned parts);
void linux_status_background(int left,int right,unsigned rgb,uint8_t alpha);
void linux_status_poll(void);
void linux_wifi_open(void);
void linux_wifi_close(void);
void linux_open_network_diagnostics(void);
const char *linux_connected_wifi_name(const char *interface);
void linux_status_tap(int x, int width);
void linux_network_context(int x,int width,int height);
void linux_locked_status_tap(int x, int width);
bool linux_context_menu(int x, int y, int width, int height);
bool linux_context_menu_active(void);
void linux_context_dismiss(void);
char *desktop_clipboard_editor(void);
bool linux_keyboard_text_focused(void);
void linux_host_clipboard_paste(const char *text);
char *linux_network_name_editor(void);
void desktop_clipboard_paste(const char *text);
bool desktop_chat_can_paste_file(void);
bool desktop_chat_paste_file(void);
void desktop_wrap_input(int x, int y, int right, const char *text, int top, int bottom, bool focused);
int linux_edit_target(void);
bool linux_window_motion(int x, int y, bool down, int width, int height);
void linux_window_scroll_hover(int x, int y);
void linux_window_scroll(int x, int y, int lines);
void desktop_home_scroll(int x, int y, int lines);
void linux_reset_input_modifiers(void);
void linux_cancel_slow_keys(void);
void linux_clear_key_releases(void);
enum StickyKeysState { STICKY_KEYS_NONE, STICKY_KEYS_WAITING, STICKY_KEYS_LOCKED };
enum StickyKeysState linux_sticky_keys_state(void);
void linux_reset_sticky_keys(void);
void linux_viewport(int offset_x, int offset_y, int clip_x, int clip_y,
                    int clip_w, int clip_h);
void linux_image_add_occlusion(int left, int top, int right, int bottom);
void linux_image_occlusion(int left, int top, int right, int bottom);

bool desktop_recording(void);
unsigned desktop_input_count(void), desktop_input_option(void);
const char *desktop_input_name(unsigned index);
const char *desktop_input_id(unsigned index);
void desktop_select_input(unsigned index);
bool desktop_input_composing(void), desktop_commit_input(void), desktop_zhuyin_keyboard(void);
void desktop_discard_input(void);
const char *desktop_keyboard_method(unsigned index);
unsigned desktop_keyboard_candidates(void);
unsigned desktop_candidate_index(void);
void desktop_keyboard_candidate(unsigned index,char *buf,size_t cap);
void desktop_choose_candidate(unsigned index);
bool desktop_more_candidates(void);
bool desktop_candidate_paged(void);
const char *desktop_kana_target(void);
void desktop_toggle_kana(void);
void desktop_page_candidates(bool previous);
void desktop_cancel_candidate(void);
void desktop_input_preview(char *buf, size_t cap);
unsigned desktop_key_legend(char key);
void desktop_cancel_input_shift(void), desktop_reset_input_keys(void);
unsigned desktop_locale(void), desktop_voice_locale(void);
const char *desktop_locale_tag(unsigned index);
bool desktop_voice_follows_system(void);
void desktop_set_language(unsigned index), desktop_set_voice(unsigned index);
enum { LANGUAGE_SETTINGS_REPLY_LIMIT = 256 };
size_t linux_language_settings_line(char *reply, size_t capacity);
const char *desktop_account_label(void);
const char *desktop_provider_name(void);
const char *linux_status_wifi_name(void);
void linux_usage_frame(const char *text);
enum { PROMPT_USAGE_FRAME = 0x0b };
void linux_prompt_usage_frame(const char *text);
struct PromptUsage {
  unsigned rounds, reported, cache_reported;
  unsigned long long input, cache_input, cached;
  unsigned output_reported, reasoning_reported;
  unsigned long long output, reasoning_base, reasoning;
  bool valid;
};
bool linux_prompt_output_read(const char *fields,struct PromptUsage *out);
bool linux_prompt_usage_read(const char *fields,struct PromptUsage *out);
void linux_prompt_usage_rows(const struct PromptUsage *reading,int y,int right,unsigned unavailable);
void linux_speech_rate_frame(const char *text);
void linux_vault_frame(const char *text);
void linux_relative_pointer(int dx, int dy, bool down);
bool linux_pointer_pressed(void);

const char *desktop_widget_latest_reply(void);
char *desktop_followup_editor(void);
void desktop_followup_close(void);
void desktop_followup_draw(int w,int h);
void desktop_followup_tap(int x,int y,int w,int h);
bool desktop_followup_key(unsigned key,bool down,bool modified,bool save);
bool desktop_share_text(int x,int y,const char *text,bool drop);
bool desktop_share_attach(int x,int y,const char *path,bool drop);
void linux_share_cancel(void);
