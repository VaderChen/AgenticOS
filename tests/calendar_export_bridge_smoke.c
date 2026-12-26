/* 檢查日曆匯出的選檔範圍與輔助程式參數，測試不接觸實際使用者行程。 */
#undef NDEBUG
#define webview_editor_reply capture_reply
#include "../linux/apps/app-document.c"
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
void file_picker_open(enum WinId owner,const char *dir,const char *ext,FilePickerChoice callback,void *context){
  assert(owner==content_window(1) && !strcmp(dir,".") && !strcmp(ext,"ics") && !context);
  pick=callback;
}
void file_picker_save(enum WinId owner,const char *dir,const char *name,unsigned title,FilePickerChoice callback,void *context){
  assert(owner==content_window(1) && !strcmp(dir,".") && !strcmp(name,"Calendar.ics"));
  assert(title==T_picker_save_document && !context);
  pick=callback;
}
pid_t desktop_start_office_read(char *const args[],int *out,int cache){
  (void)args; (void)out; (void)cache;
  assert(false);
  return -1;
}
pid_t desktop_start_helper(const char *path,char *const args[],int *output,bool merge){
  assert(!strcmp(path,"/opt/agenticos/agenticos") && !merge);
  if (launches==4) assert(!strcmp(args[1],"--inventory-ui") && !args[2]);
  else if (launches==3) {
    assert(!strcmp(args[1],"--calendar-import") && !strcmp(args[2],"read"));
    assert(!strcmp(args[3],"/tmp/day.ICS") && !args[4] && !ds->doc.input);
  } else if (launches==2) assert(!strcmp(args[1],"--tasks-ui") && !args[2]);
  else if (launches==1) assert(!strcmp(args[1],"--contacts-ui") && !args[2]);
  else assert(!strcmp(args[1],"--calendar-ics") && !strcmp(args[2],"/tmp/day.ics") && !args[3]);
  if (launches!=3) assert(!strcmp(ds->doc.input,"{}"));
  *output=open("/dev/null",O_RDWR);
  assert(*output>=0);
  launches++;
  return 123;
}
int main(void){
  app_document_bind(1);
  app_document_daily_request(7,"ics\n{}",DAILY_CALENDAR);
  assert(pick && !launches);
  pick("/tmp/day.txt",NULL);
  assert(!strcmp(response,"{\"error\":\"extension\"}") && !launches && !app_document_busy());
  app_document_daily_request(7,"ics\n{}",DAILY_CALENDAR);
  locked=true;
  pick("/tmp/day.ics",NULL);
  assert(!launches && !app_document_busy());
  locked=false;
  app_document_daily_request(7,"ics\n{}",DAILY_CALENDAR);
  pick("/tmp/day.ics",NULL);
  assert(launches==1 && ds->doc.operation==CALENDAR_SAVE);
  ds->doc.worker=0;
  ds->doc.output=strdup("{\"saved\":true}");
  ds->doc.received=strlen(ds->doc.output);
  result();
  assert(created==1 && !app_document_busy() && !strcmp(response,"{\"saved\":true}"));
  locked=true;
  app_document_daily_request(7,"{}",DAILY_CONTACTS);
  assert(launches==1 && !app_document_busy());
  locked=false;
  app_document_daily_request(7,"{}",DAILY_CONTACTS);
  assert(launches==2 && ds->doc.operation==CONTACTS);
  ds->doc.worker=0;
  ds->doc.output=strdup("{\"total\":0}");
  ds->doc.received=strlen(ds->doc.output);
  result();
  assert(!app_document_busy() && !strcmp(response,"{\"total\":0}"));
  locked=true;
  app_document_daily_request(7,"{}",DAILY_TASKS);
  assert(launches==2 && !app_document_busy());
  locked=false;
  app_document_daily_request(7,"{}",DAILY_TASKS);
  assert(launches==3 && ds->doc.operation==TASKS);
  ds->doc.worker=0;
  ds->doc.output=strdup("{\"tasks\":[]}");
  ds->doc.received=strlen(ds->doc.output);
  result();
  assert(!app_document_busy() && !strcmp(response,"{\"tasks\":[]}"));
  app_document_daily_request(7,"ics-open",DAILY_CALENDAR);
  assert(ds->doc.operation==PICK_CALENDAR_OPEN && launches==3);
  pick("/tmp/day.txt",NULL);
  assert(!app_document_busy() && !strcmp(response,"{\"error\":\"extension\"}"));
  app_document_daily_request(7,"ics-open",DAILY_CALENDAR);
  locked=true;
  pick("/tmp/day.ics",NULL);
  assert(!app_document_busy() && launches==3);
  locked=false;
  app_document_daily_request(7,"ics-open",DAILY_CALENDAR);
  pick("/tmp/day.ICS",NULL);
  assert(ds->doc.operation==CALENDAR_OPEN && launches==4);
  ds->doc.worker=0;
  ds->doc.output=strdup("{\"icalendar\":\"data\"}");
  ds->doc.received=strlen(ds->doc.output);
  result();
  assert(!app_document_busy() && created==1 && !strcmp(response,"{\"icalendar\":\"data\"}"));
  locked=true;
  app_document_daily_request(7,"{}",DAILY_INVENTORY);
  assert(launches==4 && !app_document_busy());
  locked=false;
  app_document_daily_request(7,"{}",DAILY_INVENTORY);
  assert(launches==5 && ds->doc.operation==INVENTORY);
  ds->doc.worker=0;
  ds->doc.output=strdup("{\"items\":[]}");
  ds->doc.received=strlen(ds->doc.output);
  result();
  assert(!app_document_busy() && !strcmp(response,"{\"items\":[]}"));
  puts("物品庫存、日曆匯入與匯出、聯絡人與待辦參數、鎖屏與回覆通過");
}
