#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define MONITOR_CLI_PATH "/usr/local/bin/agenticos-monitor"
pid_t monitor_start_cli(char *const args[], int *output);
pid_t desktop_start_helper(const char *path, char *const args[], int *output, bool merge_errors);
pid_t desktop_start_office_read(char *const args[],int *output,int cache);
pid_t desktop_start_reply_follower(char *const args[],int channel);
pid_t desktop_start_wallpaper_nvdec(char *const args[],int *output);
pid_t desktop_set_power_profile(const char *source,const char *mode,int *output);
pid_t desktop_set_audio_device(const char *direction,const char *id,int *output);
pid_t desktop_start_file_input(const char *path,char *const args[],int input,int *output);
pid_t desktop_unmount_volume(const char *id, const char *path, int *output);
pid_t desktop_list_volumes(int *output, bool external);
pid_t desktop_mount_volume(const char *path, const char *token, bool read_only, int *output);

void monitor_open(void);
void monitor_open_processes(void);
void monitor_open_battery(void);
void monitor_open_local_accounts(void);
bool monitor_open_process_gpu(unsigned pid,uint64_t start);
unsigned monitor_battery_status_label(const char *status);
void monitor_close(void);
void monitor_session_locked(void);
int monitor_fd(void);
void monitor_poll(void);
bool monitor_export_log(bool down);
int monitor_log_export_fd(void);
void monitor_poll_log_export(void);
bool monitor_service_action_pending(void);
void monitor_poll_service_action(void);
bool monitor_health_reap_pending(void);
void monitor_poll_health_reap(void);
bool monitor_local_snapshot(char *output, size_t capacity);
void monitor_draw(int w, int h);
bool monitor_tap(int x, int y, int w, int h);
bool monitor_key(unsigned key, bool down, bool reverse, int w, int h);
void monitor_scroll(int x, int y, int w, int h, int lines);
void monitor_scroll_hover(int x, int y, int w, int h);
bool monitor_scroll_motion(int y, bool down, bool focused, int w, int h);
void monitor_scroll_tick(uint64_t now);
bool monitor_editing(void);
char *monitor_search_editor(void);
void monitor_find(void);
void monitor_end_search(void);
void monitor_accept_search(void);
bool monitor_focus_input(int x, int y, int width);
const char *monitor_copy_text(void);
void monitor_format_bytes(char *out,size_t capacity,uint64_t bytes);
bool monitor_next(void);
void monitor_character(char ch);
const char *monitor_caption(void);
