#pragma once
#include "../ui/collection.h"

void process_view_reset(void);
void process_view_close(void);
bool process_view_begin(void);
bool process_view_append(char *record);
void process_view_end(void);
enum ProcessDetail { PROCESS_DETAIL_ACTIVITY, PROCESS_DETAIL_SOCKETS, PROCESS_DETAIL_GPU };
enum ProcessDetailResult { PROCESS_DETAIL_MISSING, PROCESS_DETAIL_OPENED, PROCESS_DETAIL_GPU_UNAVAILABLE };
enum ProcessDetailResult process_view_open_detail(unsigned pid,uint64_t start,enum ProcessDetail view);
void process_view_clear_detail(void);
void process_view_draw(int x, int right, int h, bool waiting, const char *error,
                       const struct ScrollBarInput *input);
void process_view_tap(int x, int y, int left, int right, int h);
bool process_view_refresh_hit(int x,int y,int right);
struct ScrollBar process_view_bar(int x, int right, int h);
size_t process_view_position(void);
void process_view_scroll_to(size_t position, int width, int h);
bool process_view_back(void);
bool process_view_key(unsigned key, bool reverse, int width, int h);
const char *process_view_copy_text(void);
char *process_view_search_editor(void);
void process_view_find(void);
bool process_view_focus_search(int x, int y, int left, int right);
void process_view_end_search(void);
bool process_view_confirming(void);
bool process_view_menu_open(void);
int process_view_action_fd(void);
bool process_view_action_pending(void);
void process_view_poll_action(void);
int process_view_resources_fd(void);
bool process_view_resources_pending(void);
void process_view_poll_resources(void);
bool process_view_reload_resources(void);
