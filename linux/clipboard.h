#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { CLIPBOARD_CAPACITY = 16385, CLIPBOARD_HISTORY_LIMIT = 20, CLIPBOARD_PATH_CAPACITY = 4096,
       CLIPBOARD_IMAGE_LIMIT = 4*1024*1024-2048, CLIPBOARD_BITMAP_LIMIT = 32*1024*1024 };
struct Picked { char **names; int count, capacity; };
struct ClipboardFiles {
  struct Picked group;
  char path[CLIPBOARD_PATH_CAPACITY], label[768];
  uint64_t revision;
  bool cut;
  char *attachment;
  size_t attachment_size;
};
extern struct ClipboardFiles clipboard_files;
void clipboard_begin_files(void);
void clipboard_share_snapshot(const char *ticket);
void clipboard_clear_files(void);
bool clipboard_take_image(char *encoded,size_t bytes);
const char *clipboard_image(size_t *bytes);
bool clipboard_guest_available(void);
bool clipboard_host_has_image(void);
size_t clipboard_png_size(void);
bool clipboard_write_png(int fd);
uint8_t *clipboard_read_png(size_t *length);
bool clipboard_single_file(char *path,size_t capacity);
void *clipboard_read_host_image(size_t *bytes);
bool clipboard_offer_bitmap(void *data,size_t bytes,uint64_t revision);
const char *clipboard_share_text(void);
bool clipboard_has_text(void);
bool clipboard_copy(const char *text);
bool clipboard_copy_private(const char *text);
enum ClipboardFormat { CLIP_GRID = 'G', CLIP_OFFICE = 'R' };
bool clipboard_copy_formatted(enum ClipboardFormat format,const char *packet);
const char *clipboard_formatted(enum ClipboardFormat format,uint64_t revision);
bool clipboard_paste(char text[CLIPBOARD_CAPACITY]);
bool clipboard_paste_versioned(char text[CLIPBOARD_CAPACITY],uint64_t *revision);
void clipboard_poll(void);
void clipboard_clear(void);
void clipboard_append(char *dst, size_t capacity, const char *text);
bool clipboard_history_enabled(void);
void clipboard_history_enable(bool enabled);
/* 暫停只影響新增記錄。秒數向上取整，手動模式不設期限。 */
enum ClipboardPause { CLIP_RUNNING, CLIP_PAUSE_MANUAL, CLIP_PAUSE_5, CLIP_PAUSE_15, CLIP_PAUSE_60, CLIP_PAUSE_COUNT };
struct ClipboardPauseState { enum ClipboardPause mode; unsigned seconds; };
bool clipboard_history_pause(enum ClipboardPause mode);
struct ClipboardPauseState clipboard_history_pause_state(void);
uint64_t clipboard_history_revision(void);
size_t clipboard_history_count(void);
size_t clipboard_history_pinned_count(void);
const char *clipboard_history_text(size_t index);
bool clipboard_history_set_pinned(size_t index,bool pinned);
bool clipboard_history_restore(size_t index);
enum ClipboardSeparator {
  CLIP_LINE, CLIP_PARAGRAPH, CLIP_TAB, CLIP_SPACE, CLIP_COMMA, CLIP_NONE, CLIP_SEPARATOR_COUNT
};
const char *clipboard_separator(enum ClipboardSeparator separator);
const char *clipboard_separator_id(enum ClipboardSeparator separator);
bool clipboard_history_snapshot(const size_t *indices,size_t count,uint64_t revision,
                                enum ClipboardSeparator separator,char out[CLIPBOARD_CAPACITY]);
bool clipboard_history_join(const size_t *indices,size_t count,uint64_t revision,enum ClipboardSeparator separator);
void clipboard_history_remove(size_t index);
void clipboard_history_clear(void);
void clipboard_history_clear_unpinned(void);
