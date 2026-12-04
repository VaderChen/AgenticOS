#undef NDEBUG
#include "../linux/clipboard.h"
#include <assert.h>
#include <string.h>

int main(void) {
  char pasted[CLIPBOARD_CAPACITY];
  assert(!clipboard_has_text());
  assert(!clipboard_paste(pasted));
  clipboard_copy("剪貼簿 🧪\r\n第二行\x1b");
  assert(clipboard_has_text());
  assert(clipboard_paste(pasted));
  assert(!strcmp(pasted, "剪貼簿 🧪\n第二行"));
  char short_field[5] = "x";
  clipboard_append(short_field, sizeof short_field, "剪貼");
  assert(!strcmp(short_field, "x剪"));
  clipboard_copy("\xc0\xaf" "a\xed\xa0\x80" "b\xf4\x90\x80\x80" "c");
  assert(clipboard_paste(pasted) && !strcmp(pasted, "abc"));
  clipboard_clear();
  assert(!clipboard_has_text());
  assert(!clipboard_paste(pasted));
}
