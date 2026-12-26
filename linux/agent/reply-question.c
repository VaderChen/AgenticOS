#define _GNU_SOURCE
#include "reply-question.h"
#include "../ui/activity.h"
#include "../ui/collection.h"
#include "../ui/input-text.h"
#include "../shell/power.h"
#include "../shell/shell-menu.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../../kernel/input.h"
#include <stdio.h>
#include <string.h>

enum { OPTION_COUNT = 4, TOP = 12, FOOT = 109 };
static struct {
  char id[REPLY_QUESTION_ID_BYTES], prompt[385], options[OPTION_COUNT][161], text[DESKTOP_EDIT_BYTES];
  int count, selected;
  size_t top;
  uint64_t since;
  struct ScrollBarInput scroll;
  bool pending;
} question;

enum ReplyQuestionPhase reply_question_phase(void) {
  if (!*question.id) return REPLY_QUESTION_NONE;
  return question.pending ? REPLY_QUESTION_SUBMITTING : REPLY_QUESTION_WAITING;
}

uint64_t reply_question_wait_ms(uint64_t now) {
  return *question.id && now >= question.since ? now-question.since : 0;
}

bool reply_question_can_reveal(void) {
  return *question.id && !desktop_reply_is_stopping() && !screen_guard_active() && !power_waiting();
}

bool reply_question_reveal(void) {
  if (!reply_question_can_reveal()) return false;
  if (window_focus() == WIN_REPLY_QUESTION) return true;
  desktop_commit_input();
  desktop_discard_input();
  linux_open_panel(WIN_REPLY_QUESTION);
  desktop_invalidate();
  return window_focus() == WIN_REPLY_QUESTION;
}

static void submit_answer_frame(const char *message) {
  question.pending = true;
  send_frame(REPLY_QUESTION_FRAME,message);
  desktop_invalidate();
}

size_t reply_question_status(char *output,size_t size) {
  if (!*question.id) {
    if (size < 2) return 0;
    memcpy(output,"n",2);
    return 1;
  }
  int length = snprintf(output,size,"s\t%s\t%s\t%s",question.pending ? "submitting" : "waiting",
                        question.id,question.prompt);
  if (length < 0 || (size_t)length >= size) return 0;
  size_t used = (size_t)length;
  for (int i = 0; i < question.count; ++i) {
    length = snprintf(output+used,size-used,"\t%s",question.options[i]);
    if (length < 0 || (size_t)length >= size-used) return 0;
    used += (size_t)length;
  }
  return used;
}

