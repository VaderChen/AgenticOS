#define _POSIX_C_SOURCE 200809L
#include "mouse-keys.h"
#include "../ui/collection.h"
#include "keyboard.h"
#include "../shell/power.h"
#include "../shell/shell-menu.h"
#include "strings.h"
#include "../ui/surface.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef MOUSE_KEYS_DIR
#define MOUSE_KEYS_DIR "/etc/agenticos"
#endif
#define MOUSE_KEYS_FILE MOUSE_KEYS_DIR "/mouse-keys.conf"

enum MouseKeysLayout { KEYPAD, COMPACT };
enum MouseKeysFocus { ENABLE, PICK_KEYPAD, PICK_COMPACT, FOCUS_COUNT };
enum { FIRST_REPEAT_MS = 220, REPEAT_MS = 16 };
static struct {
  bool enabled, save_failed;
  enum MouseKeysLayout layout;
  enum MouseKeysFocus focus;
  int moving_device, drag_device, dx, dy;
  unsigned moving_key;
  uint64_t started, due;
} keys = {.moving_device=-1,.drag_device=-1};

static const char *layout_name(enum MouseKeysLayout layout) {
  return layout == COMPACT ? "compact" : "keypad";
}

static bool parse_layout(const char *name,enum MouseKeysLayout *layout) {
  if (!strcmp(name,"keypad")) *layout = KEYPAD;
  else if (!strcmp(name,"compact")) *layout = COMPACT;
  else return false;
  return true;
}

void mouse_keys_load(void) {
  int fd = open(MOUSE_KEYS_FILE,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd < 0) return;
  struct stat file;
  char line[32];
  if (!fstat(fd,&file) && S_ISREG(file.st_mode) && file.st_size > 6 && file.st_size < (off_t)sizeof line) {
    ssize_t used = read(fd,line,sizeof line);
    if (used == file.st_size && line[used-1] == '\n' && !memchr(line,0,(size_t)used) &&
        !memcmp(line,"v1\t",3) && (line[3] == '0' || line[3] == '1') && line[4] == '\t') {
      line[used-1] = 0;
      if (parse_layout(line+5,&keys.layout)) keys.enabled = line[3] == '1';
    }
  }
  close(fd);
}

