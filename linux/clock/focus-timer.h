/* 桌面與本機控制介面共用同一座單調時鐘。循環依序為專注、短休息，最後一輪改長休息。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum { FOCUS_ROUNDS=4, FOCUS_MINUTE=60000, FOCUS_DEFAULT=25*FOCUS_MINUTE };
static const struct { const char *action; unsigned minutes; } focus_presets[]={
  {"set-5",5},{"set-15",15},{"set-25",25},{"set-45",45},{"set-60",60}
};
enum { FOCUS_PRESETS=sizeof focus_presets/sizeof focus_presets[0] };
struct FocusTimer {
  uint64_t deadline;
  unsigned remaining_ms, focus_ms, round;
  bool paused, cycle, resting;
};
#define FOCUS_INITIAL {.remaining_ms=FOCUS_DEFAULT,.focus_ms=FOCUS_DEFAULT,.round=1}

static inline unsigned focus_duration(const struct FocusTimer *t) {
  return t->resting ? (t->round==FOCUS_ROUNDS ? 15 : 5)*FOCUS_MINUTE : t->focus_ms;
}
static inline unsigned focus_left(const struct FocusTimer *t,uint64_t now) {
  if (!t->deadline) return t->remaining_ms;
  return now>=t->deadline ? 0 : (unsigned)(t->deadline-now);
}
static inline bool focus_selectable(const struct FocusTimer *t) {
  return !t->deadline && !t->paused;
}
static inline const char *focus_phase(const struct FocusTimer *t) {
  if (!t->remaining_ms) return "complete";
  if (!t->resting) return "focus";
  return t->round==FOCUS_ROUNDS ? "long_break" : "short_break";
}
static inline void focus_reset(struct FocusTimer *t) {
  *t=(struct FocusTimer){.remaining_ms=t->focus_ms,.focus_ms=t->focus_ms,.cycle=t->cycle,.round=1};
}
static inline void focus_advance(struct FocusTimer *t,uint64_t at) {
  if (!t->cycle || (t->resting && t->round==FOCUS_ROUNDS)) {
    t->deadline=0;
    t->remaining_ms=0;
    t->paused=false;
    return;
  }
  if (t->resting) ++t->round;
  t->resting=!t->resting;
  t->remaining_ms=focus_duration(t);
  t->deadline=t->paused ? 0 : at+t->remaining_ms;
}
static inline bool focus_update(struct FocusTimer *t,uint64_t now) {
  if (!t->deadline || now<t->deadline) return false;
  /* 從上一段的到期時間起算。即使桌面長時間未更新也至多前進八段。 */
  do { focus_advance(t,t->deadline); } while (t->deadline && now>=t->deadline);
  return true;
}
/* 呼叫端先用同一個 now 追上目前階段，再執行指令。 */
static inline bool focus_apply(struct FocusTimer *t,const char *action,uint64_t now) {
  if (!strcmp(action,"status")) return true;
  if (!strncmp(action,"set-",4)) {
    if (!focus_selectable(t)) return false;
    unsigned i=0;
    while (i<FOCUS_PRESETS && strcmp(action,focus_presets[i].action)) ++i;
    if (i==FOCUS_PRESETS) return false;
    t->focus_ms=focus_presets[i].minutes*FOCUS_MINUTE;
    focus_reset(t);
  } else if (!strcmp(action,"cycle") || !strcmp(action,"single")) {
    if (!focus_selectable(t)) return false;
    t->cycle=!strcmp(action,"cycle");
    focus_reset(t);
  } else if (!strcmp(action,"reset")) {
    focus_reset(t);
  } else if (!strcmp(action,"skip-break")) {
    if (!t->resting || focus_selectable(t)) return false;
    focus_advance(t,now);
  } else if (!strcmp(action,"pause")) {
    if (!t->deadline) return false;
    t->remaining_ms=focus_left(t,now);
    t->deadline=0;
    t->paused=true;
  } else if (!strcmp(action,t->paused ? "resume" : "start")) {
    if (t->deadline) return false;
    if (!t->remaining_ms) focus_reset(t);
    t->deadline=now+t->remaining_ms;
    t->paused=false;
  } else return false;
  return true;
}
