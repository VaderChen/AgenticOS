#define _POSIX_C_SOURCE 200809L
#include "calculator-view.h"
#include "clipboard.h"
#include "collection.h"
#include "input-text.h"
#include "monitor-view.h"
#include "strings.h"
#include "surface.h"
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <fcntl.h>
#include "../kernel/input.h"
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { EXPRESSION_BYTES = 512, RESULT_BYTES = 48, GRID_TOP = 165,
       COLUMNS = 4, ROWS = 5, TIMEOUT_MS = 3000 };
enum CalcPage { STANDARD, SCIENTIFIC, CONVERT, HISTORY };
enum { HISTORY_ROWS = 5 };
static enum CalcPage page;
static double memory;
static int pending_memory;
static unsigned history_count;
static struct HistoryEntry { char formula[EXPRESSION_BYTES+1], result[RESULT_BYTES]; } history[HISTORY_ROWS];

static struct {
  char expression[EXPRESSION_BYTES+1], answer[RESULT_BYTES];
  size_t cursor;
  unsigned notice;
  bool queued;
} calculator;
static struct {
  pid_t child;
  int fd;
  uint64_t deadline;
  size_t used;
  char reply[96];
  bool discard;
} worker = {.fd=-1};

static bool calculating(void) {
  return calculator.queued || (worker.child > 0 && !worker.discard);
}

static void close_stream(void) {
  if (worker.fd >= 0) close(worker.fd);
  worker.fd = -1;
}

static void cancel_calculation(void) {
  pending_memory = 0;
  calculator.queued = false;
  if (worker.child <= 0 || worker.discard) return;
  worker.discard = true;
  close_stream();
  kill(worker.child,SIGKILL);
}

void calculator_close(void) { cancel_calculation(); }

static void edit(void) {
  cancel_calculation();
  calculator.answer[0] = 0;
  calculator.notice = 0;
  input_caret_reset();
  desktop_invalidate();
}

static void insert(const char *text) {
  char *expression = calculator.expression;
  bool answered = *calculator.answer;
  bool chain = answered && strchr("+-*/^%",*text);
  size_t length = answered ? chain ? strlen(calculator.answer) : 0 : strlen(expression);
  size_t add = strlen(text);
  if (!add) return;
  if (add > EXPRESSION_BYTES-length) {
    cancel_calculation();
    calculator.notice = T_calculator_limit;
    desktop_invalidate();
    return;
  }
  if (answered) {
    if (chain) strcpy(expression,calculator.answer);
    else *expression = 0;
    calculator.cursor = length;
  }
  edit();
  char *at = expression+calculator.cursor;
  memmove(at+add,at,length-calculator.cursor+1);
  memcpy(at,text,add);
  calculator.cursor += add;
}

static void erase(bool before) {
  char *expression = calculator.expression;
  size_t cursor = calculator.cursor;
  if ((before && !cursor) || (!before && !expression[cursor])) return;
  edit();
  if (before) --calculator.cursor;
  char *at = expression+calculator.cursor;
  memmove(at,at+1,strlen(at));
}

void calculator_submit(void) {
  if (calculating() || !calculator.expression[strspn(calculator.expression," ")]) return;
  calculator.queued = true;
  calculator.notice = 0;
  desktop_invalidate();
}

const char *calculator_copy_text(void) {
  return *calculator.answer ? calculator.answer : calculator.expression;
}

static bool formula_letter(unsigned c) {
  return c != 0 && c < 128 && strchr("0123456789 .+-*/%^()piseEqrt",(int)c);
}

void calculator_character(char c) {
  if (c == '\b') erase(true);
  else if (c == '=' || c == '\n') calculator_submit();
  else if (formula_letter((unsigned char)c)) insert((char[]){c,0});
}

void calculator_paste(const char *text) {
  char formula[EXPRESSION_BYTES+1];
  size_t used = 0;
  unsigned problem = 0;
  while (*text) {
    unsigned cp = next_unicode(&text);
    const char *term;
    switch (cp) {
    case 0x2212: term = "-"; break;
    case 0xd7: term = "*"; break;
    case 0xf7: term = "/"; break;
    case 0x221a: term = "sqrt"; break;
    case 0x3c0: term = "pi"; break;
    case '\r': case '\n': case '\t': term = " "; break;
    default:
      if (!formula_letter(cp)) problem = T_calculator_syntax;
      term = NULL;
    }
    if (problem) break;
    size_t length = term ? strlen(term) : 1;
    if (length > EXPRESSION_BYTES-used) { problem = T_calculator_limit; break; }
    if (term) memcpy(formula+used,term,length);
    else formula[used] = (char)cp;
    used += length;
  }
  if (problem) {
    cancel_calculation();
    calculator.notice = problem;
    desktop_invalidate();
  } else {
    formula[used] = 0;
    insert(formula);
  }
}

