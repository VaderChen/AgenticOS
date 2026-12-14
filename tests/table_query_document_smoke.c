/* 驗證設定檔讀取不會將報表匯出路徑改成設定檔所在目錄。 */
#undef NDEBUG
#define webview_editor_reply capture_editor_reply
#include "../linux/app-document.c"
#undef webview_editor_reply
#include <assert.h>

static char received[256];
void capture_editor_reply(unsigned id,const char *text) {
  assert(id==12 && strlen(text)<sizeof received);
  strcpy(received,text);
}

static void deliver(enum Operation op,const char *wire) {
  doc.operation=op;
  doc.request=12;
  doc.output=strdup(wire);
  assert(doc.output);
  doc.received=strlen(wire);
  result();
  assert(!app_document_busy());
}

int main(void) {
  deliver(READ_TABLE,"T\t123\t0\n2f612e637376\na.csv\nA,B");
  assert(!strcmp(received,"D\ta.csv\nA,B"));
  deliver(READ_QUERY,"T\tabc\t1\n2f622e6a736f6e\nb.json\n{\"header\":true}");
  assert(!strcmp(received,"D\tb.json\n{\"header\":true}"));
  assert(!strcmp(doc.path,"/a.csv") && !strcmp(doc.name,"a.csv"));
  assert(!strcmp(doc.version,"123") && doc.format=='0');
  deliver(READ_QUERY,"E\tinvalid");
  assert(!strcmp(received,"E\tinvalid") && !strcmp(doc.path,"/a.csv"));
  deliver(READ_QUERY,"T\t123\t0\nzz\nb.json\n{}");
  assert(!strcmp(received,"E\tio") && !strcmp(doc.path,"/a.csv"));
  puts("表格工具設定載入、原始路徑與版本保留、讀取失敗通過");
  return 0;
}
