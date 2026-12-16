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
  assert(offload_state<0 && !budget_cache && !budget_threads && !launch_values[0][0] && !provider_copy_text());
  for (int i=0; i<1000 && op!=IDLE; i++) {
    provider_poll();
    nanosleep(&(struct timespec){.tv_nsec=10000000},NULL);
  }
  assert(op==IDLE && !error && budget_cache==128 && budget_threads<=4);
  assert(offload_state>=0 && !image_limit);
  assert(strstr(provider_copy_text(),"\"image_offload_limit_mib\":0"));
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
    assert(text_width(tr(T_local_ai_image_limit))<=WIDTH/2-32);
    assert(text_width(tr(T_gpu_vram_capacity))<=WIDTH/2-40);
    assert(text_width("16384 / 24576 MiB")<=WIDTH/2-32);
    for (int i=1;i<=3;i++) assert(text_width(tr(image_limits[i].caption))<=WIDTH/2-40);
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
  choose(IMAGE_CHOICE);
  image_index=1;
  assert(budget_visible() && !api_entry_visible());
  for (unsigned lang=0;lang<UI_LANGUAGE_COUNT;lang++) {
    desktop_set_language(lang);
    struct ControlRect info=budget_entry(WIDTH);
    assert(text_width(kind_label(IMAGE_CHOICE))<info.x-28 && info.y+info.h<=48);
    render();
    if (lang%2) provider_key(KEY_F7,true);
    else provider_tap(info.x+8,info.y+8,WIDTH,HEIGHT);
    await_budget();
    provider_key(lang%2 ? KEY_ESCAPE : KEY_F7,true);
    assert(page==LOCAL_IMAGES && image_index==1);
  }
  op=INSTALL_LOCAL;
  assert(!budget_visible());
  page=INFERENCE_INFO;
  op=INFERENCE_BUDGET;
  offload_state=-1;
  budget_cache=0;
  strcpy(line,"1536 3 0 4 -");
  used=strlen(line);
  result_line();
  assert(budget_threads==3 && budget_cache==1536 && !error);
  assert(!strcmp(launch_values[0],"0") && !strcmp(launch_values[1],"4") && !strcmp(launch_values[2],"-"));
  strcpy(line,"I available 8192");
  used=strlen(line);
  result_line();
  assert(!error && image_limit==8192 && offload_state==0);
  op=IDLE;
  assert(strstr(provider_copy_text(),"\"image_offload_limit_mib\":8192"));
  op=INFERENCE_BUDGET;
  result_line();
  assert(error==T_monitor_unavailable);
  error=0;
  strcpy(line,"P 0 qwen4 + ernie-image-turbo-unfiltered-q8");
  used=strlen(line);
  result_line();
  assert(!error && !pool_busy && !strcmp(pool_free,"0") && strstr(pool_models,"ernie"));
  assert(!pool_total[0]);
  pool_models[0]=pool_free[0]=0;
  for (const char **bad=(const char *[]){"P 1/0 x","P 3/2 x","P -/10 x","P /2 x",
       "P 1/4294967296 x","P 1/2/3 x","P 4/ x",NULL};*bad;bad++) {
    strcpy(line,*bad);
    used=strlen(line);
    result_line();
    assert(error==T_monitor_unavailable && !pool_models[0]);
    error=0;
  }
  strcpy(line,"P 0/24576 qwen4 + ernie");
  used=strlen(line);
  result_line();
  assert(!error && !strcmp(pool_free,"0") && !strcmp(pool_total,"24576"));
  op=IDLE;
  for (unsigned lang=0;lang<UI_LANGUAGE_COUNT;lang++) {
    desktop_set_language(lang);
    render();
  }
  op=INFERENCE_BUDGET;
  pool_models[0]=pool_free[0]=pool_total[0]=0;
  offload_state=-1;
  for (const char **s=(const char *[]){"I pressure 1","I available 0","I reserve -1",
       "I unknown 18446744073709551616","I invalid 0","I pressure 0 extra",NULL};*s;s++) {
    strcpy(line,*s);
    used=strlen(line);
    result_line();
    assert(error==T_monitor_unavailable && offload_state<0);
    error=0;
  }
  strcpy(line,"P busy");
  used=strlen(line);
  result_line();
  assert(!error && pool_busy && !pool_models[0]);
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
