/* 以桌面實際的子程序、按鍵、滑鼠與繪圖路徑驗證推論建議。 */
#undef NDEBUG
#include "../linux/installer/provider-view.c"
#include "../linux/font.h"
#include <assert.h>
#include <time.h>

enum { WIDTH = 480, HEIGHT = 400 };
static uint32_t frame[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
void occlusion_begin(uint32_t *,int,int);
void occlusion_finish(uint32_t *);

static void await_budget(void) {
  assert(page == INFERENCE_INFO && op == INFERENCE_BUDGET);
  assert(!budget_cache && !budget_threads && !launch_values[0][0] && !provider_copy_text());
  for (int i=0; i<1000 && op!=IDLE; i++) {
    provider_poll();
    nanosleep(&(struct timespec){.tv_nsec=10000000},NULL);
  }
  assert(op==IDLE && !error && budget_cache==128 && budget_threads<=4);
}

static void render(void) {
  occlusion_begin(frame, WIDTH, HEIGHT);
  provider_draw(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
  occlusion_finish(pixels);
}

int main(void) {
  assert(linux_font_load("/fonts") >= 2);
  reset();
  page=LOCAL_AI;
  kind=LOCAL_LLM;
  local_count=1;
  strcpy(saved_local,"qwen4-35b-a3b");
  strcpy(local_models[0].alias,"Qwen4");
  runtime_pid=412;
  runtime_start=777;
  for (unsigned lang=0; lang<UI_LANGUAGE_COUNT; ++lang) {
    desktop_set_language(lang);
    struct ControlRect info=budget_entry(WIDTH);
    assert(generation_entry(WIDTH).x+generation_entry(WIDTH).w<info.x);
    assert(info.x+info.w<api_entry(WIDTH).x);
    assert(info.y+info.h<runtime_refresh().y);
    assert(runtime_gpu().y+runtime_gpu().h<LOCAL_TOP);
    assert(text_width(tr(T_local_ai_budget)) < budget_copy(WIDTH).x-28);
    assert(budget_copy(WIDTH).x+budget_copy(WIDTH).w < budget_refresh(WIDTH).x);
    render();
    if (lang%2) provider_key(KEY_F7,true);
    else provider_tap(info.x+9,info.y+9,WIDTH,HEIGHT);
    await_budget();
    assert(strstr(provider_copy_text(),"\"cache_ram_mib\":128"));
    if (!budget_threads) assert(strstr(provider_copy_text(),"\"threads\":null"));
    render();
    if (lang%2) {
      struct ControlRect refresh=budget_refresh(WIDTH);
      provider_tap(refresh.x+8,refresh.y+8,WIDTH,HEIGHT);
    } else provider_key(KEY_F5,true);
    await_budget();
    provider_key(lang%2 ? KEY_ESCAPE : KEY_F7,true);
    assert(page==LOCAL_AI && runtime_pid==412 && runtime_start==777 && !local_index);
  }
  page=INFERENCE_INFO;
  op=INFERENCE_BUDGET;
  budget_cache=0;
  strcpy(line,"1536 3 0 4 -");
  used=strlen(line);
  result_line();
  assert(budget_threads==3 && budget_cache==1536 && !error);
  assert(!strcmp(launch_values[0],"0") && !strcmp(launch_values[1],"4") && !strcmp(launch_values[2],"-"));
  op=IDLE;
  render();
  assert(!strcmp(provider_copy_text(),"{\"cache_ram_mib\":1536,\"threads\":3}"));
  op=INFERENCE_BUDGET;
  result_line();
  assert(error==T_monitor_unavailable);
  error=budget_cache=0;
  strcpy(line,"128 2 12345678901 3 4");
  used=strlen(line);
  result_line();
  assert(error==T_monitor_unavailable && !budget_cache);
  puts("推論建議四語繪圖、鍵鼠操作、重新整理與資料驗證通過");
}
