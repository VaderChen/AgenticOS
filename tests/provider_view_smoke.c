#define _POSIX_C_SOURCE 200809L
#define AGENTICOS_LINUX
#define CATALOG_DATA
#define unlink mock_unlink
#include "../linux/installer/provider-view.c"
#undef unlink
#undef NDEBUG
#include <assert.h>

static unsigned closed;
static unsigned dismissed, reloaded;
static unsigned locale;
static int title_x, title_y, title_width, rule_end, rules;
static bool checking_progress;
static int bar_width, bar_fill, spinner;
static const char *phase_text;
const char *tr(unsigned id) { return catalog[locale][id]; }
int text_width(const char *s) { return (int)strlen(s) * 8; }
void label(int x, int y, const char *s, uint32_t color, int scale, int right) {
  assert(color == DIM && scale == 1 && right > x);
  if (checking_progress) {
    assert(!strcmp(s, "61%"));
    return;
  }
  title_x = x;
  title_y = y;
  title_width = text_width(s);
}
int wrap(int x, int y, int right, const char *text, int lo, int hi,
         uint32_t color) {
  assert(checking_progress && right > x && y >= lo && hi > y && color == INK);
  phase_text = text;
  return y + 20;
}
void rounded(int x, int y, int w, int h, int radius, unsigned color) {
  assert(checking_progress && x >= 0 && y >= 0 && h == 8 && radius == 4);
  if (color == LINE)
    bar_width = w;
  else {
    assert(color == ACCENT);
    bar_fill = w;
  }
}
void linux_activity(int x, int y, unsigned tint) {
  assert(checking_progress && x >= 0 && y >= 0 && tint == ACCENT);
  ++spinner;
}
void rect(int x, int y, int w, int h, uint32_t color) {
  assert(x == title_x + title_width + 10 && y == title_y + 8);
  assert(h == 1 && w > 0 && color == LINE);
  rule_end = x + w;
  ++rules;
}
void desktop_invalidate(void) {}
void control_hint(struct ControlRect box,unsigned title) { (void)box; (void)title; }
void window_close(enum WinId id) {
  assert(id == WIN_PROVIDER);
  if (provider_close())
    closed++;
}
void send_frame(char type, const char *s) {
  assert(type == 'H' && !strcmp(s, "provider-reload"));
  ++reloaded;
}
int mock_unlink(const char *name) {
  assert(!strcmp(name, LOCAL_AI_OFFER));
  ++dismissed;
  return 0;
}
static void inventory(const char *value) {
  snprintf(line, sizeof line, "%s", value);
  used = strlen(line);
  result_line();
}
int main(void) {
  const int w = 556, h = 360;
  for (locale = 0; locale < UI_LANGUAGE_COUNT; ++locale) {
    rules = 0;
    group_title(OPENAI, w, T_provider_online);
    assert(rules == 1 && rule_end == w - 22);
    int gap = choice_y(OPENAI) - title_y;
    group_title(LOCAL_LLM, w, T_provider_local);
    assert(rules == 2 && rule_end == w - 22 && choice_y(LOCAL_LLM) - title_y == gap);
    assert(!strcmp(kind_label(LOCAL_LLM), tr(T_provider_local_llm)));
    assert(*kind_label(LOCAL_LLM));
  }
  locale = 0;
  for (int install = 0; install < 2; ++install) {
    assert(provider_close());
    live = install;
    assert(navigation_label() ==
           (install ? T_provider_later : T_cancel_action));
    assert(choice_y(LOCAL_LLM) > choice_y(CUSTOM) + PITCH);
    provider_tap(60, choice_y(LOCAL_LLM) - 6, w, h);
    assert(page == CHOOSE);
    provider_tap(60, choice_y(LOCAL_LLM) + 12, w, h);
    if (install) {
      assert(page == CHOOSE && choice_count() == 3);
      provider_key(5, true);
      assert(page == CHOOSE);
      provider_tap(60, h - 30, w, h);
      continue;
    }
    assert(navigation_label() == T_provider_back);
    assert(page == LOCAL_AI && !primary() && !provider_editing() && !worker);
    op = STATUS;
    inventory("local-selected\tqwen4-35b-a3b");
    inventory("local-model\tqwen3-0.6b\tQwen3-0.6B\t428970080\t2048");
    inventory("local-model\tqwen3-1.7b\tQwen3-1.7B\t1282439264\t4096");
    inventory("local-model\tqwen4-35b-a3b\tQwen4-35B-A3B\t35184587040\t40960");
    inventory("local-model\tinkling-2-mini\tInkling-2-Mini\t17627940768\t24576");
    inventory("local-model\tbogus/path\tBogus\t45\t100");
    op = IDLE;
    assert(primary() && local_count == 4 && local_index == 2);
    assert(local_models[2].bytes == UINT64_C(35184587040));
    provider_key(KEY_DOWN, true);
    assert(!strcmp(local_models[local_index].id, "inkling-2-mini"));
    provider_tap(70, LOCAL_TOP + 8, w, h);
    assert(local_index == 0);
    assert(!key[0]);
    op = INSTALL_LOCAL;
    strcpy(line, "packages-nvidia 24");
    used = strlen(line);
    result_line();
    assert(phase == T_local_ai_nvidia && percent == 24 && !primary());
    strcpy(line, "model 61");
    used = strlen(line);
    result_line();
    assert(phase == T_local_ai_model && percent == 61);
    checking_progress = true;
    local_ai_progress_draw(22, 188, 200, phase, percent);
    assert(!strcmp(phase_text, tr(T_local_ai_model)) && bar_width == 200 &&
           bar_fill == 122 && !spinner);
    local_ai_progress_draw(22, 188, 200, T_local_ai_verify, -1);
    assert(!strcmp(phase_text, tr(T_local_ai_verify)) && spinner == 1);
    checking_progress = false;
    strcpy(line, "model 161");
    used = strlen(line);
    result_line();
    assert(percent == 61);
    inventory("disk -1");
    assert(phase == T_local_ai_disk && percent == -1);
    assert(!provider_close());
    assert(page == LOCAL_AI && op == INSTALL_LOCAL);
    op = IDLE;
    provider_tap(60, h - 30, w, h);
    assert(page == CHOOSE);
    provider_key(5, true);
    assert(page == LOCAL_AI);
    provider_key(KEY_ESCAPE, true);
    assert(page == CHOOSE);
    provider_tap(60, choice_y(CUSTOM) + 8, w, h);
    assert(page == CREDENTIALS && kind == CUSTOM);
    assert(provider_key(KEY_TAB, true) && field == BASE);
    assert(provider_key(KEY_TAB, false) && field == BASE);
    assert(provider_key(KEY_TAB, true) && field == SECRET);
    assert(provider_key(KEY_TAB, true) && field == BASE);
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
  provider_offer_local();
  assert(page == LOCAL_AI && !live && first_boot && !dismissed);
  assert(op == STATUS);
  provider_key(KEY_ESCAPE, true);
  assert(page == CHOOSE && choice_count() == 4 &&
         navigation_label() == T_provider_later);
  provider_tap(60, h - 30, w, h);
  assert(closed == 3 && !first_boot && dismissed == 1);

  provider_offer_local();
  stop_worker();
  int pipe_fd[2];
  assert(pipe(pipe_fd) == 0);
  worker = fork();
  assert(worker >= 0);
  if (worker == 0) {
    const char progress[] = "service -1\nready 100\n";
    close(pipe_fd[0]);
    _exit(write(pipe_fd[1], progress, sizeof progress - 1) < 0);
  }
  close(pipe_fd[1]);
  siginfo_t child;
  assert(waitid(P_PID, (id_t)worker, &child, WEXITED | WNOWAIT) == 0);
  channel = pipe_fd[0];
  op = INSTALL_LOCAL;
  window_close(WIN_PROVIDER);
  assert(closed == 3 && dismissed == 1);
  provider_poll();
  assert(page == LOCAL_AI && phase == T_local_ai_ready && percent == 100);
  assert(reloaded == 1 && closed == 3 && dismissed == 1);
  provider_tap(w - 100, h - 30, w, h);
  assert(closed == 4 && dismissed == 2);
  op = STATUS;
  strcpy(line, "active\topenai\tOpenAI · fixture-model");
  used = strlen(line);
  result_line();
  strcpy(line, "retained\tclaude");
  used = strlen(line);
  result_line();
  op = IDLE;
  assert(active_kind == OPENAI && retained == (1u << CLAUDE));
  assert(!strcmp(current, "OpenAI · fixture-model"));
  provider_tap(60, choice_y(CLAUDE) + 8, w, h);
  assert(page == SWITCH_PROVIDER && kind == CLAUDE && !remove_current);
  provider_key(KEY_DOWN, true);
  assert(remove_current);
  provider_key(KEY_ESCAPE, true);
  assert(page == CHOOSE && active_kind == OPENAI);
  provider_tap(60, choice_y(CUSTOM) + 8, w, h);
  assert(page == SWITCH_PROVIDER && !remove_current);
  provider_tap(60, 209, w, h);
  assert(page == CREDENTIALS && remove_current && !*key);
  provider_key(KEY_ESCAPE, true);
  provider_tap(60, choice_y(CUSTOM) + 8, w, h);
  provider_tap(60, 156, w, h);
  assert(page == CREDENTIALS && !remove_current && !*key);
  provider_close();
  page = MODEL;
  op = LIST;
  for (unsigned i = 0; i < ROWS+1; ++i) {
    used = (size_t)snprintf(line,sizeof line,"+fixture-%u",i);
    result_line();
  }
  op = IDLE;
  assert(count == ROWS+1);
  struct ControlRect next = model_page_button(w,true), previous = model_page_button(w,false);
  provider_tap(next.x-1,next.y+10,w,h);
  assert(offset == 0);
  provider_tap(next.x+10,next.y+10,w,h);
  assert(offset == ROWS);
  provider_tap(32,TOP+10,w,h);
  assert(!strcmp(model,"fixture-4"));
  provider_tap(previous.x+10,previous.y+10,w,h);
  assert(offset == 0);
  provider_close();
  puts("線上與本地分類、模型翻頁、Local AI 進度、完成確認與略過測試通過");
}
