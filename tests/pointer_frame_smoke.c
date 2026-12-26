/* 交替在刷新格點與一毫秒後送出指標，核對等待上限及放開後恢復。 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include "../linux/display/display-timing.h"
#include "../linux/display/pointer-frame.h"

static void check(unsigned hz) {
    struct PointerFrame p={0};
    uint64_t gate=1000;
    unsigned delayed=0;
    for (unsigned i=0;i<240;++i) {
        assert(pointer_frame_gate(&p,0,hz)==0);
        uint64_t deadline=pointer_frame_gate(&p,gate,hz);
        assert(deadline>=gate && deadline<=gate+3);
        assert(pointer_frame_gate(&p,gate,hz)==deadline);
        if (deadline>gate) ++delayed;
        pointer_frame_input(&p,gate+(i%2),true,hz);
        assert(pointer_frame_gate(&p,gate,hz)==gate);
        p.pending=false;
        gate=display_next_frame(gate,hz);
    }
    assert(delayed>100);
    unsigned period=(1000000u+hz/2)/hz;
    unsigned limit=period/4<3 ? period/4 : 3;
    assert(pointer_frame_gate(&p,p.last+period,hz)==p.last+period+limit);
    assert(pointer_frame_gate(&p,p.last+period*2,hz)==p.last+period*2);
    assert(pointer_frame_gate(&p,p.last+1,hz)==p.last+1);
    /* 同一輪讀入兩筆時，後一筆仍可即時送入下一次繪圖。 */
    pointer_frame_input(&p,p.last,true,hz);
    assert(p.pending && p.cadence==2);
    assert(pointer_frame_gate(&p,gate,hz)==gate);
    p.pending=false;
    assert(pointer_frame_gate(&p,gate,hz)==gate+limit);
    pointer_frame_input(&p,gate,false,hz);
    assert(!p.last && !p.pending && !p.cadence);
    assert(pointer_frame_gate(&p,gate,hz)==gate);
    for (unsigned i=0;i<8;++i) {
        pointer_frame_input(&p,gate,true,hz);
        p.pending=false;
        gate+=50;
        assert(pointer_frame_gate(&p,gate,hz)==gate);
    }
    pointer_frame_input(&p,gate,true,0);
    assert(!p.last && pointer_frame_gate(&p,gate,0)==gate);
}
int main(void) {
    check(59940);
    check(60000);
    check(90000);
    check(120000);
    puts("輸入抵達、停止、放開及不同刷新率的換幀等待上限通過");
}
