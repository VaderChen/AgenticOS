#define _GNU_SOURCE
#include "startup-apps.h"
#include "../ui/collection.h"
#include "../ui/controls.h"
#include "../installer/view.h"
#include "../input/keyboard.h"
#include "power.h"
#include "shell-menu.h"
#include "strings.h"
#include "../ui/surface.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef STARTUP_APPS_CONFIG_DIR
#define STARTUP_APPS_CONFIG_DIR "/etc/agenticos"
#endif
#ifndef STARTUP_APPS_RUN_DIR
#define STARTUP_APPS_RUN_DIR "/run"
#endif

#define CONFIG STARTUP_APPS_CONFIG_DIR "/startup-apps"
#define BOOT_MARK STARTUP_APPS_RUN_DIR "/agenticos-startup-apps-applied"

/* 位元位置已寫入設定檔，新增項目時保留既有識別。 */
static const struct {
  unsigned bit;
  enum WinId window;
  enum Icon icon;
} apps[] = {
  {0,WIN_FILES,IC_FOLDER},
  {1,WIN_APPS,IC_APPS},
  {2,WIN_BROWSER,IC_BROWSER},
  {3,WIN_TEXT_EDITOR,IC_FILE},
  {4,WIN_CALCULATOR,IC_CALCULATOR},
  {5,WIN_TIME,IC_TIME},
  {6,WIN_MONITOR,IC_MONITOR},
};
enum { APP_COUNT = sizeof apps/sizeof apps[0], CARD_Y = 46, ROW = 42 };
static struct {
  uint32_t enabled, scheduled;
  unsigned focus;
  bool loaded, invalid, save_failed, pending, keyboard_focus;
} startup;

static uint32_t app_bit(unsigned app) { return UINT32_C(1)<<apps[app].bit; }

