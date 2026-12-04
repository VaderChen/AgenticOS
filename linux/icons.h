#pragma once
#include <stdint.h>
enum Icon {
  IC_CHAT,
  IC_APPS,
  IC_CONSOLE,
  IC_NEW,
  IC_KEYBOARD,
  IC_VOICE,
  IC_GLOBE,
  IC_ACCOUNT,
  IC_USAGE,
  IC_WIFI,
  IC_BATTERY,
  IC_CLOSE,
  IC_MINIMIZE,
  IC_MAXIMIZE,
  IC_RESTORE,
  IC_OPEN,
  IC_INSTALL,
  IC_DELETE,
  IC_MIC,
  IC_SEND,
  IC_MARK,
  IC_SETTINGS,
  IC_INFO,
  IC_TIME,
  IC_PLAN, IC_PLAY, IC_PAUSE, IC_UP, IC_DOWN, IC_BACK, IC_RELOAD, IC_BROWSER, IC_MONITOR,
  IC_VOLUME, IC_DISPLAY, IC_CHECK, IC_BLUETOOTH, IC_CABLE, IC_DISK, IC_POWER, IC_LOCK,
  IC_LANG_EN, IC_LANG_ZH, IC_LANG_JA, IC_LANG_KO, IC_FOLDER, IC_FILE, IC_COPY, IC_CUT, IC_PASTE, IC_SEARCH, IC_FORWARD, IC_ADD,
  IC_BOOKMARK
};
enum Icon linux_locale_icon(unsigned locale);
void linux_icon(enum Icon id, int x, int y, int size, uint32_t color,
                int value);
