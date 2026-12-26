#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool text_editor_open(const char *path);
bool text_editor_open_at(const char *path,const char *location);
bool text_editor_open_version(const char *path,unsigned line,const char *version);
size_t text_editor_position_reply(char *out,size_t capacity,unsigned protocol);
size_t text_editor_position(char *out,size_t capacity);
size_t text_editor_line_request(const char *request,char *out,size_t capacity);
#define TEXT_EDITOR_POSITION_REPLY 8448
enum TextMatchOption { TEXT_MATCH_CASE = 1u, TEXT_MATCH_REGEX = 2u, TEXT_MATCH_WORD = 4u };
static inline void text_match_args(char **args,unsigned options) {
  if (options & TEXT_MATCH_CASE) *args++ = "--case-sensitive";
  if (options & TEXT_MATCH_REGEX) *args++ = "--regex";
  if (options & TEXT_MATCH_WORD) *args++ = "--whole-word";
  *args = NULL;
}
void text_editor_open_match(const char *path,const char *query,unsigned options);
void text_editor_prepare_background(void);
void text_editor_show(void);
bool text_editor_close(void);
bool text_editor_editing(void);
bool text_editor_find_focused(void);
void text_editor_insert(const char *text);
void text_editor_delete(bool backward);
bool text_editor_share_selection(char *out,size_t capacity);
bool text_editor_receive_text(const char *text,bool drop);
bool text_editor_has_selection(void);
void text_editor_copy(bool cut);
void text_editor_move_lines(bool downward,bool duplicate);
bool text_editor_key(unsigned key,bool down,bool shift,bool shortcut);
void text_editor_tap(int x,int y,int w,int h,bool extend);
bool text_editor_pointer_field(int x,int y,int w,int h);
bool text_editor_context_field(int x,int y,int w,int h);
void text_editor_draw(int w,int h);
void text_editor_scroll(int lines,int h);
bool text_editor_motion(int x,int y,int w,int h,bool down);
void text_editor_hover(int x,int y,int w,int h);
void text_editor_tick(uint64_t now);
int text_editor_fd(void);
short text_editor_events(void);
bool text_editor_pending(void);
void text_editor_poll(void);
const char *text_editor_share_source(void);
