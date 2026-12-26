/* 驗證設定檔讀取不會將報表匯出路徑改成設定檔所在目錄。 */
#undef NDEBUG
#define webview_editor_reply capture_editor_reply
#include "../linux/apps/app-document.c"
#undef webview_editor_reply
#include <assert.h>

void files_text_created(const char *path) { (void)path; assert(0); }
void files_text_saved(const char *path) { (void)path; assert(0); }
static char received[256];
void capture_editor_reply(unsigned id,const char *text) {
  assert(id==12 && strlen(text)<sizeof received);
  strcpy(received,text);
}

static void deliver(enum Operation op,const char *wire) {
  ds->doc.operation=op;
  ds->doc.request=12;
  ds->doc.output=strdup(wire);
  assert(ds->doc.output);
  ds->doc.received=strlen(wire);
  result();
  assert(!app_document_busy());
}

int main(void) {
  deliver(READ_TABLE,"T\t123\t0\n2f612e637376\na.csv\nA,B");
  assert(!strcmp(received,"D\ta.csv\nA,B"));
  deliver(READ_QUERY,"T\tabc\t1\n2f622e6a736f6e\nb.json\n{\"header\":true}");
  assert(!strcmp(received,"D\tb.json\n{\"header\":true}"));
  assert(!strcmp(ds->doc.path,"/a.csv") && !strcmp(ds->doc.name,"a.csv"));
  assert(!strcmp(app_document_basename(0),"a.csv"));
  app_document_bind(1);
  strcpy(ds->doc.path,"/folder/另一份.csv");
  assert(!strcmp(app_document_basename(1),"另一份.csv"));
  assert(!strcmp(app_document_basename(0),"a.csv"));
  app_document_bind(0);
  assert(!strcmp(ds->doc.version,"123") && ds->doc.format=='0');
  deliver(READ_QUERY,"E\tinvalid");
  assert(!strcmp(received,"E\tinvalid") && !strcmp(ds->doc.path,"/a.csv"));
  deliver(READ_QUERY,"T\t123\t0\nzz\nb.json\n{}");
  assert(!strcmp(received,"E\tio") && !strcmp(ds->doc.path,"/a.csv"));
  puts("表格工具設定載入、原始路徑與版本保留、讀取失敗通過");
  return 0;
}
