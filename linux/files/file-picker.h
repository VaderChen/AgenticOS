#pragma once
#include "../shell/windows.h"
#include <stddef.h>

typedef void (*FilePickerChoice)(const char *value, void *context);
typedef void (*FilePickerChoices)(const char *directory,const char *const *names,size_t count,void *context);
enum { FILE_PICKER_CHOICE_LIMIT = 64 };

/* 單檔選擇可用 WIN_NONE 返回桌面，由回呼確認原對話仍有效。
 * extensions 為 NULL 時選擇資料夾。* 為任意檔案，逗號清單可限制副檔名。 */
void file_picker_open(enum WinId owner, const char *directory, const char *extensions,
                      FilePickerChoice chosen, void *context);
/* 選擇完成或關閉後釋放呼叫端交付的操作資料。 */
void file_picker_open_folder(enum WinId owner,const char *directory,unsigned title,
                             FilePickerChoice chosen,void *context,void (*release)(void *));
void file_picker_open_many(enum WinId owner,const char *directory,const char *extensions,
                           size_t limit,FilePickerChoices chosen,void *context);
void file_picker_open_app(enum WinId owner,const char *directory);
void file_picker_save(enum WinId owner,const char *directory,const char *suggested,unsigned title,
                      FilePickerChoice chosen,void *context);
const char *file_picker_title(void);
bool file_picker_belongs_to(enum WinId owner);
void file_picker_window_closed(enum WinId window);
int file_picker_fd(void);
bool file_picker_reap_pending(void);
void file_picker_poll(void);
void file_picker_draw(int w, int h);
void file_picker_tap(int x, int y, int w, int h);
bool file_picker_key(unsigned key, bool down, bool location_shortcut, bool reverse);
char *file_picker_editor(void);
bool file_picker_focus_input(int x, int y, int w);
void file_picker_submit(void);
void file_picker_scroll(int x, int y, int w, int h, int lines);
void file_picker_hover(int x, int y, int w, int h);
bool file_picker_motion(int y, bool down, int w, int h);
void file_picker_tick(uint64_t now);