static void load(void) {
  if (startup.loaded) return;
  startup.loaded = true;
  int fd = open(CONFIG,O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
  if (fd < 0) { startup.invalid = errno != ENOENT; return; }
  struct stat st;
  char text[13];
  ssize_t size = -1;
  if (!fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_uid == geteuid() && !(st.st_mode&022) && st.st_size == 12) {
    do size = read(fd,text,sizeof text); while (size < 0 && errno == EINTR);
  }
  close(fd);
  if (size != 12 || memcmp(text,"v1\t",3) || text[11] != '\n') { startup.invalid = true; return; }
  text[11] = 0;
  if (strspn(text+3,"0123456789abcdef") != 8) { startup.invalid = true; return; }
  startup.enabled = (uint32_t)strtoul(text+3,NULL,16);
}

int startup_apps_enabled_count(void) {
  load();
  if (startup.invalid) return -1;
  int count=0;
  for (unsigned i=0;i<APP_COUNT;i++) if (startup.enabled & app_bit(i)) count++;
  return count;
}

static bool update(unsigned app,bool enabled) {
  load();
  uint32_t bit = app_bit(app);
  uint32_t next = enabled ? startup.enabled | bit : startup.enabled & ~bit;
  if (next == startup.enabled && !startup.invalid && !startup.save_failed) return true;
  int dir = open(STARTUP_APPS_CONFIG_DIR,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  bool saved = false;
  if (dir >= 0) {
    char staging[] = STARTUP_APPS_CONFIG_DIR "/.startup-apps.XXXXXX";
    int fd = mkstemp(staging);
    if (fd >= 0) {
      bool written = dprintf(fd,"v1\t%08" PRIx32 "\n",next) == 12 && !fsync(fd);
      if (!close(fd) && written && !rename(staging,CONFIG)) {
        startup.enabled = next;
        startup.invalid = false;
        saved = !fsync(dir);
      } else unlink(staging);
    }
    close(dir);
  }
  startup.save_failed = !saved;
  desktop_invalidate();
  return saved;
}

void startup_apps_desktop_ready(void) {
  if (install_view_active()) return;
  load();
  startup.scheduled = startup.enabled;
  startup.pending = true;
}

void startup_apps_poll(void) {
  if (!startup.pending || screen_guard_active() || power_waiting() || window_get(WIN_INSTALL)->open) return;
  startup.pending = false;
  /* /run 是每次開機新建，共用標記避免重啟桌面服務時再次開啟視窗。 */
  int mark = open(BOOT_MARK,O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC|O_WRONLY,0600);
  if (mark < 0) return;
  close(mark);
  for (unsigned i=0; i<APP_COUNT; ++i)
    if ((startup.scheduled & app_bit(i)) && !window_get(apps[i].window)->open)
      linux_open_panel(apps[i].window);
}

size_t startup_apps_request(const char *request,char *reply,size_t capacity) {
  load();
  if (*request) {
    if (strncmp(request,"set\t",4)) return 0;
    const char *id = request+4, *value = strchr(id,'\t');
    if (!value || (strcmp(value+1,"0") && strcmp(value+1,"1"))) return 0;
    size_t length = (size_t)(value-id);
    unsigned app = 0;
    for (; app<APP_COUNT; ++app) {
      const char *key = window_key(apps[app].window);
      if (strlen(key) == length && !memcmp(key,id,length)) break;
    }
    if (app == APP_COUNT || !update(app,value[1]=='1')) return 0;
  }
  int header = snprintf(reply,capacity,"v1\t%u\n",(unsigned)startup.invalid);
  if (header < 0 || (size_t)header >= capacity) return 0;
  size_t used = (size_t)header;
  for (unsigned i=0; i<APP_COUNT; ++i) {
    int size = snprintf(reply+used,capacity-used,"%s\t%u\t%s\n",window_key(apps[i].window),
                        (unsigned)((startup.enabled & app_bit(i)) != 0),window_title(apps[i].window));
    if (size < 0 || (size_t)size >= capacity-used) return 0;
    used += (size_t)size;
  }
  return used;
}

void startup_apps_panel_open(void) {
  load();
  startup.focus = 0;
  startup.keyboard_focus = false;
}

void startup_apps_panel_draw(int w) {
  label(14,16,tr(T_startup_apps_when),DIM,1,w-14);
  control_card(10,CARD_Y-2,w-20,ROW*APP_COUNT+4);
  for (unsigned i=0; i<APP_COUNT; ++i) {
    int y = CARD_Y+(int)i*ROW;
    if (i) rect(48,y,w-72,1,LINE);
    if (startup.keyboard_focus && startup.focus == i && window_focus() == WIN_STARTUP_APPS)
      rounded(14,y+3,w-28,ROW-6,8,TINT);
    linux_icon(apps[i].icon,21,y+11,20,ACCENT,0);
    row_label(50,y,w-122,ROW,window_title(apps[i].window),INK,1,false);
    control_switch((struct ControlRect){w-65,y,48,ROW},(startup.enabled & app_bit(i)) != 0,false);
  }
  unsigned message = startup.save_failed ? T_startup_apps_save_failed : startup.invalid ? T_startup_apps_invalid : 0;
  if (message) row_label(14,CARD_Y+ROW*APP_COUNT+11,w-28,33,tr(message),DANGER_INK,1,false);
}

void startup_apps_panel_tap(int x,int y,int w) {
  if (!control_contains((struct ControlRect){10,CARD_Y,w-20,ROW*APP_COUNT},x,y)) return;
  startup.focus = (unsigned)(y-CARD_Y)/ROW;
  startup.keyboard_focus = false;
  update(startup.focus,(startup.enabled & app_bit(startup.focus)) == 0);
  desktop_invalidate();
}

bool startup_apps_panel_key(unsigned key,bool down,bool reverse) {
  switch (key) {
  case KEY_ESCAPE: if (down) window_close(WIN_STARTUP_APPS); return true;
  case KEY_ENTER: case KEY_KP_ENTER: case KEY_SPACE:
    if (down) update(startup.focus,(startup.enabled & app_bit(startup.focus)) == 0);
    return true;
  case KEY_UP: case KEY_DOWN: case KEY_TAB: case KEY_HOME: case KEY_END:
    if (!down) return true;
    if (key == KEY_HOME) startup.focus = 0;
    else if (key == KEY_END) startup.focus = APP_COUNT-1;
    else if (startup.keyboard_focus)
      startup.focus = (startup.focus + (key == KEY_UP || (key == KEY_TAB && reverse) ? APP_COUNT-1 : 1)) % APP_COUNT;
    startup.keyboard_focus = true;
    desktop_invalidate();
    return true;
  default: return false;
  }
}