bool calculator_key(unsigned key,bool down,bool shift) {
  if (!down) return true;
  switch (key) {
  case KEY_ESCAPE:
    edit();
    calculator.expression[0] = 0;
    calculator.cursor = 0;
    break;
  case KEY_ENTER: case KEY_KP_ENTER: calculator_submit(); break;
  case KEY_DELETE: erase(false); break;
  case KEY_HOME: case KEY_END: case KEY_LEFT: case KEY_RIGHT: {
    size_t length = strlen(calculator.expression);
    if (key == KEY_HOME) calculator.cursor = 0;
    else if (key == KEY_END) calculator.cursor = length;
    else if (key == KEY_LEFT && calculator.cursor) --calculator.cursor;
    else if (key == KEY_RIGHT && calculator.cursor < length) ++calculator.cursor;
    edit();
    break;
  }
  default:
    calculator_character(text_key(key,shift));
    break;
  }
  return true;
}

static void store_memory(int operation,double value) {
  double next = operation == 2 ? memory+value : operation == 3 ? memory-value : value;
  if (isfinite(next)) memory = next;
  else calculator.notice = T_calculator_range;
}

static void apply_reply(void) {
  const char *reply = worker.reply;
  if (worker.used < 4 || reply[worker.used-1] != '\n' || memchr(reply,0,worker.used)) return;
  worker.reply[worker.used-1] = 0;
  const char *value = reply+2;
  if (!strncmp(reply,"R\t",2) && *value && strlen(value) < RESULT_BYTES &&
      strspn(value,"0123456789e+.-") == strlen(value)) {
    strcpy(calculator.answer,value);
    calculator.notice = 0;
    memmove(history+1,history,(HISTORY_ROWS-1)*sizeof *history);
    strcpy(history[0].formula,calculator.expression);
    strcpy(history[0].result,value);
    if (history_count < HISTORY_ROWS) ++history_count;
    if (pending_memory) store_memory(pending_memory,strtod(value,NULL));
  } else if (!strncmp(reply,"E\t",2)) {
    static const struct { const char *code; unsigned message; } errors[] = {
      {"syntax",T_calculator_syntax}, {"zero",T_calculator_zero}, {"domain",T_calculator_domain},
      {"range",T_calculator_range}, {"limit",T_calculator_limit},
    };
    for (size_t i=0; i<sizeof errors/sizeof *errors; ++i)
      if (!strcmp(value,errors[i].code)) { calculator.notice = errors[i].message; break; }
  }
}

void calculator_tick(uint64_t now) {
  if (worker.child > 0) {
    if (worker.fd >= 0) {
      ssize_t size = read(worker.fd,worker.reply+worker.used,sizeof worker.reply-worker.used);
      if (size > 0) worker.used += (size_t)size;
      else if (size == 0) close_stream();
      else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
        cancel_calculation();
        calculator.notice = T_calculator_unavailable;
        desktop_invalidate();
      }
    }
    if (!worker.discard && (now >= worker.deadline || worker.used == sizeof worker.reply)) {
      cancel_calculation();
      calculator.notice = T_calculator_unavailable;
      desktop_invalidate();
    }
    if (worker.fd >= 0) return;
    int status;
    pid_t done = waitpid(worker.child,&status,WNOHANG);
    if (!done || (done < 0 && errno == EINTR)) return;
    if (!worker.discard) {
      calculator.answer[0] = 0;
      calculator.notice = T_calculator_unavailable;
      if (done == worker.child && WIFEXITED(status) && WEXITSTATUS(status) == 0) apply_reply();
      desktop_invalidate();
    }
    worker.child = 0;
    pending_memory = 0;
  }
  if (!calculator.queued) return;
  calculator.queued = false;
  char *args[] = {"agenticos","--calculate","--ui","--",calculator.expression,NULL};
  worker.child = desktop_start_helper("/opt/agenticos/agenticos",args,&worker.fd,false);
  worker.deadline = now+TIMEOUT_MS;
  worker.used = 0;
  worker.discard = false;
  if (worker.child <= 0 || fcntl(worker.fd,F_SETFL,O_NONBLOCK) < 0 || shutdown(worker.fd,SHUT_WR) < 0) {
    cancel_calculation();
    calculator.notice = T_calculator_unavailable;
  }
  desktop_invalidate();
}

unsigned calculator_wait(unsigned idle_ms) {
  return (worker.child > 0 || calculator.queued) && idle_ms > 25 ? 25 : idle_ms;
}

