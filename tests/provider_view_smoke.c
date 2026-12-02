#define _POSIX_C_SOURCE 200809L
#define AGENTICOS_LINUX
#include "../linux/installer/provider-view.c"
#undef NDEBUG
#include <assert.h>

static unsigned closed;
void desktop_invalidate(void) {}
void window_close(enum WinId id) {
  assert(id == WIN_PROVIDER);
  closed++;
  provider_close();
}
void send_frame(char type, const char *s) {
  (void)type;
  (void)s;
  assert(0);
}
int main(void) {
  const int w = 556, h = 360;
  for (int install = 0; install < 2; ++install) {
    provider_close();
    live = install;
    assert(navigation_label() ==
           (install ? T_provider_later : T_cancel_action));
    assert(choice_y(LOCAL_LLM) > choice_y(CUSTOM) + PITCH);
    provider_tap(60, choice_y(LOCAL_LLM) - 6, w, h);
    assert(page == CHOOSE);
    provider_tap(60, choice_y(LOCAL_LLM) + 12, w, h);
    assert(navigation_label() == T_provider_back);
    assert(page == UNAVAILABLE && !primary() && !provider_editing() && !worker);
    provider_key(KEY_ENTER, true);
    assert(!worker && !key[0]);
    provider_tap(60, h - 30, w, h);
    assert(page == CHOOSE);
    provider_key(5, true);
    assert(page == UNAVAILABLE);
    provider_key(KEY_ESCAPE, true);
    assert(page == CHOOSE);
    provider_tap(60, choice_y(CUSTOM) + 8, w, h);
    assert(page == CREDENTIALS && kind == CUSTOM);
    provider_tap(60, h - 30, w, h);
    provider_tap(60, choice_y(LOCAL_LLM) + 8, w, h);
    provider_tap(60, h - 30, w, h);
    assert(page == CHOOSE && !key[0] && !model[0] &&
           closed == (unsigned)install);
    assert(navigation_label() ==
           (install ? T_provider_later : T_cancel_action));
    provider_tap(60, h - 30, w, h);
  }
  assert(closed == 2);
  puts("線上與本地分類、Local LLM 提示、返回與略過測試通過");
}
