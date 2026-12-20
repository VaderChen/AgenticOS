/* 在原生對話的繪製範圍內驗證滾輪方向、邊界與無效重繪。 */
#undef NDEBUG
#include "../kernel/desktop.c"
#include <assert.h>
int main(void) {
    chat_scroll_top = 54;
    chat_scroll_bottom = 510;
    chat_scroll_max = 203;
    chat_history_overflow = true;
    dirty = false;
    chat_history_wheel(53,-3,24);
    chat_history_wheel(510,-3,24);
    chat_history_wheel(150,3,24);
    assert(!dirty && scroll == 0);
    chat_history_wheel(54,-3,24);
    assert(dirty && scroll == 72);
    chat_paging.older = chat_paging.newer = true;
    assert(chat_history_wheel(509,-12,24) == CHAT_PAGE_DIRECTIONS);
    assert(scroll == 203);
    dirty = false;
    assert(chat_history_wheel(300,-3,24) == CHAT_PAGE_OLDER);
    assert(!dirty);
    chat_history_wheel(300,3,24);
    assert(dirty && scroll == 131);
    chat_history_wheel(300,100,24);
    assert(scroll == 0);
    chat_bar = scroll_bar((struct ControlRect){800,54,18,456},659,456,203);
    assert(!chat_bar_pointer(799,100,true,0));
    assert(chat_bar_pointer(808,500,true,1) && chat_bar_input.dragging);
    assert(chat_bar_pointer(100,-100,true,2) && scroll == 203);
    assert(chat_bar_pointer(0,600,false,3) && scroll == 0 && !chat_bar_input.dragging);
    assert(chat_bar_pointer(810,56,true,4) && scroll == 203);
    assert(chat_bar_pointer(810,56,false,5) && !chat_bar_input.dragging);
    scroll = 0;
    chat_history_overflow = false;
    assert(chat_history_wheel(300,-3,24) == CHAT_PAGE_OLDER);
    assert(chat_history_wheel(300,3,24) == CHAT_PAGE_NEWER);
    assert(chat_history_wheel(510,3,24) == CHAT_PAGE_DIRECTIONS);
    chat_paging.pending = 7;
    assert(chat_history_wheel(300,-3,24) == CHAT_PAGE_DIRECTIONS);
    chat_paging.pending = 0;
    chat_paging.newer = false;
    assert(chat_history_wheel(300,3,24) == CHAT_PAGE_DIRECTIONS);
    assert(scroll == 0);
}
