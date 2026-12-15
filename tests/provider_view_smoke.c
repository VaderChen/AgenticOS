#define _POSIX_C_SOURCE 200809L
#define AGENTICOS_LINUX
#define CATALOG_DATA
#define unlink mock_unlink
#define access mock_access
#define fopen mock_fopen
#define execl mock_execl
#include "../linux/installer/provider-view.c"
#undef unlink
#undef access
#undef fopen
#undef execl
#undef NDEBUG
#include <assert.h>

static unsigned closed;
static unsigned dismissed, reloaded;
static unsigned language_opened;
static unsigned locale;
static int title_x, title_y, title_width, rule_end, rules;
static bool checking_progress;
static int bar_width, bar_fill, spinner;
static const char *phase_text;
static unsigned copied;
static bool strata_available, strata_preference;
int mock_access(const char *path, int mode) {
  (void)mode;
  if (!strata_available) return -1;
  if (!strcmp(path, "/usr/local/sbin/agenticos-install-image") || !strcmp(path, "/usr/local/sbin/agenticos-strata-community") || !strcmp(path, "/usr/local/sbin/agenticos-strata") || !strcmp(path, "/dev/kfd")) return 0;
  return strata_preference && !strcmp(path, "/etc/agenticos-local-ai/engines/inkling-2-mini") ? 0 : -1;
}
FILE *mock_fopen(const char *path, const char *mode) {
  if (!strcmp(path,"/usr/local/libexec/local-ai-strata-models.txt")) return NULL;
  assert(!strcmp(mode, "r") && !strcmp(path, "/var/lib/agenticos-local-ai/model-id"));
  FILE *file = tmpfile();
  assert(file && fputs("inkling-2-mini\n", file) >= 0);
  rewind(file);
  return file;
}
int mock_execl(const char *path, const char *arg, ...) {
  (void)path;
  (void)arg;
  errno = ENOENT;
  return -1;
}
bool clipboard_copy(const char *text) {
  assert(text && !strcmp(text, "http://192.0.2.9:17866/v1"));
  ++copied;
  return true;
}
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
bool monitor_open_process_gpu(unsigned pid, uint64_t start) {
  return pid && start;
}
void desktop_invalidate(void) {}
void linux_open_panel(enum WinId id) { assert(id==WIN_LANGUAGE); ++language_opened; }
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
static void tap_navigation(int w,int h) {
  struct ControlRect back=provider_navigation(w,h);
  assert(back.w==(live?(page==CHOOSE?164:115):(page==CHOOSE?140:40)));
  provider_tap(back.x+back.w/2,back.y+back.h/2,w,h);
}
int main(void) {
  const int w = 556, h = 360;
  for (locale = 0; locale < UI_LANGUAGE_COUNT; ++locale) {
    rules = 0;
    group_title(OPENAI, w, h, T_provider_online);
    assert(rules == 1 && rule_end == w - 22);
    int gap = choice_y(OPENAI,h) - title_y;
    group_title(LOCAL_LLM, w, h, T_provider_local);
    assert(rules == 2 && rule_end == w - 22 && choice_y(LOCAL_LLM,h) - title_y == gap);
    assert(!strcmp(kind_label(LOCAL_LLM), tr(T_provider_local_llm)));
    assert(*kind_label(LOCAL_LLM));
    assert(!strcmp(kind_label(IMAGE_CHOICE),tr(T_provider_local_images)));
    assert(strcmp(kind_label(IMAGE_CHOICE),kind_label(LOCAL_LLM)));
    for (int height=300;height<=400;height+=10)
      assert(choice_y(IMAGE_CHOICE,height)+choice_height(height)<=height-46);
  }
  locale = 0;
  assert(provider_close());
  web_available = true;
  for (int height=360; height<=500; height+=2) {
    struct ControlRect http=web_box(0,w,height), https=web_box(1,w,height);
    assert(http.x+http.w < https.x && https.x+https.w <= w-20);
    assert(http.y > choice_y(IMAGE_CHOICE,height)+choice_height(height));
    assert(http.y+43+18 <= height-46);
  }
  op = WEB_STATUS;
  inventory("https://192.0.2.1:8443 enabled=false running=false");
  inventory("http://192.0.2.1:8080 enabled=true running=true");
  assert(web_seen==3 && web_running[0] && web_enabled[0] && !web_running[1] && !web_enabled[1]);
  op = IDLE;
  assert(web_state(0)==T_proc_running && web_state(1)==T_alarm_off);
  web_running[0]=false;
  web_running[1]=true;
  assert(web_state(0)==T_web_start_only && web_state(1)==T_web_running_only);
  web_running[0]=true;
  web_running[1]=false;
  struct ControlRect http = web_box(0,w,h);
  provider_tap(http.x+http.w-14,http.y+15,w,h);
  assert(op == WEB_CHANGE && web_target == 0 && !provider_close());
  stop_worker();
  provider_key(KEY_TAB,true);
  provider_key(KEY_SPACE,true);
  assert(op == WEB_CHANGE && web_target == 1 && !navigation_visible());
  stop_worker();
  provider_key(KEY_F5,true);
  assert(op==WEB_STATUS && !web_seen);
  inventory("http://192.0.2.1:8080 enabled=unknown running=true");
  assert(error && !web_seen);
  assert(provider_close());
  assert(!web_available);
  active_kind=CUSTOM;
  provider_tap(60,choice_y(IMAGE_CHOICE,h)+10,w,h);
  assert(page==LOCAL_IMAGES && active_kind==CUSTOM && !primary());
  strata_available=true;
  assert(primary() && image_index==0);
  provider_tap(60,104+PITCH+9,w,h);
  assert(image_index==1 && !strcmp(image_choices[image_index].id,"z-image"));
  provider_key(KEY_DOWN,true);
  assert(image_index==2 && !strcmp(image_choices[image_index].id,"qwen-edit"));
  provider_key(KEY_DOWN,true);
  assert(image_index==3 && !strcmp(image_choices[image_index].id,"chroma"));
  provider_key(KEY_DOWN,true);
  assert(image_index==4 && !strcmp(image_choices[image_index].id,"ernie"));
  provider_key(KEY_DOWN,true);
  assert(image_index==0);
  op=INSTALL_LOCAL;
  inventory("image-engine -1");
  assert(phase==T_image_install_engine && !provider_close());
  inventory("model 42");
  assert(phase==T_local_ai_model && percent==42);
  op=IDLE;
  tap_navigation(w,h);
  assert(page==CHOOSE && active_kind==CUSTOM);
  provider_key(KEY_5,true);
  assert(page==LOCAL_IMAGES && !phase);
  strata_available=false;
  for (int install = 0; install < 2; ++install) {
    assert(provider_close());
    live = install;
    assert(navigation_label() ==
           (install ? T_provider_later : T_cancel_action));
    assert(choice_y(LOCAL_LLM,h) > choice_y(CUSTOM,h) + PITCH);
    provider_tap(60, choice_y(LOCAL_LLM,h) - 6, w, h);
    assert(page == CHOOSE);
    provider_tap(60, choice_y(LOCAL_LLM,h) + 12, w, h);
    if (install) {
      assert(page == CHOOSE && choice_count() == 3);
      provider_key(5, true);
      assert(page == CHOOSE);
      const int live_h=480;
      provider_tap(68,choice_y(CUSTOM,live_h)+8,w,live_h);
      assert(page==CREDENTIALS && provider_focus_input(40,body_y(84),w) && field==BASE);
      struct ControlRect language=setup_language_button(w);
      assert(!provider_tap(language.x+5,language.y+5,w,live_h));
      assert(language_opened==1 && page==CREDENTIALS && field==BASE);
      tap_navigation(w,live_h);
      tap_navigation(w,live_h);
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
    provider_tap(navigation_button(h).x+navigation_button(h).w,h-30,w,h);
    assert(page == LOCAL_AI);
    tap_navigation(w,h);
    assert(page == CHOOSE);
    provider_key(5, true);
    assert(page == LOCAL_AI);
    provider_key(KEY_ESCAPE, true);
    assert(page == CHOOSE);
    provider_tap(60, choice_y(CUSTOM,h) + 8, w, h);
    assert(page == CREDENTIALS && kind == CUSTOM);
    assert(provider_key(KEY_TAB, true) && field == BASE);
    assert(provider_key(KEY_TAB, false) && field == BASE);
    assert(provider_key(KEY_TAB, true) && field == SECRET);
    assert(provider_key(KEY_TAB, true) && field == BASE);
    tap_navigation(w,h);
    provider_tap(60, choice_y(LOCAL_LLM,h) + 8, w, h);
    tap_navigation(w,h);
    assert(page == CHOOSE && !key[0] && !model[0] &&
           closed == (unsigned)install);
    assert(navigation_label() ==
           (install ? T_provider_later : T_cancel_action));
    tap_navigation(w,h);
  }
  assert(closed == 2);
  provider_offer_local();
  assert(page == LOCAL_AI && !live && first_boot && !dismissed);
  assert(op == STATUS);
  provider_key(KEY_ESCAPE, true);
  assert(page == CHOOSE && choice_count() == 5 &&
         navigation_label() == T_provider_later);
  tap_navigation(w,h);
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
  provider_tap(60, choice_y(CLAUDE,h) + 8, w, h);
  assert(page == SWITCH_PROVIDER && kind == CLAUDE && !remove_current);
  provider_key(KEY_DOWN, true);
  assert(remove_current);
  provider_key(KEY_ESCAPE, true);
  assert(page == CHOOSE && active_kind == OPENAI);
  provider_tap(60, choice_y(CUSTOM,h) + 8, w, h);
  assert(page == SWITCH_PROVIDER && !remove_current);
  provider_tap(60, 209, w, h);
  assert(page == CREDENTIALS && remove_current && !*key);
  provider_key(KEY_ESCAPE, true);
  provider_tap(60, choice_y(CUSTOM,h) + 8, w, h);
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
  op = STATUS;
  inventory("active\tcustom\tProxy");
  inventory("cache-routing\t0\tbroken");
  assert(!cache_switch_visible());
  inventory("cache-routing\t0\t0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
  assert(cache_switch_visible() && !cache_routing);
  op = IDLE;
  provider_key(KEY_UP,true);
  assert(choice_focus == choice_count());
  provider_key(KEY_DOWN,true);
  assert(choice_focus == 0);
  provider_close();
  // 容器整合測試使用暫存的自訂供應商設定，經由實際 CLI 讀寫。
  if (getenv("AGENTICOS_CACHE_ROUTING_SMOKE")) {
    provider_open(false);
    for (int i = 0; i < 3; ++i) {
      assert(waitid(P_PID,(id_t)worker,&child,WEXITED|WNOWAIT) == 0);
      provider_poll();
      assert(op == IDLE && !error && cache_switch_visible());
      assert(cache_routing == (i == 1));
      if (i == 0) {
        struct ControlRect box = cache_switch_box(w,h);
        assert(box.x >= navigation_button(h).x+navigation_button(h).w);
        provider_tap(box.x+box.w-18,box.y+18,w,h);
      } else if (i == 1) {
        provider_key(KEY_SPACE,true);
      }
      if (i < 2) assert(op == CACHE_ROUTING && !provider_close());
    }
    assert(reloaded == 3);
    provider_close();
  }
  kind = LOCAL_LLM;
  enter_provider();
  struct ControlRect strata = strata_switch(w, h);
  assert(strata.w > 0 && strata.x >= navigation_button(h).x + navigation_button(h).w);
  assert(strata.x + strata.w <= w - 156);
  op = STRATA_ON;
  assert(!provider_close() && !navigation_visible());
  op = STRATA_OFF;
  assert(!provider_close() && !navigation_visible());
  op = IDLE;
  struct ControlRect external = api_entry(w);
  assert(api_entry_visible() && external.y+external.h < LOCAL_TOP);
  provider_tap(external.x+16,external.y+12,w,h);
  assert(page == LOCAL_API && op == API_STATUS);
  inventory("S\t0\t0\t0\t");
  stop_worker();
  struct ControlRect api = api_switch(w);
  provider_tap(api.x+8,api.y+8,w,h);
  assert(op == IDLE && !api_enabled && !api_listening);
  op = API_STATUS;
  inventory("S\t1\t0\t0\thttp://192.0.2.9:17866/v1");
  assert(api_ready && !api_enabled && !api_listening && !api_key[0]);
  assert(!strcmp(api_url,"http://192.0.2.9:17866/v1"));
  struct ControlRect copy = api_copy_button(w);
  provider_tap(copy.x+8,copy.y+8,w,h);
  assert(!copied && !provider_copy_text());
  inventory("S\t1\t1\t1\thttp://192.0.2.9:17866/v1");
  assert(api_enabled && api_listening && !api_key[0]);
  inventory("L\t1\t12\t3\t4\t5\t789\t200");
  assert(api_load.valid && api_load.busy && !strcmp(api_load.counts[3],"5"));
  assert(!strcmp(api_load.duration,"789") && !strcmp(api_load.http,"200"));
  inventory("L\t1\t12\t3\t4\t5\t789\t200\textra");
  assert(!api_load.valid);
  inventory("L\t0\t18446744073709551616\t0\t0\t0\t-\t-");
  assert(!api_load.valid);
  inventory("L\t0\t0\t0\t0\t0\t-\t-");
  assert(api_load.valid && !api_load.busy && !*api_load.duration && !*api_load.http);
  op = IDLE;
  provider_key(KEY_F5,true);
  assert(op == API_STATUS);
  inventory("S\t1\t1\t1\thttp://192.0.2.9:17866/v1");
  assert(!api_load.valid);
  stop_worker();
  struct ControlRect refresh = api_refresh_button(w);
  provider_tap(refresh.x+8,refresh.y+8,w,h);
  assert(op == API_STATUS);
  stop_worker();
  op = API_KEY;
  inventory("K\t0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
  assert(strlen(api_key) == 64 && !line[0]);
  op = IDLE;
  provider_key(KEY_TAB,true);
  assert(api_control == API_COPY_URL && !strcmp(provider_copy_text(), api_url));
  provider_key(KEY_ENTER,true);
  assert(copied == 1);
  provider_key(KEY_TAB,true);
  assert(api_control == API_REVEAL_KEY && !provider_copy_text());
  provider_key(KEY_SPACE,true);
  assert(!api_key[0]);
  provider_tap(copy.x+8,copy.y+8,w,h);
  assert(copied == 2 && api_control == API_COPY_URL);
  op = API_STATUS;
  inventory("S\t1\t1\t1\t");
  op = IDLE;
  api_control = API_TOGGLE;
  provider_key(KEY_TAB,true);
  assert(api_control == API_REVEAL_KEY && !provider_copy_text());
  provider_key(KEY_UP,true);
  assert(api_control == API_TOGGLE);
  tap_navigation(w,h);
  assert(page == LOCAL_AI && !api_key[0]);
  phase = T_local_ai_ready;
  local_count = 2;
  local_index = 0;
  local_api_focus = false;
  provider_key(KEY_TAB,true);
  assert(local_api_focus && phase == T_local_ai_ready);
  provider_key(KEY_ENTER,true);
  assert(page == LOCAL_API && op == API_STATUS);
  stop_worker();
  tap_navigation(w,h);
  assert(page == LOCAL_AI && phase == T_local_ai_ready);
  strata_available = true;
  local_count = 1;
  local_index = 0;
  strcpy(local_models[0].id, "inkling-2-mini");
  assert(strata_visible() && !strata_enabled());
  provider_tap(strata.x + strata.w / 2, strata.y + strata.h / 2, w, h);
  assert(op == STRATA_ON && strata_focus && !provider_close());
  stop_worker();
  strata_preference = true;
  strata_focus = local_api_focus = false;
  provider_key(KEY_TAB,true);
  provider_key(KEY_TAB,true);
  assert(strata_focus && !local_api_focus);
  provider_key(KEY_SPACE,true);
  assert(op == STRATA_OFF && !provider_close());
  stop_worker();
  provider_key(KEY_F4,true);
  assert(page==GENERATION && generation_state(0)==T_gen_active);
  assert(generation_state(1)==T_gen_download);
  provider_key(KEY_UP,true);
  assert(gen_index==4 && !strcmp(generation_key(2),"z-image"));
  provider_key(KEY_RIGHT,true);
  assert(gen_index==5 && generation_state(5)==T_gen_download);
  provider_key(KEY_ENTER,true);
  assert(op==GENERATE_MODEL && !strcmp(gen_action,"prepare-alt") && !provider_close());
  stop_worker();
  tap_navigation(w,h);
  assert(page==LOCAL_AI);
  puts("供應商分類、模型翻頁、本地 AI 安裝、Strata 開關、對外 API 與自訂快取路由測試通過");
}
