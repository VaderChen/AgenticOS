/* 檢查日曆匯出的選檔範圍與輔助程式參數，測試不接觸實際使用者行程。 */
#undef NDEBUG
#define webview_editor_reply capture_reply
#include "../linux/app-document.c"
#undef webview_editor_reply
#include <assert.h>

static FilePickerChoice pick;
static bool locked;
static unsigned launches, created;
static uint64_t clock_ms(void){return 1;}
const Hardware hal={.millis=clock_ms};
bool screen_guard_active(void){return locked;}
bool power_waiting(void){return false;}
void files_text_created(const char *path){assert(!strcmp(path,"/tmp/day.ics"));created++;}
void files_text_saved(const char *path){(void)path;assert(0);}
static char response[128];
void capture_reply(unsigned id,const char *text){
  assert(id==7 && strlen(text)<sizeof response);
  strcpy(response,text);
}
void file_picker_save(enum WinId owner,const char *dir,const char *name,unsigned title,FilePickerChoice callback,void *context){
  assert(owner==content_window(1) && !strcmp(dir,".") && !strcmp(name,"Calendar.ics"));
  assert(title==T_picker_save_document && !context);
  pick=callback;
}
pid_t desktop_start_helper(const char *path,char *const args[],int *output,bool merge){
  assert(!strcmp(path,"/opt/agenticos/agenticos") && !merge);
  assert(!strcmp(args[1],"--calendar-ics") && !strcmp(args[2],"/tmp/day.ics") && !args[3]);
  assert(!strcmp(ds->doc.input,"{}"));
  *output=open("/dev/null",O_RDWR);
  assert(*output>=0);
  launches++;
  return 123;
}
int main(void){
  app_document_bind(1);
  app_document_daily_request(7,"ics\n{}",false);
  assert(pick && !launches);
  pick("/tmp/day.txt",NULL);
  assert(!strcmp(response,"{\"error\":\"extension\"}") && !launches && !app_document_busy());
  app_document_daily_request(7,"ics\n{}",false);
  locked=true;
  pick("/tmp/day.ics",NULL);
  assert(!launches && !app_document_busy());
  locked=false;
  app_document_daily_request(7,"ics\n{}",false);
  pick("/tmp/day.ics",NULL);
  assert(launches==1 && ds->doc.operation==CALENDAR_SAVE);
  ds->doc.worker=0;
  ds->doc.output=strdup("{\"saved\":true}");
  ds->doc.received=strlen(ds->doc.output);
  result();
  assert(created==1 && !app_document_busy() && !strcmp(response,"{\"saved\":true}"));
  puts("日曆選檔、鎖屏取消、匯出參數及檔案通知通過");
}
