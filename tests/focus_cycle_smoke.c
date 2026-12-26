/* 單調時間跨過 32 位元，再檢查各階段的開始、最後一毫秒與跨日暫停。 */
#undef NDEBUG
#include "../linux/clock/focus-timer.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
  const uint64_t epoch=UINT64_C(5000000000);
  unsigned tests=0;
  for (unsigned i=0;i<FOCUS_PRESETS;++i) {
    struct FocusTimer base=FOCUS_INITIAL;
    assert(focus_apply(&base,"cycle",epoch));
    assert(focus_apply(&base,focus_presets[i].action,epoch));
    assert(focus_apply(&base,"start",epoch));
    unsigned work=focus_presets[i].minutes*60000u;
    for (unsigned part=0,begin=0;part<8;++part) {
      unsigned duration=part==7 ? 900000u : part%2 ? 300000u : work;
      for (unsigned offset=0;;offset=offset+997u<duration ? offset+997u : duration-1) {
        uint64_t now=epoch+begin+offset;
        struct FocusTimer current=base;
        assert(focus_update(&current,now)==(part!=0));
        assert(current.round==part/2+1 && current.resting==(part%2==1));
        assert(focus_left(&current,now)==duration-offset);
        assert(focus_duration(&current)==duration);
        assert(!focus_update(&current,now));
        assert(focus_apply(&current,"pause",now));
        now+=UINT64_C(86400000);
        assert(!focus_update(&current, now) && focus_left(&current,now)==duration-offset);
        assert(focus_apply(&current,"resume",now));
        assert(focus_update(&current,now+duration-offset));
        if (part==7) {
          assert(current.deadline==0 && !strcmp(focus_phase(&current),"complete"));
          assert(!focus_update(&current,now+duration));
        } else assert(current.round==(part+1)/2+1 && current.resting==(part%2==0));
        ++tests;
        if (offset==duration-1) break;
      }
      begin+=duration;
    }
    printf("每輪 %u 分鐘　整組 %u 分鐘\n",focus_presets[i].minutes,4*focus_presets[i].minutes+30);
  }
  printf("%u 個切換時點均通過，包含跨日暫停、剩一毫秒及到期交界\n",tests);
}
