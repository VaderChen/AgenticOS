#include "../linux/input/ime.h"
#include "../kernel/kernel.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <string.h>

const Hardware hal = {0};

static void check(const char *keys, bool finalize, const char *expected) {
    char text[IME_CANDIDATE_BYTES];
    zhuyin_sentence(keys, text, sizeof text, finalize);
    assert(!strcmp(text, expected));
}

int main(void) {
    check("", false, "");
    check("su3cl", false, "你ㄏㄠ");
    check("su3cl3", true, "你好");
    check("rup wu0 wu0 fu4cp3cl3", true, "今天天氣很好");
    check("up6c;6", true, "銀行");
    check("vu/6jo6", true, "行為");
    check("gj bj4z83", true, "輸入法");
    check("ru", false, "ㄐㄧ");
    check("2era", false, "ㄉㄍㄐㄇ");
    char small[4];
    zhuyin_sentence("su3cl3", small, sizeof small, true);
    assert(!strcmp(small, "你"));
    unsigned choices[16];
    assert(zhuyin_candidates("su3", choices, 16) > 1);
    assert(choices[0] == 0x4f60);
}