unsigned char reply_question_cli_answer(const char *message,char id[REPLY_QUESTION_ID_BYTES]) {
  const char *separator = strchr(message,'\t');
  size_t id_size = strlen(question.id);
  if (!id_size || !separator || (size_t)(separator-message) != id_size ||
      memcmp(message,question.id,id_size)) return 't';
  if (question.pending) return 'b';
  const char *answer = separator+1;
  if (!strncmp(answer,"choice\t",7)) {
    if (answer[7] < '0' || answer[7] >= '0'+question.count || answer[8]) return 'a';
  } else if (!strncmp(answer,"base64\t",7)) {
    const char *encoded = answer+7;
    enum { ENCODED_LIMIT = (DESKTOP_EDIT_BYTES+1)/3*4 };
    size_t length = strlen(encoded);
    if (!length || length > ENCODED_LIMIT || length % 4 ||
        encoded[strspn(encoded,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=")]) return 'a';
  } else if (strcmp(answer,"skip")) return 'a';

  char payload[REPLY_QUESTION_REQUEST_LIMIT+5];
  int length = snprintf(payload,sizeof payload,"cli\t%s",message);
  if (length < 0 || (size_t)length >= sizeof payload) return 'a';
  strcpy(id,question.id);
  submit_answer_frame(payload);
  explicit_bzero(payload,(size_t)length);
  return 's';
}

static void send_skip(void) {
  char message[sizeof question.id+8];
  snprintf(message,sizeof message,"%s\tskip",question.id);
  desktop_discard_input();
  submit_answer_frame(message);
}

void reply_question_close(void) {
  question.scroll = (struct ScrollBarInput){0};
}

void reply_question_reset(void) {
  explicit_bzero(&question,sizeof question);
  if (window_get(WIN_REPLY_QUESTION)->open) window_close(WIN_REPLY_QUESTION);
}

void reply_question_frame(const char *message) {
  if (!strncmp(message,"close\t",6)) {
    if (!strcmp(message+6,question.id)) reply_question_reset();
    return;
  }
  if (strncmp(message,"show\t",5)) return;
  char data[sizeof question.id+sizeof question.prompt+sizeof question.options];
  if (strlen(message+5) >= sizeof data) return;
  strcpy(data,message+5);
  char *fields = data;
  const char *id = strsep(&fields,"\t"), *prompt = strsep(&fields,"\t");
  if (!*id || strlen(id) >= sizeof question.id || id[strspn(id,"0123456789")] ||
      !prompt || !*prompt || strlen(prompt) >= sizeof question.prompt || !strcmp(id,question.id)) return;
  const char *labels[OPTION_COUNT];
  int count = 0;
  while (fields) {
    const char *option = strsep(&fields,"\t");
    if (count == OPTION_COUNT || !*option || strlen(option) >= sizeof question.options[0]) return;
    labels[count++] = option;
  }
  reply_question_reset();
  desktop_commit_input();
  desktop_discard_input();
  strcpy(question.id,id);
  strcpy(question.prompt,prompt);
  for (int i = 0; i < count; ++i) strcpy(question.options[i],labels[i]);
  question.count = count;
  question.selected = -1;
  question.since = hal.millis();
  reply_question_reveal();
}

char *reply_question_editor(void) {
  return *question.id && !question.pending ? question.text : NULL;
}

static bool custom_answer(void) { return question.text[strspn(question.text," \t\r\n")] != 0; }

void reply_question_submit(void) {
  if (!reply_question_editor() || (!custom_answer() && question.selected < 0)) return;
  char message[sizeof question.id+sizeof question.text+16];
  if (custom_answer()) snprintf(message,sizeof message,"%s\ttext\t%s",question.id,question.text);
  else snprintf(message,sizeof message,"%s\tchoice\t%d",question.id,question.selected);
  submit_answer_frame(message);
  explicit_bzero(message,sizeof message);
}

static int prompt_height(int w) { return wrap(17,0,w-43,question.prompt,1,0,INK)+14; }
static int option_height(int w, int i) {
  int lines = wrap(53,0,w-49,question.options[i],1,0,INK)+16;
  return lines < 38 ? 38 : lines;
}
static struct ScrollBar question_bar(int w,int h) {
  int extent = prompt_height(w), visible = h-TOP-FOOT;
  for (int i = 0; i < question.count; ++i) extent += option_height(w,i);
  return scroll_bar((struct ControlRect){w-29,TOP,18,visible},(size_t)extent,
                    visible > 0 ? (size_t)visible : 0,question.top);
}
static struct ControlRect answer_field(int w,int h) { return (struct ControlRect){16,h-93,w-32,36}; }
static struct ControlRect skip_button(int h) {
  return (struct ControlRect){16,h-46,text_width(tr(T_reply_question_skip))+44,36};
}
static struct ControlRect submit_button(int w,int h) {
  int width = text_width(tr(T_plan_question_submit))+48;
  return (struct ControlRect){w-16-width,h-46,width,36};
}

bool reply_question_input_hit(int x,int y,int w,int h) {
  return reply_question_editor() && control_contains(answer_field(w,h),x,y);
}

void reply_question_draw(int w,int h) {
  if (!*question.id || h <= TOP+FOOT) return;
  int end = h-FOOT;
  struct ScrollBar bar = question_bar(w,h);
  if (question.top > bar.last) question.top = bar.last;
  int y = TOP-(int)question.top;
  wrap(17,y,w-43,question.prompt,TOP,end,INK);
  y += prompt_height(w);
  for (int i = 0; i < question.count && y < end; ++i) {
    int height = option_height(w,i), top = y > TOP ? y : TOP, bottom = y+height < end ? y+height : end;
    bool selected = i == question.selected && !custom_answer();
    if (bottom-top >= 4) {
      rounded(16,top+1,w-55,bottom-top-3,7,selected ? TINT : ROW_SURFACE);
      int icon = y+(height-18)/2;
      if (icon >= TOP && icon+18 <= end)
        linux_icon(selected ? IC_CHECK : IC_FORWARD,26,icon,18,selected ? ACCENT : DIM,0);
      wrap(53,y+8,w-49,question.options[i],TOP,end,INK);
    }
    y += height;
  }
  scroll_bar_draw(bar,&question.scroll);
  struct ControlRect field = answer_field(w,h);
  bool focus = !question.pending && window_focus() == WIN_REPLY_QUESTION;
  control_field(field.x,field.y,field.w,field.h,focus);
  input_draw_line(field.x+8,field.y+10,field.x+field.w-8,question.text,tr(T_plan_question_custom),focus);
  struct ControlRect button = submit_button(w,h);
  if (question.pending) {
    linux_activity(button.x+4,button.y+6,ACCENT);
    return;
  }
  struct ControlRect skip = skip_button(h);
  control_action(skip.x,skip.y,skip.w,IC_CLOSE,tr(T_reply_question_skip),false);
  if (question.selected >= 0 || custom_answer())
    control_action(button.x,button.y,button.w,IC_CHECK,tr(T_plan_question_submit),true);
}

static void select_option(int selected) {
  desktop_discard_input();
  explicit_bzero(question.text,sizeof question.text);
  question.selected = selected;
  desktop_invalidate();
}

void reply_question_tap(int x,int y,int w,int h) {
  if (!reply_question_editor() || h <= TOP+FOOT) return;
  if (control_contains(skip_button(h),x,y)) { send_skip(); return; }
  if (control_contains(submit_button(w,h),x,y)) {
    if (!desktop_commit_input()) reply_question_submit();
    return;
  }
  if (scroll_bar_press(question_bar(w,h),&question.scroll,x,y,hal.millis(),&question.top)) {
    desktop_invalidate();
    return;
  }
  if (x < 16 || x >= w-39 || y < TOP || y >= h-FOOT) return;
  int start = TOP-(int)question.top+prompt_height(w);
  for (int i = 0; i < question.count; ++i) {
    int next = start+option_height(w,i);
    if (y >= start && y < next) { select_option(i); return; }
    start = next;
  }
}

void reply_question_scroll(int lines,int w,int h) {
  struct ScrollBar bar = question_bar(w,h);
  question.top = scroll_step(question.top,bar.last,24*lines);
  scroll_bar_show(&question.scroll,hal.millis());
  desktop_invalidate();
}

void reply_question_hover(int x,int y,int w,int h) {
  if (scroll_bar_hover(question_bar(w,h),&question.scroll,x,y,hal.millis())) desktop_invalidate();
}

bool reply_question_motion(int y,bool down,int w,int h) {
  if (!question.scroll.dragging) return false;
  size_t at = question.top;
  if (scroll_bar_motion(question_bar(w,h),&question.scroll,y,down,hal.millis(),&at)) question.top = at;
  desktop_invalidate();
  return true;
}

void reply_question_tick(uint64_t now) {
  if (scroll_bar_tick(&question.scroll,now) && window_content_visible(WIN_REPLY_QUESTION)) desktop_invalidate();
}

bool reply_question_key(unsigned key,bool down,int w,int h) {
  if (key == KEY_ESCAPE) { if (down) window_close(WIN_REPLY_QUESTION); return true; }
  if (!reply_question_editor()) return true;
  if (key != KEY_UP && key != KEY_DOWN && key != KEY_PAGEUP && key != KEY_PAGEDOWN) return false;
  if (!down) return true;
  int direction = key == KEY_UP || key == KEY_PAGEUP ? -1 : 1;
  if (key == KEY_PAGEUP || key == KEY_PAGEDOWN || custom_answer() || !question.count) {
    reply_question_scroll(direction*(key == KEY_PAGEUP || key == KEY_PAGEDOWN ? 5 : 1),w,h);
    return true;
  }
  int next = question.selected < 0 ? (direction < 0 ? question.count-1 : 0) :
             (question.selected+direction+question.count)%question.count;
  select_option(next);
  int row = prompt_height(w), visible = h-TOP-FOOT;
  for (int i = 0; i < next; ++i) row += option_height(w,i);
  if (row < (int)question.top) question.top = (size_t)row;
  else if (visible > 0 && row+option_height(w,next) > (int)question.top+visible) {
    int end = row+option_height(w,next)-visible;
    question.top = (size_t)(end > row ? row : end);
  }
  scroll_bar_show(&question.scroll,hal.millis());
  return true;
}