enum { KEY_EQUALS = 19 };
static const char *const labels[] = {
  "C","(",")","÷","7","8","9","×","4","5","6","−","1","2","3","+","±","0",".","="
};
static const char *const tokens[] = {
  NULL,"(",")","/","7","8","9","*","4","5","6","-","1","2","3","+",NULL,"0",".",NULL
};
static const unsigned tabs[] = {T_calc_standard,T_calc_scientific,T_calc_convert,T_calc_history};
static const char *const memory_keys[] = {"MC","MR","M+","M−","MS"};
static const char *const science_keys[] = {"√","xʸ","%","π","e"};
static const char *const science_terms[] = {"sqrt(","^","%","pi","e"};
static const struct { const char *label,*formula; } conversions[] = {
  {"km→mi","(%s)/1.609344"},{"mi→km","(%s)*1.609344"},{"°C→°F","(%s)*9/5+32"},{"°F→°C","((%s)-32)*5/9"}
};

static struct ControlRect cell(int index,int count,int w,int y,int height,int gap) {
  int span = w-24+gap;
  int start = span*index/count, end = span*(index+1)/count;
  return (struct ControlRect){12+start,y,end-start-gap,height};
}
static struct ControlRect key_box(unsigned key,int w,int h) {
  int row = key/COLUMNS, span = h-GRID_TOP-6;
  return cell(key%COLUMNS,COLUMNS,w,GRID_TOP+row*span/ROWS,
              (row+1)*span/ROWS-row*span/ROWS-6,6);
}
static struct ControlRect calculator_field(int w) { return (struct ControlRect){19,54,w-65,24}; }
static struct ControlRect copy_button(int w) { return (struct ControlRect){w-46,86,29,30}; }
static struct ControlRect back_button(int w) { return (struct ControlRect){w-46,50,29,30}; }
static void cap(struct ControlRect r,int radius,unsigned fill) {
  rounded(r.x,r.y+1,r.w,r.h,radius,CONTROL_EDGE);
  rounded(r.x,r.y,r.w,r.h-1,radius,fill);
}
static void caption(struct ControlRect r,const char *s,unsigned color,int px) {
  while (px>10 && text_width_pixels(s,px)>r.w-4) --px;
  row_label_pixels(r.x,r.y,r.w,r.h,s,color,px,true);
}
static size_t field_start(int width,int *at,int *left) {
  char prefix[EXPRESSION_BYTES+1];
  memcpy(prefix,calculator.expression,calculator.cursor);
  prefix[calculator.cursor]=0;
  size_t first=0;
  *at=text_width(prefix);
  while (first<calculator.cursor && *at>width-2)
    *at-=text_width((char[]){prefix[first++],0});
  *left=width-text_width(calculator.expression+first);
  if (*left<0) *left=0;
  return first;
}
bool calculator_input_hit(int x,int y,int w) {
  return page!=HISTORY && control_contains(calculator_field(w),x,y);
}
static void display_number(const char *value,char *out,size_t capacity) {
  size_t end=strspn(value,"-0123456789"), n=0;
  for (size_t i=0; value[i] && n+1<capacity; ++i) {
    if (i<end && i>0 && value[i-1]!='-' && (end-i)%3==0 && n+2<capacity) out[n++]=',';
    out[n++]=value[i];
  }
  out[n]=0;
}
static const char *current_value(void) {
  if (*calculator.answer) return calculator.answer;
  const char *s=calculator.expression;
  if (!*s) return "0";
  char *end;
  strtod(s,&end);
  return *end ? "" : s;
}

