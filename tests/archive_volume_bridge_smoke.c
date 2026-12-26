/* 模擬選檔與工作程序，實際走壓縮檔管理員的原生請求與回覆。 */
#undef NDEBUG
#define webview_editor_reply capture_reply
#include "../linux/apps/app-document.c"
#undef webview_editor_reply
#include <assert.h>

static FilePickerChoices pick;
static void *context;
static bool locked;
static unsigned launches,created;
static char response[128];
static uint64_t clock_ms(void){return 1;}
const Hardware hal={.millis=clock_ms};
bool screen_guard_active(void){return locked;}
bool power_waiting(void){return false;}
void files_text_created(const char *path){assert(!strcmp(path,"/tmp/Backup"));created++;}
void files_text_saved(const char *path){(void)path;assert(0);}
void capture_reply(unsigned id,const char *text){
  assert(id==7 && strlen(text)<sizeof response);
  strcpy(response,text);
}
void file_picker_open(enum WinId owner,const char *dir,const char *ext,FilePickerChoice callback,void *ctx){
  (void)owner;(void)dir;(void)ext;(void)callback;(void)ctx;assert(0);
}
void file_picker_open_many(enum WinId owner,const char *dir,const char *ext,size_t count,FilePickerChoices cb,void *ctx){
  assert(owner==content_window(1) && !strcmp(dir,".") && !strcmp(ext,"*") && count==64);
  pick=cb;context=ctx;
}
pid_t desktop_start_office_read(char *const args[],int *out,int cache){
  (void)args;(void)out;(void)cache;assert(0);
}
pid_t desktop_start_helper(const char *path,char *const args[],int *output,bool merge){
  assert(!merge && !strcmp(path,"/opt/agenticos/agenticos") && !strcmp(args[1],"--files"));
  assert(ds->doc.operation==ARCHIVE_PACK);
  assert(!strcmp(args[2],"zip-volumes") && !strcmp(args[3],"4700"));
  assert(!strcmp(args[4],"/tmp/測試 A") && !strcmp(args[5],"/tmp/B") && !args[6]);
  *output=open("/dev/null",O_RDWR);
  assert(*output>=0);
  launches++;
  return 123;
}
int main(void){
  app_document_bind(1);
  const char *invalid[]={"volumes 0","volumes -1","volumes 4294967296","volumes ","volumes 500\n/tmp/file"};
  for(size_t i=0;i<sizeof invalid/sizeof *invalid;i++){
    app_document_archive_request(7,invalid[i],NULL);
    assert(!pick && !app_document_busy() && !strcmp(response,"E\tinvalid"));
  }
  const char *names[]={"測試 A","B"};
  app_document_archive_request(7,"volumes 4700",NULL);
  assert(pick);
  locked=true;
  pick("/tmp",names,2,context);
  assert(!launches && !app_document_busy());
  locked=false;
  app_document_archive_request(7,"volumes 4700",NULL);
  const char *bad[]={"../B"};
  pick("/tmp",bad,1,context);
  assert(!launches && !app_document_busy());
  app_document_archive_request(7,"volumes 4700",NULL);
  pick("/tmp",names,2,context);
  assert(launches==1);
  ds->doc.worker=0;
  ds->doc.output=strdup("/tmp/Backup\n");
  ds->doc.received=strlen(ds->doc.output);
  result();
  assert(!app_document_busy() && created==1 && !strcmp(response,"/tmp/Backup"));
}
