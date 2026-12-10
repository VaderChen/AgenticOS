#undef NDEBUG
#include "../linux/clipboard.h"
#include "../kernel/messages.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static unsigned history_calls, summary_calls;
static void history_notice(uint32_t topic,uint64_t changes) {
  assert(topic == DESKTOP_CONTENT_CHANGED && changes == DESKTOP_CLIPBOARD_ENTRIES);
  ++history_calls;
}
static void summary_notice(uint32_t topic,uint64_t changes) {
  assert(topic == DESKTOP_CONTENT_CHANGED && changes == DESKTOP_CLIPBOARD_SUMMARY);
  ++summary_calls;
}
static void check_delivery(unsigned history,unsigned summary) {
  const struct DesktopSubscription subscriptions[] = {
    {DESKTOP_CONTENT_CHANGED,DESKTOP_CLIPBOARD_ENTRIES,history_notice},
    {DESKTOP_CONTENT_CHANGED,DESKTOP_CLIPBOARD_SUMMARY,summary_notice},
  };
  desktop_messages_deliver(subscriptions,2);
  assert(history_calls == history && summary_calls == summary);
}

static void check_pins(void) {
  clipboard_history_enable(true);
  clipboard_copy("釘選甲");
  clipboard_copy("釘選乙");
  clipboard_copy("短期文字");
  assert(clipboard_history_set_pinned(2,true));
  assert(clipboard_history_set_pinned(2,true));
  assert(!clipboard_history_set_pinned(0,true));
  assert(!clipboard_history_set_pinned(CLIPBOARD_HISTORY_LIMIT,true));
  assert(clipboard_history_pinned_count()==2);
  assert(!strcmp(clipboard_history_text(0),"釘選甲"));
  assert(!strcmp(clipboard_history_text(1),"釘選乙"));
  uint64_t revision = clipboard_history_revision();
  assert(clipboard_history_restore(1));
  assert(clipboard_history_revision()==revision);
  char pasted[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(pasted) && !strcmp(pasted,"釘選乙"));
  for (unsigned i=0;i<CLIPBOARD_HISTORY_LIMIT;i++) {
    char text[16];
    snprintf(text,sizeof text,"recopy %u",i);
    clipboard_copy(text);
  }
  assert(clipboard_history_count()==CLIPBOARD_HISTORY_LIMIT);
  assert(!strcmp(clipboard_history_text(0),"釘選甲"));
  assert(!strcmp(clipboard_history_text(1),"釘選乙"));
  for (size_t i=2;i<CLIPBOARD_HISTORY_LIMIT;i++) assert(clipboard_history_set_pinned(i,true));
  clipboard_copy("容量已滿也可貼上");
  assert(clipboard_history_pinned_count()==CLIPBOARD_HISTORY_LIMIT);
  assert(clipboard_paste(pasted) && !strcmp(pasted,"容量已滿也可貼上"));
  assert(clipboard_history_set_pinned(1,false));
  assert(!strcmp(clipboard_history_text(CLIPBOARD_HISTORY_LIMIT-1),"釘選乙"));
  clipboard_copy("再次記錄");
  assert(!strcmp(clipboard_history_text(CLIPBOARD_HISTORY_LIMIT-1),"再次記錄"));
  clipboard_history_clear_unpinned();
  assert(clipboard_history_count()==CLIPBOARD_HISTORY_LIMIT-1);
  clipboard_history_remove(0);
  assert(clipboard_history_pinned_count()==CLIPBOARD_HISTORY_LIMIT-2);
  assert(clipboard_history_count()==CLIPBOARD_HISTORY_LIMIT-2);
  clipboard_history_enable(false);
  assert(!clipboard_history_count() && !clipboard_history_pinned_count());
}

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
  check_delivery(1,1);
  for (unsigned i = 0; i <= CLIPBOARD_HISTORY_LIMIT; ++i) {
    char number[16];
    snprintf(number,sizeof number,"item %u",i);
    clipboard_copy(number);
  }
  assert(clipboard_history_count() == CLIPBOARD_HISTORY_LIMIT);
  assert(!strcmp(clipboard_history_text(CLIPBOARD_HISTORY_LIMIT-1),"item 1"));
  check_delivery(2,2);
  clipboard_copy("item 1");
  check_delivery(3,2);
  clipboard_copy("item 1");
  check_delivery(3,2);
  assert(clipboard_history_count() == CLIPBOARD_HISTORY_LIMIT);
  assert(!strcmp(clipboard_history_text(0),"item 1"));
  assert(clipboard_history_restore(1));
  assert(clipboard_paste(pasted) && !strcmp(pasted,clipboard_history_text(0)));
  clipboard_history_remove(0);
  assert(clipboard_history_count() == CLIPBOARD_HISTORY_LIMIT-1);
  assert(!clipboard_history_restore(CLIPBOARD_HISTORY_LIMIT));
  check_delivery(4,3);
  clipboard_history_enable(false);
  assert(!clipboard_history_enabled() && clipboard_history_count() == 0);
  assert(clipboard_paste(pasted));
  check_pins();
  clipboard_history_enable(true);
  clipboard_copy("記錄只在記憶體");
  clipboard_begin_files();
  strcpy(clipboard_files.path,"/tmp/clipboard-file");
  assert(!clipboard_has_text() && !clipboard_paste(pasted));
  clipboard_copy("最後一筆文字");
  assert(!*clipboard_files.path && clipboard_paste(pasted) && !strcmp(pasted,"最後一筆文字"));
  assert(clipboard_history_set_pinned(0,true));
  clipboard_clear();
  assert(!clipboard_history_count() && !clipboard_history_pinned_count());
  assert(!clipboard_has_text());
  assert(!clipboard_paste(pasted));
}
