#pragma once
#include "../../kernel/input.h"

/* WebView 與 RFB 都使用 X11 的導覽鍵及功能鍵代碼。修飾鍵與文字由各自的輸入層處理。 */
static inline unsigned navigation_keysym(unsigned scan) {
  if (scan>=KEY_F1 && scan<=KEY_F10) return 0xffbeu+scan-KEY_F1;
  if (scan==KEY_F11 || scan==KEY_F12) return 0xffc8u+scan-KEY_F11;
  switch (scan) {
  case KEY_ESCAPE: return 0xff1b;
  case KEY_BACKSPACE: return 0xff08;
  case KEY_TAB: return 0xff09;
  case KEY_ENTER: case KEY_KP_ENTER: return 0xff0d;
  case KEY_HOME: return 0xff50;
  case KEY_LEFT: return 0xff51;
  case KEY_UP: return 0xff52;
  case KEY_RIGHT: return 0xff53;
  case KEY_DOWN: return 0xff54;
  case KEY_PAGEUP: return 0xff55;
  case KEY_PAGEDOWN: return 0xff56;
  case KEY_END: return 0xff57;
  case KEY_INSERT: return 0xff63;
  case KEY_DELETE: return 0xffff;
  default: return 0;
  }
}
