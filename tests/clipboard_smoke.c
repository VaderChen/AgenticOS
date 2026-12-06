#undef NDEBUG
#include "../linux/clipboard.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
  char pasted[CLIPBOARD_CAPACITY];
  assert(!clipboard_has_text());
  assert(!clipboard_paste(pasted));
  clipboard_copy("剪貼簿 🧪\r\n第二行\x1b");
  assert(clipboard_has_text());
  assert(clipboard_paste(pasted));
  assert(!strcmp(pasted, "剪貼簿 🧪\n第二行"));
  assert(!clipboard_history_enabled() && clipboard_history_count() == 0);
  char short_field[5] = "x";
  clipboard_append(short_field, sizeof short_field, "剪貼");
  assert(!strcmp(short_field, "x剪"));
  clipboard_copy("\xc0\xaf" "a\xed\xa0\x80" "b\xf4\x90\x80\x80" "c");
  assert(clipboard_paste(pasted) && !strcmp(pasted, "abc"));

  clipboard_history_enable(true);
  assert(clipboard_history_count() == 0);
  for (unsigned i = 0; i <= CLIPBOARD_HISTORY_LIMIT; ++i) {
    char number[16];
    snprintf(number,sizeof number,"item %u",i);
    clipboard_copy(number);
  }
  assert(clipboard_history_count() == CLIPBOARD_HISTORY_LIMIT);
  assert(!strcmp(clipboard_history_text(CLIPBOARD_HISTORY_LIMIT-1),"item 1"));
  clipboard_copy("item 1");
  assert(clipboard_history_count() == CLIPBOARD_HISTORY_LIMIT);
  assert(!strcmp(clipboard_history_text(0),"item 1"));
  assert(clipboard_history_restore(1));
  assert(clipboard_paste(pasted) && !strcmp(pasted,clipboard_history_text(0)));
  clipboard_history_remove(0);
  assert(clipboard_history_count() == CLIPBOARD_HISTORY_LIMIT-1);
  assert(!clipboard_history_restore(CLIPBOARD_HISTORY_LIMIT));
  clipboard_history_enable(false);
  assert(!clipboard_history_enabled() && clipboard_history_count() == 0);
  assert(clipboard_paste(pasted));
  clipboard_history_enable(true);
  clipboard_copy("記錄只在記憶體");
  clipboard_begin_files();
  strcpy(clipboard_files.path,"/tmp/clipboard-file");
  assert(!clipboard_has_text() && !clipboard_paste(pasted));
  clipboard_copy("最後一筆文字");
  assert(!*clipboard_files.path && clipboard_paste(pasted) && !strcmp(pasted,"最後一筆文字"));
  clipboard_clear();
  assert(clipboard_history_count() == 0);
  assert(!clipboard_has_text());
  assert(!clipboard_paste(pasted));
}