static bool save(bool enabled,enum MouseKeysLayout layout) {
  if (enabled == keys.enabled && layout == keys.layout && !keys.save_failed) return true;
  int dir = open(MOUSE_KEYS_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  bool renamed = false, durable = false;
  if (dir >= 0) {
    char staging[] = MOUSE_KEYS_DIR "/.mouse-keys.XXXXXX";
    int fd = mkstemp(staging);
    if (fd >= 0) {
      bool written = dprintf(fd,"v1\t%d\t%s\n",enabled,layout_name(layout)) > 0 && !fsync(fd);
      if (!close(fd) && written) renamed = !rename(staging,MOUSE_KEYS_FILE);
      if (!renamed) unlink(staging);
    }
    durable = renamed && !fsync(dir);
    close(dir);
  }
  // 即使無法保存，也允許使用快捷鍵恢復平常的鍵盤輸入。
  if (renamed || !enabled) {
    mouse_keys_cancel();
    keys.enabled = enabled;
    keys.layout = layout;
  }
  keys.save_failed = !durable;
  if (window_content_visible(WIN_MOUSE_KEYS)) desktop_invalidate();
  return durable;
}

void mouse_keys_toggle(void) {
  if (!save(!keys.enabled,keys.layout)) linux_open_panel(WIN_MOUSE_KEYS);
}
bool mouse_keys_enabled(void) { return keys.enabled; }

bool mouse_keys_dragging(void) { return keys.drag_device >= 0; }

void mouse_keys_cancel(void) {
  bool dragging = mouse_keys_dragging();
  keys.moving_device = keys.drag_device = -1;
  if (dragging) desktop_release_pointer();
}

void mouse_keys_detach(int device) {
  if (keys.drag_device == device) mouse_keys_cancel();
  else if (keys.moving_device == device) keys.moving_device = -1;
}

static const unsigned directions[][9] = {
  [KEYPAD]={KEY_KP_7,KEY_KP_8,KEY_KP_9,KEY_KP_4,0,KEY_KP_6,KEY_KP_1,KEY_KP_2,KEY_KP_3},
  [COMPACT]={KEY_7,KEY_8,KEY_9,KEY_U,0,KEY_O,KEY_J,KEY_K,KEY_L},
};

static void move(int speed) {
  linux_relative_pointer(keys.dx*speed,keys.dy*speed,mouse_keys_dragging());
}

bool mouse_keys_press(int device,unsigned key,uint64_t now) {
  if (!keys.enabled) return false;
  const bool busy = !mouse_keys_dragging() && linux_pointer_pressed();
  for (int i = 0; i < 9; ++i) {
    if (key == 0 || directions[keys.layout][i] != key) continue;
    if (busy) return true;
    keys.dx = i%3-1;
    keys.dy = i/3-1;
    keys.started = now;
    keys.due = now+FIRST_REPEAT_MS;
    keys.moving_device = device;
    keys.moving_key = key;
    move(3);
    return true;
  }
  bool compact = keys.layout == COMPACT;
  unsigned click = compact ? KEY_I : KEY_KP_5;
  unsigned context = compact ? KEY_P : KEY_KP_MINUS;
  unsigned hold = compact ? KEY_M : KEY_KP_0;
  unsigned drop = compact ? KEY_PERIOD : KEY_KP_DECIMAL;
  bool twice = !compact && key == KEY_KP_PLUS;
  if (key != click && !twice && key != context && key != hold && key != drop) return false;
  if (busy) return true;
  if (key == click || twice) {
    if (!mouse_keys_dragging()) {
      for (int i=0; i<(twice ? 2 : 1); ++i) {
        linux_relative_pointer(0,0,true);
        linux_relative_pointer(0,0,false);
        if (screen_guard_active() || power_waiting()) break;
      }
    }
  } else if (key == context) {
    if (!mouse_keys_dragging()) {
      linux_relative_pointer(0,0,false);
      linux_pointer_context();
    }
  } else if (key == hold) {
    if (!mouse_keys_dragging()) {
      keys.drag_device = device;
      linux_relative_pointer(0,0,true);
    }
  } else if (key == drop) {
    if (mouse_keys_dragging()) {
      keys.drag_device = -1;
      linux_relative_pointer(0,0,false);
    }
  }
  return true;
}

void mouse_keys_release(int device,unsigned key) {
  if (keys.moving_device == device && keys.moving_key == key) keys.moving_device = -1;
}

unsigned mouse_keys_wait(uint64_t now,unsigned wait) {
  if (keys.moving_device < 0 || keys.due > now+wait) return wait;
  return keys.due > now ? (unsigned)(keys.due-now) : 0;
}

void mouse_keys_tick(uint64_t now,bool available) {
  if (!available) {
    mouse_keys_cancel();
    return;
  }
  if (keys.moving_device < 0 || now < keys.due) return;
  if (!mouse_keys_dragging() && linux_pointer_pressed()) {
    keys.moving_device = -1;
    return;
  }
  unsigned elapsed = (unsigned)((now-keys.started)/90);
  keys.due = now+REPEAT_MS;
  move(3+(elapsed > 13 ? 13 : (int)elapsed));
}

size_t mouse_keys_request(const char *request,char *reply,size_t capacity) {
  bool enabled = keys.enabled, valid = true;
  enum MouseKeysLayout layout = keys.layout;
  bool change = strcmp(request,"status") != 0;
  if (!strcmp(request,"on")) enabled = true;
  else if (!strcmp(request,"off")) enabled = false;
  else if (!strncmp(request,"layout\t",7)) valid = parse_layout(request+7,&layout);
  else valid = !change;
  int size;
  if (!valid) size = snprintf(reply,capacity,"E\tinvalid\n");
  else if (change && !save(enabled,layout)) size = snprintf(reply,capacity,"E\tsave\n");
  else size = snprintf(reply,capacity,"v1\t%d\t%s\n",keys.enabled,layout_name(keys.layout));
  return size > 0 && (size_t)size < capacity ? (size_t)size : 0;
}

static struct ControlRect control(enum MouseKeysFocus focus,int width) {
  if (focus == ENABLE) return (struct ControlRect){20,14,width-40,36};
  int half = width/2;
  return (struct ControlRect){focus == PICK_KEYPAD ? 20 : half+3,66,half-23,36};
}

void mouse_keys_panel_open(void) { keys.focus = ENABLE; }

void mouse_keys_panel_draw(int width,bool focused) {
  control_card(12,8,width-24,48);
  control_switch_row(control(ENABLE,width),tr(T_mouse_keys_title),keys.enabled,focused && keys.focus == ENABLE);
  for (enum MouseKeysFocus entry=PICK_KEYPAD; entry<=PICK_COMPACT; ++entry) {
    struct ControlRect box = control(entry,width);
    bool selected = entry == PICK_KEYPAD ? keys.layout == KEYPAD : keys.layout == COMPACT;
    if (focused && entry == keys.focus) control_focus_outline(box);
    control_row(box.x,box.y,box.w,box.h,selected);
    unsigned name = entry == PICK_KEYPAD ? T_mouse_keys_keypad : T_mouse_keys_compact;
    row_label(box.x+8,box.y,box.w-32,box.h,tr(name),INK,1,false);
    if (selected) linux_icon(IC_CHECK,box.x+box.w-27,box.y+10,16,ACCENT,0);
  }
  control_card(12,113,width-24,167);
  static const unsigned labels[] = {T_mouse_keys_move,T_mouse_keys_click,T_mouse_keys_context,
                                    T_mouse_keys_hold,T_mouse_keys_drop};
  static const char *const map[][5] = {
    [KEYPAD]={"7 8 9   /   4 6   /   1 2 3","5  /  + ×2","−","0","."},
    [COMPACT]={"7 8 9   /   U O   /   J K L","I","P","M","."},
  };
  for (int i=0;i<5;++i) {
    int split = width*2/5;
    row_label(23,121+i*29,split-28,29,tr(labels[i]),DIM,1,false);
    row_label(split,121+i*29,width-split-24,29,map[keys.layout][i],INK,1,false);
  }
  row_label(20,287,width-40,30,keys.save_failed ? tr(T_mouse_keys_save_failed) : "Ctrl+Super+F6",DIM,1,false);
}

static void activate(void) {
  if (keys.focus == ENABLE) save(!keys.enabled,keys.layout);
  else save(keys.enabled,keys.focus == PICK_KEYPAD ? KEYPAD : COMPACT);
  desktop_invalidate();
}

void mouse_keys_panel_tap(int x,int y,int width) {
  for (enum MouseKeysFocus focus=ENABLE;focus<FOCUS_COUNT;++focus) {
    if (!control_contains(control(focus,width),x,y)) continue;
    keys.focus = focus;
    activate();
    return;
  }
}

void mouse_keys_panel_key(unsigned key,bool reverse) {
  if (key == KEY_ENTER || key == KEY_KP_ENTER || key == KEY_SPACE) activate();
  else if (key == KEY_UP || key == KEY_DOWN || key == KEY_TAB) {
    bool back = key == KEY_UP || (key == KEY_TAB && reverse);
    keys.focus = (keys.focus+(back ? FOCUS_COUNT-1 : 1))%FOCUS_COUNT;
    desktop_invalidate();
  } else if (keys.focus != ENABLE && (key == KEY_LEFT || key == KEY_RIGHT)) {
    keys.focus = key == KEY_LEFT ? PICK_KEYPAD : PICK_COMPACT;
    activate();
  }
}
