#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
enum { APP_MEDIA_FRAME = 'Y' };
#define MEDIA_APP_ID "media.player"
void media_view_open(void);
size_t media_tracks_snapshot(unsigned char *out,size_t capacity,bool subtitles);
unsigned char media_playback_volume(unsigned code,unsigned char *level);
unsigned char media_playback_speed(void);
unsigned char media_playback_request(const char *op,size_t length,unsigned char id[8]);
bool media_playback_observe(const char id[8],unsigned char out[2]);
void media_playback_snapshot(unsigned char out[12]);
size_t media_queue_snapshot(unsigned char *out,size_t capacity);
unsigned char media_queue_repeat(void);
unsigned char media_queue_set_modes(char shuffle,char repeat,unsigned char state[2]);
void media_visual_snapshot(unsigned char out[3]);
size_t media_shuffle_snapshot(unsigned char *out,size_t capacity);
unsigned char media_queue_control(const char *op,size_t length);
void media_host_command(const char *command);
void media_host_present(bool visible,int width,int height,int bar);
bool media_host_streaming(void);
bool media_host_spotify(void);
struct MediaAudioInfo { unsigned route, channels, rate; };
bool media_audio_visible(void);
struct MediaAudioInfo media_audio_info(void);
bool media_view_can_open(void);
bool media_view_available(void);
bool media_view_can_install(void);
bool media_view_open_file(const char *path);
void media_view_close(void);
int media_view_fd(void);
short media_view_events(void);
bool media_view_reap_pending(void);
unsigned media_view_idle_wait(uint64_t now, unsigned wait_ms);
void media_view_poll(void);
void media_view_draw(int w,int h);
void media_view_tap(int x,int y,int w,int h);
bool media_view_toggle_fullscreen(void);
void media_view_fullscreen_reveal(void);
bool media_view_fullscreen_controls(uint64_t now);
void media_view_scroll(int x,int y,int w,int h,int lines);
void media_view_hover(int x,int y,int w,int h);
bool media_view_motion(int y,bool down,int w,int h);
void media_view_tick(uint64_t now);
bool media_view_keep_screen_awake(void);
bool media_view_key(unsigned key,bool down,bool control);
char *media_view_editor(void);
bool media_view_time_field(void);
bool media_view_focus_input(int x,int y,int w);
bool media_view_submit(void);

struct MediaWidget { const char *name; unsigned position, duration; bool paused, next, retry; };
struct MediaWidget media_widget_state(void);
void media_widget_action(bool advance);
const char *media_share_source(void);
bool media_share_receive(const char *const *paths,size_t count,bool drop);
