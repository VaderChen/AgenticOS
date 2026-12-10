/* 由真正的訊框和剪貼簿入口，確認主迴圈派送後才重繪需要的介面。 */
#undef NDEBUG
#include "../kernel/desktop.c"
#include <assert.h>
#include <stdio.h>

int main(void) {
    windows_size(960,572);
    home_mode = HOME_DESKTOP;
    deliver_desktop_messages();
    dirty = false;
    status_dirty = 0;

    on_frame('[',"0\t1\t1\t0\t0");
    assert(plan_active() && !dirty);
    deliver_desktop_messages();
    assert(dirty && status_dirty == STATUS_PLAN);
    dirty = false;
    status_dirty = 0;
    for (int i=0; i<120; ++i) {
        on_frame('[',"0\t1\t1\t0\t0");
        deliver_desktop_messages();
        assert(!dirty && !status_dirty);
    }
    home_mode = HOME_CONVERSATION;
    on_frame('[',"0\t1\t0\t0\t0");
    deliver_desktop_messages();
    assert(!dirty && status_dirty == STATUS_PLAN && !plan_active());

    home_mode = HOME_DESKTOP;
    clipboard_history_enable(true);
    clipboard_copy("甲");
    clipboard_copy("乙");
    deliver_desktop_messages();
    assert(dirty && clipboard_history_count() == 2);
    dirty = false;
    assert(clipboard_history_set_pinned(1,true));
    deliver_desktop_messages();
    assert(!dirty);
    window_open(WIN_CLIPBOARD_HISTORY);
    deliver_desktop_messages();
    dirty = false;
    assert(clipboard_history_set_pinned(0,false));
    deliver_desktop_messages();
    assert(dirty);
    puts("計畫活動、狀態列、可見 Widget 與剪貼簿視窗的通知皆通過。");
    return 0;
}
