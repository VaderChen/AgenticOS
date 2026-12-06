#define _POSIX_C_SOURCE 200809L
#include "calculator-view.h"
#include "clipboard.h"
#include "collection.h"
#include "input-text.h"
#include "monitor-view.h"
#include "strings.h"
#include "surface.h"
#include <errno.h>
#include <fcntl.h>
#include "../kernel/input.h"
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { EXPRESSION_BYTES = 512, RESULT_BYTES = 48, GRID_TOP = 124,
       COLUMNS = 5, ROWS = 5, TIMEOUT_MS = 3000 };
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
  static const char keypad[] = {
    [KEY_KP_0]='0',[KEY_KP_1]='1',[KEY_KP_2]='2',[KEY_KP_3]='3',[KEY_KP_4]='4',
    [KEY_KP_5]='5',[KEY_KP_6]='6',[KEY_KP_7]='7',[KEY_KP_8]='8',[KEY_KP_9]='9',
    [KEY_KP_DECIMAL]='.',[KEY_KP_PLUS]='+',[KEY_KP_MINUS]='-',
    [KEY_KP_MULTIPLY]='*',[KEY_KP_DIVIDE]='/',
  };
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
    calculator_character(key < sizeof keypad && keypad[key] ? keypad[key] : text_key(key,shift));
    break;
  }
  return true;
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

enum { KEY_CLEAR_ALL, KEY_ERASE_DIGIT, KEY_EQUALS = 24 };
static const struct { const char *label, *expression; } keys[] = {
  {"AC",NULL},{NULL,NULL},{"(","("},{")",")"},{"÷","/"},
  {"7","7"},{"8","8"},{"9","9"},{"√","sqrt("},{"×","*"},
  {"4","4"},{"5","5"},{"6","6"},{"^","^"},{"−","-"},
  {"1","1"},{"2","2"},{"3","3"},{"%","%"},{"+","+"},
  {"0","0"},{NULL,NULL},{".","."},{"π","pi"},{"=",NULL},
};

static struct ControlRect calculator_field(int w) { return (struct ControlRect){12,10,w-24,38}; }
static struct ControlRect copy_button(int w) { return (struct ControlRect){w-55,59,36,36}; }
static struct ControlRect key_box(unsigned key,int w,int h) {
  const int gap = 6, width = (w-24-(COLUMNS-1)*gap)/COLUMNS;
  int height = (h-GRID_TOP-12-(ROWS-1)*gap)/ROWS;
  if (height > 65) height = 65;
  if (height < 1) height = 1;
  return (struct ControlRect){12+(int)(key%COLUMNS)*(width+gap),GRID_TOP+(int)(key/COLUMNS)*(height+gap),
                             key == 20 ? width*2+gap : width,height};
}

static size_t visible_expression(int width,int *cursor_x) {
  char left[EXPRESSION_BYTES+1];
  memcpy(left,calculator.expression,calculator.cursor);
  left[calculator.cursor] = 0;
  *cursor_x = text_width(left);
  size_t first = 0;
  while (first < calculator.cursor && *cursor_x > width) {
    char digit[] = {left[first++],0};
    *cursor_x -= text_width(digit);
  }
  return first;
}

bool calculator_input_hit(int x,int y,int w) { return control_contains(calculator_field(w),x,y); }

void calculator_draw(int w,int h) {
  struct ControlRect field = calculator_field(w);
  struct ControlRect copy = copy_button(w);
  bool focused = window_focus() == WIN_CALCULATOR;
  control_field(field.x,field.y,field.w,field.h,focused);
  int cursor;
  size_t first = visible_expression(field.w-24,&cursor);
  const char *text = calculator.expression+first;
  if (*text) label(field.x+10,field.y+11,text,INK,1,field.x+field.w-10);
  else label(field.x+14,field.y+11,tr(T_calculator_expression),DIM,1,field.x+field.w-10);
  if (focused) input_caret(field.x+10+cursor,field.y+8,2,20,ACCENT,text);
  if (*calculator_copy_text()) control_icon_action(copy,IC_COPY,T_clipboard_copy,false);
  const char *result = *calculator.answer ? calculator.answer : *calculator.expression ? "—" : "0";
  int width = copy.x-28;
  int scale = text_width(result)*2 <= width ? 2 : 1;
  int left = copy.x-12-text_width(result)*scale;
  row_label(left,49,copy.x-left-5,57,result,INK,scale,false);
  if (calculating()) {
    linux_activity(15,98,ACCENT);
    label(42,100,tr(T_calculator_working),DIM,1,w-12);
  } else if (calculator.notice) label(14,100,tr(calculator.notice),DIM,1,w-12);
  for (unsigned i=0; i<sizeof keys/sizeof *keys; ++i) {
    if (!keys[i].label && i != KEY_ERASE_DIGIT) continue;
    struct ControlRect key = key_box(i,w,h);
    if (i == KEY_ERASE_DIGIT) control_icon_action(key,IC_BACK,T_backspace,false);
    else {
      bool primary = i == KEY_EQUALS;
      control_face(key.x,key.y,key.w,key.h,primary);
      row_label(key.x,key.y,key.w,key.h,keys[i].label,primary ? PAPER : INK,1,true);
      if (i == KEY_CLEAR_ALL) control_hint(key,T_calculator_clear);
      if (primary) control_hint(key,T_calculator_equals);
    }
  }
}

void calculator_tap(int x,int y,int w,int h) {
  if (calculator_input_hit(x,y,w)) {
    struct ControlRect field = calculator_field(w);
    int cursor, remaining = x-field.x-10;
    size_t at = visible_expression(field.w-24,&cursor);
    while (calculator.expression[at]) {
      int width = text_width((char[]){calculator.expression[at],0});
      if (remaining < (width+1)/2) break;
      remaining -= width;
      ++at;
    }
    calculator.cursor = at;
    edit();
    return;
  }
  if (control_contains(copy_button(w),x,y)) {
    if (*calculator_copy_text()) clipboard_copy(calculator_copy_text());
    return;
  }
  for (unsigned i=0; i<sizeof keys/sizeof *keys; ++i) {
    if (!keys[i].label && i != KEY_ERASE_DIGIT) continue;
    if (!control_contains(key_box(i,w,h),x,y)) continue;
    if (i == KEY_CLEAR_ALL) calculator_key(KEY_ESCAPE,true,false);
    else if (i == KEY_ERASE_DIGIT) erase(true);
    else if (i == KEY_EQUALS) calculator_submit();
    else insert(keys[i].expression);
    return;
  }
}
