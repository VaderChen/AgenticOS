#include "controls.h"
#include "plan-view.h"
#include "icons.h"
#include "strings.h"
#include "surface.h"
#include "windows.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
enum { LIST, DETAIL, EDIT, RESULT };
static struct Row {
  char id[37], state[16], goal[512];
  int done, total;
} rows[6], current;
static char titles[12][304], goal[2049], result[16385], note[2401];
static int view, page, pages, count, steps, round_num, step_top, text_scroll;
static bool activity, editing_feedback;
static void request(const char *cmd, const char *arg) {
  char out[4150];
  snprintf(out, sizeof out, "%s\t%s", cmd, arg);
  send_frame('{', out);
}
static unsigned status(const char *key) {
  if (!strcmp(key, "drafting"))
    return T_plan_drafting;
  if (!strcmp(key, "ready"))
    return T_plan_ready;
  if (!strcmp(key, "running"))
    return T_plan_running;
  if (!strcmp(key, "paused"))
    return T_plan_paused;
  if (!strcmp(key, "done"))
    return T_plan_done;
  return T_plan_cancelled;
}
static bool running(const char *key) {
  return !strcmp(key, "running") || !strcmp(key, "drafting");
}
bool plan_active(void) { return activity; }
void plan_view_open(void) {
  view = LIST;
  request("list", "0");
}
char *plan_editor(void) { return view == EDIT ? goal : NULL; }
void plan_submit(void) {
  if (view == EDIT && goal[0]) {
    if (editing_feedback) {
      char a[2100];
      snprintf(a, sizeof a, "%s\t%s", current.id, goal);
      request("feedback", a);
      view = DETAIL;
    } else
      request("create", goal);
    goal[0] = 0;
  }
}
void plan_view_frame(char type, const char *s) {
  if (type == '{') {
    view = DETAIL;
    step_top = 0;
    window_open(WIN_PLANS);
  } else if (type == '[') {
    int active = 0;
    sscanf(s, "%d\t%d\t%d", &page, &pages, &active);
    count = 0;
    activity = active != 0;
  } else if (type == ']' && count < 6) {
    struct Row *r = &rows[count];
    int used = 0;
    if (sscanf(s, "%36[^\t]\t%15[^\t]\t%d\t%d\t%n", r->id, r->state, &r->done,
               &r->total, &used) == 4 &&
        used) {
      snprintf(r->goal, sizeof r->goal, "%s", s + used);
      activity |= running(r->state);
      count++;
    }
  } else if (type == '=') {
    int used = 0;
    if (sscanf(s, "%36[^\t]\t%15[^\t]\t%d\t%d\t%n", current.id, current.state,
               &current.done, &round_num, &used) == 4 &&
        used) {
      snprintf(current.goal, sizeof current.goal, "%s", s + used);
      steps = 0;
      note[0] = 0;
    }
  } else if (type == '+' && steps < 12 && s[0] && s[1] == '\t')
    snprintf(titles[steps++], sizeof titles[0], "%s", s + 2);
  else if (type == '~')
    snprintf(note, sizeof note, "%s", s);
  else if (type == '%') {
    view = RESULT;
    text_scroll = 0;
    snprintf(result, sizeof result, "%s", s);
  }
}
static void pager(int w, int h) {
  linux_icon(IC_UP, w - 96, h - 38, 24, ACCENT, 0);
  linux_icon(IC_DOWN, w - 48, h - 38, 24, ACCENT, 0);
}
void plan_view_draw(int w, int h) {
  int bottom = h - 48;
  bool waiting = desktop_waiting("{");
  if (waiting || (view == LIST && activity) || (view == DETAIL && running(current.state)))
    linux_activity(w - 40, 16, ACCENT);
  if (view == LIST) {
    control_action(14, 12, 156, IC_NEW, tr(T_plan_add), true);
    if (!count)
      label(18, 80, tr(T_plan_empty), DIM, 1, w - 20);
    for (int i = 0; i < count; i++) {
      int y = 61 + i * 48;
      struct Row *r = &rows[i];
      struct ControlRect card = {8, y, w - 16, 45};
      control_card(card.x, card.y, card.w, card.h);
      control_details(card, tr(T_card_details));
      linux_icon(!strcmp(r->state, "done") ? IC_CHECK : IC_PLAN, 19, y + 9, 22,
                 ACCENT, 0);
      label(56, y + 4, r->goal, INK, 1, w - 254);
      label(56, y + 23, tr(status(r->state)), DIM, 1, w - 254);
      if (r->total) {
        rounded(w - 245, y + 18, 90, 6, 3, LINE);
        int n = r->done * 90 / r->total;
        if (n)
          rounded(w - 245, y + 18, n, 6, 3, ACCENT);
      }
    }
    if (pages > 1) {
      char buf[32];
      snprintf(buf, sizeof buf, "%d / %d", page, pages);
      label(16, bottom + 10, buf, DIM, 1, w - 110);
      pager(w, h);
    }
    return;
  }
  linux_icon(IC_BACK, 13, 13, 24, ACCENT, 0);
  if (view == EDIT) {
    label(51, 16, tr(editing_feedback ? T_plan_feedback : T_plan_goal), INK, 1,
          w - 12);
    bool focused = window_focus() == WIN_PLANS;
    control_field(15, 62, w - 30, 75, focused);
    desktop_wrap_input(24, 76, w - 32, goal, 65, 135, focused);
    char reading[160] = "";
    if (focused) desktop_input_preview(reading, sizeof reading);
    if (*reading) label(24, 145, reading, ACCENT, 1, w - 24);
    control_action(16, 173, 174, IC_PLAN,
                  tr(editing_feedback ? T_plan_feedback : T_plan_add), true);
    return;
  }
  if (view == RESULT) {
    int extent = wrap(18, 0, w - 20, result, 1, 0, INK);
    int max = extent > h - 110 ? extent - (h - 110) : 0;
    if (text_scroll > max)
      text_scroll = max;
    wrap(18, 55 - text_scroll, w - 20, result, 52, bottom, INK);
    pager(w, h);
    return;
  }
  label(52, 14, current.goal, INK, 1, w - (waiting || running(current.state) ? 47 : 14));
  char caption[160];
  snprintf(caption, sizeof caption, "%s   %d / %d     %s %d",
           tr(status(current.state)), current.done, steps, tr(T_plan_round),
           round_num);
  label(18, 55, caption, DIM, 1, w - 20);
  int bar = w - 40;
  rounded(19, 82, bar, 6, 3, LINE);
  if (steps && current.done)
    rounded(19, 82, bar * current.done / steps, 6, 3, ACCENT);
  int shown = (bottom - 144) / 36;
  if (shown < 1)
    shown = 1;
  for (int j = 0; j < shown && step_top + j < steps; j++) {
    int i = step_top + j, y = 102 + j * 36;
    linux_icon(i < current.done ? IC_CHECK : IC_PLAN, 19, y + 1, 20,
               i < current.done ? 0x288561 : DIM, 0);
    label(50, y + 3, titles[i], INK, 1, w - 20);
  }
  if (note[0]) {
    const char *s = !strcmp(note, "round_failed")  ? tr(T_plan_retry)
                    : !strcmp(note, "no_progress") ? tr(T_plan_stalled)
                    : !strcmp(note, "round_limit") ? tr(T_plan_limit)
                    : !strcmp(note, "context_full") ? tr(T_context_full)
                                                   : note;
    label(18, bottom - 28, s, DIM, 1, w - 18);
  }
  if (running(current.state))
    control_action(15, bottom, 133, IC_PAUSE, tr(T_plan_pause), false);
  else if (!strcmp(current.state, "ready") || !strcmp(current.state, "paused"))
    control_action(15, bottom, 155, IC_PLAY, tr(T_plan_run), true);
  if (strcmp(current.state, "done") && strcmp(current.state, "cancelled"))
    control_action(181, bottom, 150, IC_CLOSE, tr(T_plan_cancel), false);
  if (!strcmp(current.state, "ready") || !strcmp(current.state, "paused"))
    control_action(350, bottom, 172, IC_NEW, tr(T_plan_feedback), false);
  if (steps > shown)
    pager(w, h);
}
bool plan_view_tap(int x, int y, int w, int h) {
  if (view == LIST) {
    if (y >= 10 && y < 50 && x < 180) {
      editing_feedback = false;
      goal[0] = 0;
      view = EDIT;
      return true;
    }
    int i = (y - 61) / 48;
    if (y >= 61 && i < count) {
      view = DETAIL;
      step_top = 0;
      request("select", rows[i].id);
      return false;
    }
    if (pages > 1 && y >= h - 48 && x >= w - 110) {
      int n = page - 1 + (x < w - 64 ? -1 : 1);
      if (n >= 0 && n < pages) {
        char a[16];
        snprintf(a, sizeof a, "%d", n);
        request("list", a);
      }
    }
    return false;
  }
  if (x < 48 && y < 50) {
    if (view == RESULT) {
      view = DETAIL;
    } else
      plan_view_open();
    return false;
  }
  if (view == EDIT) {
    if (y >= 173 && y < 209 && !desktop_commit_input())
      plan_submit();
    else
      return true;
    return false;
  }
  if (view == RESULT) {
    if (y >= h - 48 && x >= w - 110) {
      text_scroll += x < w - 64 ? -120 : 120;
      if (text_scroll < 0)
        text_scroll = 0;
    }
    return false;
  }
  int shown = (h - 48 - 144) / 36;
  if (shown < 1)
    shown = 1;
  if (y >= h - 48) {
    if (x >= w - 110) {
      step_top += x < w - 64 ? -1 : 1;
      if (step_top > steps - shown)
        step_top = steps - shown;
      if (step_top < 0)
        step_top = 0;
    } else if (x >= 350 && x <= 522 &&
               (!strcmp(current.state, "ready") ||
                !strcmp(current.state, "paused"))) {
      editing_feedback = true;
      goal[0] = 0;
      view = EDIT;
      return true;
    } else if (x >= 15 && x <= 170 &&
               (running(current.state) || !strcmp(current.state, "ready") ||
                !strcmp(current.state, "paused")))
      request(running(current.state) ? "pause" : "run", current.id);
    else if (x >= 181 && x <= 331 && strcmp(current.state, "done") &&
             strcmp(current.state, "cancelled"))
      request("cancel", current.id);
  } else if (y >= 102 && (y - 102) / 36 < shown) {
    int i = step_top + (y - 102) / 36;
    if (i < steps) {
      char a[64];
      snprintf(a, sizeof a, "%s\t%d", current.id, i);
      request("result", a);
    }
  }
  return false;
}