void calculator_draw(int w,int h) {
  rounded(12,8,w-24,32,16,NAV);
  for (int i=0;i<4;++i) {
    struct ControlRect r=cell(i,4,w,10,28,2);
    if ((int)page==i) cap(r,14,ACCENT);
    caption(r,tr(tabs[i]),(int)page==i ? ON_ACCENT : INK,14);
  }
  if (page==HISTORY) {
    if (!history_count) row_label(12,50,w-24,70,tr(T_calc_empty_history),DIM,1,true);
    for (unsigned i=0;i<history_count;++i) {
      struct ControlRect r=cell(0,1,w,50+54*(int)i,48,0);
      cap(r,10,PAPER);
      row_label(r.x+10,r.y,r.w-20,22,history[i].formula,DIM,1,false);
      row_label(r.x+10,r.y+20,r.w-20,26,history[i].result,INK,1,false);
    }
    return;
  }
  cap((struct ControlRect){12,48,w-24,76},12,PAPER);
  struct ControlRect field=calculator_field(w);
  int cursor,left;
  size_t first=field_start(field.w,&cursor,&left);
  label(field.x+left,field.y+4,calculator.expression+first,DIM,1,field.x+field.w);
  if (window_focus()==WIN_CALCULATOR && !*calculator.answer)
    input_caret(field.x+left+cursor-1,field.y+3,1,18,ACCENT,calculator.expression);
  control_icon_action(back_button(w),IC_BACK,T_backspace,false);
  if (*calculator_copy_text()) control_icon_action(copy_button(w),IC_COPY,T_clipboard_copy,false);
  char number[EXPRESSION_BYTES+190];
  display_number(current_value(),number,sizeof number);
  const char *result=calculator.notice ? tr(calculator.notice) : calculating() ? tr(T_calculator_working) : number;
  int px=calculator.notice || calculating() ? 14 : 34;
  while (px>10 && text_width_pixels(result,px)>field.w) --px;
  int offset=field.w-text_width_pixels(result,px);
  if (offset<0) offset=0;
  row_label_pixels(field.x+offset,79,field.w-offset+1,42,result,calculator.notice ? DANGER_INK : INK,px,false);
  int count=page==CONVERT ? 4 : 5;
  for (int i=0;i<count;++i) {
    struct ControlRect r=cell(i,count,w,134,24,6);
    cap(r,12,ROW_SURFACE);
    caption(r,page==CONVERT ? conversions[i].label : page==SCIENTIFIC ? science_keys[i] : memory_keys[i],INK,14);
  }
  for (unsigned i=0;i<20;++i) {
    struct ControlRect r=key_box(i,w,h);
    bool op=i%4==3;
    cap(r,9,i==KEY_EQUALS ? ACCENT : op ? TINT : i<3 || i==16 ? NAV : PAPER);
    caption(r,labels[i],i==KEY_EQUALS ? ON_ACCENT : !i ? DANGER_INK : op ? ACCENT : INK,r.h<34 ? 17 : 23);
  }
}

static void replace_expression(const char *text) {
  edit();
  strcpy(calculator.expression,text);
  calculator.cursor=strlen(text);
}
static void auxiliary(int i) {
  if (page==SCIENTIFIC) { insert(science_terms[i]); return; }
  if (page==CONVERT) {
    const char *value=calculator_copy_text();
    if (!*value) return;
    char formula[EXPRESSION_BYTES+1];
    int length=snprintf(formula,sizeof formula,conversions[i].formula,value);
    if (length>EXPRESSION_BYTES) calculator.notice=T_calculator_limit;
    else { replace_expression(formula); calculator_submit(); }
  } else if (i==0) { memory=0; pending_memory=0; }
  else if (i==1) {
    char value[RESULT_BYTES];
    snprintf(value,sizeof value,"%.15g",memory);
    if (*calculator.answer) replace_expression(value);
    else insert(value);
  } else if (*current_value()) store_memory(i,strtod(current_value(),NULL));
  else { calculator_submit(); pending_memory=i; }
  desktop_invalidate();
}
void calculator_tap(int x,int y,int w,int h) {
  for (int i=0;i<4;++i) if (control_contains(cell(i,4,w,10,28,2),x,y)) {
    page=(enum CalcPage)i;
    desktop_invalidate();
    return;
  }
  if (page==HISTORY) {
    for (unsigned i=0;i<history_count;++i)
      if (control_contains(cell(0,1,w,50+54*(int)i,48,0),x,y)) {
        replace_expression(history[i].formula);
        strcpy(calculator.answer,history[i].result);
        page=STANDARD;
        break;
      }
    return;
  }
  if (calculator_input_hit(x,y,w)) {
    struct ControlRect r=calculator_field(w);
    int cursor,left;
    size_t at=field_start(r.w,&cursor,&left);
    int remaining=x-r.x-left;
    while (calculator.expression[at]) {
      int width=text_width((char[]){calculator.expression[at],0});
      if (remaining<(width+1)/2) break;
      remaining-=width;
      ++at;
    }
    calculator.cursor=at;
    edit();
    return;
  }
  if (control_contains(back_button(w),x,y)) { erase(true); return; }
  if (control_contains(copy_button(w),x,y)) {
    if (*calculator_copy_text()) clipboard_copy(calculator_copy_text());
    return;
  }
  int count=page==CONVERT ? 4 : 5;
  for (int i=0;i<count;++i)
    if (control_contains(cell(i,count,w,134,24,6),x,y)) { auxiliary(i); return; }
  for (unsigned i=0;i<20;++i) if (control_contains(key_box(i,w,h),x,y)) {
    if (!i) calculator_key(KEY_ESCAPE,true,false);
    else if (i==KEY_EQUALS) calculator_submit();
    else if (i==16) {
      char formula[EXPRESSION_BYTES+1];
      const char *value=calculator_copy_text();
      if (!*value) insert("-");
      else if (snprintf(formula,sizeof formula,"-(%s)",value)<=EXPRESSION_BYTES) {
        replace_expression(formula);
        calculator_submit();
      } else { calculator.notice=T_calculator_limit; desktop_invalidate(); }
    } else insert(tokens[i]);
    return;
  }
}
