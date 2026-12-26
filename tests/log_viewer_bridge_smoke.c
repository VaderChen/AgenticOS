/* 驗證原生選檔範圍、重新讀取及鎖屏，不接觸使用者的日誌。 */
#undef NDEBUG
#define webview_editor_reply capture_reply
#include "../linux/apps/app-document.c"
#undef webview_editor_reply
#include <assert.h>

static FilePickerChoice pick;
static bool locked,hidden,other;
enum WinId app_view_owner(void){return content_window(1);}
enum WinId window_focus(void){return other ? WIN_MEDIA : app_view_owner();}
bool window_content_visible(enum WinId id){return !hidden && id==app_view_owner();}
static unsigned launches;
static uint64_t clock_ms(void){return 1;}
const Hardware hal={.millis=clock_ms};
bool screen_guard_active(void){return locked;}
bool power_waiting(void){return false;}
void files_text_created(const char *path){(void)path;assert(0);}
void files_text_saved(const char *path){(void)path;assert(0);}
static char response[128];
void capture_reply(unsigned id,const char *text){
  assert(id==7 && strlen(text)<sizeof response);
  strcpy(response,text);
}
void file_picker_open(enum WinId owner,const char *dir,const char *ext,FilePickerChoice callback,void *context){
  assert(owner==content_window(1) && !strcmp(dir,".") && (ds->doc.operation==PICK_STORAGE ? !ext : !strcmp(ext,"*")) && !context);
  pick=callback;
}
pid_t desktop_start_office_read(char *const args[],int *out,int cache){
  (void)args;(void)out;(void)cache;assert(0);
}
pid_t desktop_start_helper(const char *path,char *const args[],int *output,bool merge){
  assert(!merge);
  if(ds->doc.operation==PROMPT_REQUEST || ds->doc.operation==ANALYSIS_REQUEST){
    assert(!strcmp(path,"/opt/agenticos/agenticos") && !strcmp(args[1],"--local-tool"));
    assert(!strcmp(args[2],ds->doc.operation==ANALYSIS_REQUEST ? "--analysis-request" : "--prompt-request") && !args[3]);
    assert(ds->doc.length==2 && !strcmp(ds->doc.input,"{}"));
  }else if(ds->doc.operation==FRAME_TRANSFER){
    assert(!strcmp(path,"/opt/agenticos/agenticos") && !strcmp(args[1],"--render-performance"));
    assert(!strcmp(args[2],"--json") && !args[3]);
  }else if(ds->doc.operation==STORAGE_LIST){
    assert(!strcmp(path,"/opt/agenticos/agenticos") && !strcmp(args[1],"--storage-report"));
    assert(!strcmp(args[2],"--inventory") && !strcmp(args[3],"/tmp/測試 資料") && !args[4]);
  }else if(ds->doc.operation==LOG_FILE){
    assert(!args[4]);
    assert(!strcmp(path,"/opt/agenticos/agenticos") && !strcmp(args[1],"--log-tail"));
    assert(!strcmp(args[2],"/tmp/服務.log") && !strcmp(args[3],"100"));
  }else{
    assert(!args[4]);
    assert(!strcmp(path,MONITOR_CLI_PATH) && !strcmp(args[1],"system-log"));
    assert(!strcmp(args[2],"100") && !strcmp(args[3],"--json"));
  }
  *output=open("/dev/null",O_RDWR);
  assert(*output>=0);
  launches++;
  return 123;
}
static void finish_read(void){
  ds->doc.worker=0;
  ds->doc.output=strdup("{\"exit_code\":0}");
  ds->doc.received=strlen(ds->doc.output);
  result();
  assert(!app_document_busy() && !strcmp(response,"{\"exit_code\":0}"));
}
int main(void){
  app_document_bind(1);
  app_document_log_request(7,"log-refresh");
  app_document_log_request(7,"log-open\n/tmp/path");
  assert(!pick && !launches && !app_document_busy());
  app_document_log_request(7,"log-open");
  assert(pick);
  locked=true;
  pick("/tmp/服務.log",NULL);
  assert(!launches && !app_document_busy());
  locked=false;
  app_document_log_request(7,"log-open");
  pick("/tmp/服務.log",NULL);
  assert(launches==1);
  finish_read();
  app_document_log_request(7,"log-refresh");
  assert(launches==2);
  finish_read();
  app_document_log_request(7,"log-system");
  assert(launches==3);
  finish_read();
  app_document_log_request(7,"log-refresh");
  assert(launches==3 && !app_document_busy());
  locked=true;
  app_document_frame_request(7);
  assert(launches==3 && !app_document_busy());
  locked=false;
  app_document_frame_request(7);
  assert(launches==4 && app_document_busy());
  finish_read();
  for(unsigned mode=0;mode<2;mode++){
    for(int i=0;i<5;i++){
      locked=i==0; other=i==1; hidden=i==2;
      app_document_local_request(7,i==3?"":"{}",mode);
      assert(launches==4+mode+(i==4));
    }
    assert(app_document_busy());
    assert(ds->doc.operation==(mode ? ANALYSIS_REQUEST : PROMPT_REQUEST));
    finish_read();
  }
  for(int i=0;i<4;i++){
    app_document_storage_request(7);
    assert(ds->doc.operation==PICK_STORAGE);
    locked=i==0; hidden=i==1;
    pick(i==2?"relative":"/tmp/測試 資料",NULL);
    assert(launches==6+(i==3));
    locked=hidden=false;
  }
  finish_read();
  puts("容量清單、範本前景權限與固定命令、同步畫格取樣、日誌選檔、拒絕注入、鎖屏、重新讀取及切換來源通過");
}
