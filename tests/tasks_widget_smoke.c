/* 檢查待辦摘要生命週期與原清單按鈕邊界。 */
#undef NDEBUG
#include "../linux/shell/desktop-design.c"
#include <assert.h>
static unsigned paints;
void desktop_invalidate(void){paints++;}
static void snapshot(const char *text){
  widget_job.bytes=strlen(text);
  strcpy(widget_job.output,text);
  widget_job_result();
}
int main(void){
  snapshot("recent\tA\ntasks\t2  核對文件\nnext\t開會\nevent\t13:30\t下午茶\n");
  assert(!strcmp(widget_data.task_summary,"2  核對文件") && widget_data.count==1);
  assert(!strcmp(widget_data.next_event,"開會"));
  snapshot("rate\t30\t2026-12-19\n");
  assert(!strcmp(widget_data.task_summary,"2  核對文件"));
  snapshot("recent\tB\n");
  assert(!widget_data.task_summary[0] && !widget_data.count && paints==3);
  struct ControlRect box={25,17,240,150};
  struct ControlRect link=widget_tasks_link(box),file=widget_button(box,0),tasks=widget_button(box,1);
  assert(file.x+file.w<=link.x && tasks.x>=link.x && link.x+link.w>=tasks.x+tasks.w);
  assert(link.x+link.w<=box.x+box.w && link.y+link.h<=box.y+box.h);
  char row[160]="[ ] 個人記事";
  assert(!widget_todo_mark(row,true) && widget_todo_mark(row,false));
  puts("待辦摘要、快照清除、按鍵範圍與原有文字清單勾選通過");
}
