#pragma once
#include <stdint.h>
#include <stdbool.h>

/* 連續拖曳與換幀同頻時，輸入可能在換幀後才到。只在上一筆已提交、
   且下一筆接近換幀時，短暫保留本幀。輸入一到就能繪製，不改變下一幀的格點。 */
struct PointerFrame {
    uint64_t last;
    unsigned cadence;
    bool pending;
};

static inline void pointer_frame_input(struct PointerFrame *p,uint64_t now,bool down,unsigned refresh) {
    if (!down || !refresh) {
        *p=(struct PointerFrame){0};
        return;
    }
    unsigned period=(1000000u+refresh/2)/refresh;
    uint64_t delta=now-p->last;
    /* 以更新週期的三分之一容納排程抖動，單次合併的輸入不重設整段拖曳。 */
    unsigned tolerance=period/3;
    if (p->last && period>=5 && delta>=period-tolerance && delta<=period+tolerance) {
        if (p->cadence<2) ++p->cadence;
    } else if (!p->last || delta>period+tolerance) p->cadence=0;
    p->last=now;
    p->pending=true;
}

static inline uint64_t pointer_frame_gate(const struct PointerFrame *p,uint64_t gate,unsigned refresh) {
    if (!gate || p->pending || p->cadence<2 || !refresh) return gate;
    unsigned period=(1000000u+refresh/2)/refresh;
    if (p->last>=gate || gate-p->last<period-period/3 || gate-p->last>period+period/3)
        return gate;
    /* 上限取四分之一幀，最多三毫秒。固定從原格點算起，重查不延長。 */
    return gate+(period/4<3 ? period/4 : 3);
}
