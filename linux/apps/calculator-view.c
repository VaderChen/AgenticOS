#define _POSIX_C_SOURCE 200809L
#include "calculator-view.h"
#include "../input/clipboard.h"
#include "../ui/collection.h"
#include "../ui/input-text.h"
#include "../monitor/monitor-view.h"
#include "strings.h"
#include "../ui/surface.h"
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <fcntl.h>
#include "../../kernel/input.h"
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { EXPRESSION_BYTES = 512, RESULT_BYTES = 67, GRID_TOP = 165,
       COLUMNS = 4, ROWS = 5, TIMEOUT_MS = 3000 };
enum CalcPage { STANDARD, SCIENTIFIC, CONVERT, HISTORY, PROGRAMMER, CALC_PAGES };
enum { HISTORY_ROWS = 5 };
static enum CalcPage page;
enum { PROGRAMMER_BASES = 4, PROGRAMMER_WIDTHS = 4, PROGRAMMER_COLUMNS = 6, PROGRAMMER_GRID = 256 };
static const char *const programmer_bits[PROGRAMMER_WIDTHS] = {"8","16","32","64"};
static const struct { const char *title, *radix, *prefix, *digits; } bases[PROGRAMMER_BASES] = {
  {"DEC","10","","-0123456789"}, {"HEX","16","0x","0123456789ABCDEF"},
  {"OCT","8","0o","01234567"}, {"BIN","2","0b","01"},
};
static unsigned radix, word_size = PROGRAMMER_WIDTHS-1;
static bool signed_words;
static char representations[PROGRAMMER_BASES][RESULT_BYTES];
static double memory;
static int pending_memory;
static unsigned history_count;
static struct HistoryEntry { char formula[EXPRESSION_BYTES+1], result[RESULT_BYTES]; } history[HISTORY_ROWS];

static struct CalcState {
  char expression[EXPRESSION_BYTES+1], answer[RESULT_BYTES];
  size_t cursor;
  unsigned notice;
  bool queued;
} calculator, other_mode;
static struct {
  pid_t child;
  int fd;
  uint64_t deadline;
  size_t used;
  char reply[160];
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
  bool chain = answered && strchr(page==PROGRAMMER ? "+-*/%^&|<>" : "+-*/^%",*text);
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

static void select_page(enum CalcPage next);
static void programmer_option(unsigned option);
static void programmer_radix(unsigned base);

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
  const char *allowed = page==PROGRAMMER ? "0123456789ABCDEFabcdefXxOo +-*/%^()&|~<>" :
                                           "0123456789 .+-*/%^(),abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
  return c != 0 && c < 128 && strchr(allowed,(int)c);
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
    case 0x221a: term = "sqrt"; if (page==PROGRAMMER) problem=T_calculator_syntax; break;
    case 0x3c0: term = "pi"; if (page==PROGRAMMER) problem=T_calculator_syntax; break;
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

// 每頁一至兩組雙向換算。只組裝算式，與終端機和 Agent 共用比例及單位驗證。
#define UNIT_PAIR(a,b) {a "→" b,a,b},{b "→" a,b,a}
static const struct Conversion { const char *label,*from,*to; } conversions[][4] = {
  {UNIT_PAIR("km","mi"),{"°C→°F","C","F"},{"°F→°C","F","C"}},
  {UNIT_PAIR("cm","in"),UNIT_PAIR("m","ft")},
  {UNIT_PAIR("kg","lb"),UNIT_PAIR("g","oz")},
  {UNIT_PAIR("L","mL"),UNIT_PAIR("m3","L")},
  {UNIT_PAIR("h","min"),UNIT_PAIR("min","s")},
  {UNIT_PAIR("GB","MB"),UNIT_PAIR("GiB","MiB")},
  {UNIT_PAIR("GB","GiB"),UNIT_PAIR("MB","MiB")},
  {UNIT_PAIR("ha","m2"),UNIT_PAIR("m2","ft2")},
  {UNIT_PAIR("kmh","mph"),UNIT_PAIR("kmh","mps")},
  {UNIT_PAIR("Mbps","MB/s")},
  {UNIT_PAIR("MiB/s","Mbps")},
  {UNIT_PAIR("GHz","MHz"),UNIT_PAIR("kHz","Hz")},
  {UNIT_PAIR("kW","W"),UNIT_PAIR("W","mW")},
  {UNIT_PAIR("kWh","MJ"),UNIT_PAIR("Wh","J")},
  {UNIT_PAIR("atm","hPa"),UNIT_PAIR("bar","kPa")},
  {UNIT_PAIR("km/L","L/100km")},
  {UNIT_PAIR("km/kWh","kWh/100km")},
  {UNIT_PAIR("Wh/km","kWh/100km")}
};
#undef UNIT_PAIR
enum ScienceGroup { BASIC_FUNCTIONS, TRIG, INVERSE_TRIG, LOGARITHMS, SCIENCE_GROUPS };
static unsigned conversion_page, science_page;
static bool use_degrees = true;
static bool paged_keys(void) { return page==CONVERT || page==SCIENTIFIC; }
static int auxiliary_count(void) {
  if (page==CONVERT) return conversions[conversion_page][2].label ? 4 : 2;
  return page==SCIENTIFIC && science_page!=BASIC_FUNCTIONS ? 4 : 5;
}
static bool angle_key(int i) {
  return page==SCIENTIFIC && (science_page==TRIG || science_page==INVERSE_TRIG) && i==3;
}
static void change_auxiliary_page(bool next) {
  unsigned count=page==CONVERT ? sizeof conversions/sizeof conversions[0] : SCIENCE_GROUPS;
  unsigned *index=page==CONVERT ? &conversion_page : &science_page;
  *index=(*index+(next ? 1 : count-1))%count;
  desktop_invalidate();
}

bool calculator_key(unsigned key,bool down,bool shift) {
  if (!down) return true;
  if (paged_keys() && (key==KEY_PAGEUP || key==KEY_PAGEDOWN)) {
    change_auxiliary_page(key==KEY_PAGEDOWN);
    return true;
  }
  if (page==PROGRAMMER) {
    if (key==KEY_F2) { programmer_option((word_size+1)%PROGRAMMER_WIDTHS); return true; }
    if (key==KEY_F3) { programmer_option(PROGRAMMER_WIDTHS); return true; }
    if (key>=KEY_F5 && key<=KEY_F8) { programmer_radix(key-KEY_F5); return true; }
  }
  switch (key) {
  case KEY_TAB: select_page((enum CalcPage)((page+(shift ? CALC_PAGES-1 : 1))%CALC_PAGES)); break;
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

static void copy_radix(char out[RESULT_BYTES],unsigned which) {
  snprintf(out,RESULT_BYTES,"%s%s",bases[which].prefix,representations[which]);
}

static bool programmer_reply(const char *data) {
  unsigned bits = 8u<<word_size;
  const size_t widths[PROGRAMMER_BASES] = {0,bits/4,(bits+2)/3,bits};
  for (unsigned i=0;i<PROGRAMMER_BASES;++i) {
    size_t len = strspn(data,bases[i].digits);
    if (!len || (i ? len != widths[i] : len > 20 || (data[0]=='-' && (len==1 || !signed_words)))) return false;
    if (data[len] != (i+1<PROGRAMMER_BASES ? '\t' : 0)) return false;
    memcpy(representations[i],data,len);
    representations[i][len]=0;
    if (i+1<PROGRAMMER_BASES) data+=len+1;
  }
  copy_radix(calculator.answer,radix);
  return true;
}

static void apply_reply(void) {
  const char *reply = worker.reply;
  if (worker.used < 4 || reply[worker.used-1] != '\n' || memchr(reply,0,worker.used)) return;
  worker.reply[worker.used-1] = 0;
  const char *value = reply+2;
  if (page==PROGRAMMER && !strncmp(reply,"P\t",2) && programmer_reply(value)) {
    calculator.notice = 0;
  } else if (page!=PROGRAMMER && !strncmp(reply,"R\t",2) && *value && strlen(value) < RESULT_BYTES &&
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
  char *floating[] = {"agenticos","--calculate","--ui","--",calculator.expression,NULL};
  char *integer[] = {"agenticos","--calculate","--programmer","--bits",(char *)programmer_bits[word_size],
                    "--base",(char *)bases[radix].radix,"--ui",NULL,NULL,NULL,NULL};
  unsigned option = 8;
  if (signed_words) integer[option++] = "--signed";
  integer[option++] = "--";
  integer[option] = calculator.expression;
  worker.child = desktop_start_helper("/opt/agenticos/agenticos",page==PROGRAMMER ? integer : floating,&worker.fd,false);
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
static const unsigned tabs[CALC_PAGES] = {T_calc_standard,T_calc_scientific,T_calc_convert,T_calc_history,T_calc_programmer};
static const char *const bit_keys[] = {
  "A","B","C","D","E","F","7","8","9","(",")","~","4","5","6","&","^","|",
  "1","2","3","<<",">>","%","0","+","−","×","÷","="
};
static const char *const memory_keys[] = {"MC","MR","M+","M−","MS"};
static const struct ScienceKey { const char *label,*term,*degrees; } science_keys[SCIENCE_GROUPS][5] = {
  [BASIC_FUNCTIONS]={{"√","sqrt(",NULL},{"xʸ","^",NULL},{"%","%",NULL},{"π","pi",NULL},{"e","e",NULL}},
  [TRIG]={{"sin","sin(","sind("},{"cos","cos(","cosd("},{"tan","tan(","tand("}},
  [INVERSE_TRIG]={{"asin","asin(","asind("},{"acos","acos(","acosd("},{"atan","atan(","atand("}},
  [LOGARITHMS]={{"ln","ln(",NULL},{"log","log(",NULL},{"log2","log2(",NULL},{"exp","exp(",NULL}},
};
static const char *auxiliary_label(int i) {
  if (page==CONVERT) return conversions[conversion_page][i].label;
  if (angle_key(i)) return use_degrees ? "DEG" : "RAD";
  return page==SCIENTIFIC ? science_keys[science_page][i].label : memory_keys[i];
}
static struct ControlRect cell(int index,int count,int w,int y,int height,int gap) {
  int span = w-24+gap;
  int start = span*index/count, end = span*(index+1)/count;
  return (struct ControlRect){12+start,y,end-start-gap,height};
}
static struct ControlRect auxiliary_arrow(int w,bool next) {
  return (struct ControlRect){next ? w-36 : 12,134,24,24};
}
static struct ControlRect auxiliary_box(int i,int w) {
  if (!paged_keys()) return cell(i,5,w,134,24,6);
  struct ControlRect box=cell(i,auxiliary_count(),w-56,134,24,4);
  box.x+=28;
  return box;
}
static void mode_boxes(struct ControlRect boxes[CALC_PAGES],int w) {
  enum { GAP = 2 };
  int minimum[CALC_PAGES], total=0;
  for (int i=0;i<CALC_PAGES;++i) {
    minimum[i]=text_width_pixels(tr(tabs[i]),10)+6;
    total+=minimum[i];
  }
  int extra=w-24-GAP*(CALC_PAGES-1)-total, x=12;
  for (int i=0;i<CALC_PAGES;++i) {
    if (extra<0) boxes[i]=cell(i,CALC_PAGES,w,10,28,GAP);
    else {
      int width=minimum[i]+extra*(i+1)/CALC_PAGES-extra*i/CALC_PAGES;
      boxes[i]=(struct ControlRect){x,10,width,28};
      x+=width+GAP;
    }
  }
}
static struct ControlRect key_box(unsigned key,int w,int h) {
  int row = key/COLUMNS, span = h-GRID_TOP-6;
  return cell(key%COLUMNS,COLUMNS,w,GRID_TOP+row*span/ROWS,
              (row+1)*span/ROWS-row*span/ROWS-6,6);
}
static struct ControlRect calculator_field(int w) { return (struct ControlRect){19,54,w-(page==PROGRAMMER ? 106 : 73),24}; }
static struct ControlRect copy_button(int w) { return (struct ControlRect){w-46,86,29,30}; }
static struct ControlRect back_button(int w) { return (struct ControlRect){w-46,50,29,30}; }
static struct ControlRect programmer_clear(int w) { return (struct ControlRect){w-80,51,29,28}; }
static struct ControlRect word_option(unsigned i,int w) { return cell((int)i,5,w,87,27,4); }
static struct ControlRect radix_row(unsigned i,int w) {
  return cell(0,1,w,120+22*(int)i,i==PROGRAMMER_BASES-1 ? 40 : 21,0);
}
static struct ControlRect radix_copy(unsigned i,int w) {
  struct ControlRect r=radix_row(i,w);
  return (struct ControlRect){r.x+r.w-27,r.y+(r.h-20)/2,24,20};
}
static struct ControlRect bit_box(unsigned i,int w,int h) {
  int row=i/PROGRAMMER_COLUMNS, span=h-PROGRAMMER_GRID-6;
  return cell(i%PROGRAMMER_COLUMNS,PROGRAMMER_COLUMNS,w,PROGRAMMER_GRID+row*span/ROWS,
              (row+1)*span/ROWS-row*span/ROWS-4,4);
}
static void cap(struct ControlRect r,int radius,unsigned fill) {
  rounded(r.x,r.y,r.w,r.h+1,radius,CONTROL_EDGE);
  rounded(r.x+1,r.y+1,r.w-2,r.h-1,radius-1,fill);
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

static void draw_representation(struct ControlRect r,const char *text) {
  int px=14;
  while (px>8 && text_width_pixels(text,px)>r.w) --px;
  row_label_pixels(r.x,r.y,r.w,r.h,text,INK,px,false);
}

static void draw_binary(struct ControlRect row,const char *value) {
  const unsigned length=(unsigned)strlen(value);
  if (length>32) row.h/=2;
  for (unsigned first=0;first<length;first+=32,row.y+=row.h) {
    char groups[40];
    unsigned count=length-first>32 ? 32 : length-first, used=0;
    for (unsigned i=0;i<count;++i) {
      if (i && i%4==0) groups[used++]=' ';
      groups[used++]=value[first+i];
    }
    groups[used]=0;
    draw_representation(row,groups);
  }
}

static void draw_programmer(int w,int h) {
  struct ControlRect clear=programmer_clear(w);
  cap(clear,8,NAV);
  caption(clear,"AC",DANGER_INK,13);
  control_hint(clear,T_calculator_clear);
  for (unsigned i=0;i<=PROGRAMMER_WIDTHS;++i) {
    const bool selected=i==PROGRAMMER_WIDTHS ? signed_words : i==word_size;
    struct ControlRect box=word_option(i,w);
    cap(box,9,selected ? ACCENT : NAV);
    char width[20];
    if (i<PROGRAMMER_WIDTHS) snprintf(width,sizeof width,tr(T_calc_bits),programmer_bits[i]);
    caption(box,i==PROGRAMMER_WIDTHS ? tr(T_calc_signed) : width,selected ? ON_ACCENT : INK,14);
  }
  for (unsigned i=0;i<PROGRAMMER_BASES;++i) {
    struct ControlRect row=radix_row(i,w), copy=radix_copy(i,w);
    cap(row,7,radix==i ? TINT : PAPER);
    row_label_pixels(row.x+8,row.y,34,row.h,bases[i].title,radix==i ? ACCENT : DIM,12,false);
    const bool have_result=*calculator.answer;
    const char *value=have_result ? representations[i] : "—";
    struct ControlRect value_box={row.x+49,row.y,copy.x-row.x-55,row.h};
    if (i==PROGRAMMER_BASES-1 && have_result) draw_binary(value_box,value);
    else draw_representation(value_box,value);
    if (have_result) control_icon_action(copy,IC_COPY,T_clipboard_copy,false);
  }
  unsigned notice=calculator.notice ? calculator.notice : calculating() ? T_calculator_working : 0;
  if (notice) row_label(14,229,w-28,22,tr(notice),calculator.notice ? DANGER_INK : DIM,1,false);
  for (unsigned i=0;i<sizeof bit_keys/sizeof *bit_keys;++i) {
    struct ControlRect r=bit_box(i,w,h);
    bool equals=i+1==sizeof bit_keys/sizeof *bit_keys;
    bool operation=i>=PROGRAMMER_COLUMNS && strspn(bit_keys[i],"0123456789")==0;
    cap(r,8,equals ? ACCENT : operation ? TINT : PAPER);
    caption(r,bit_keys[i],equals ? ON_ACCENT : operation ? ACCENT : INK,r.h<30 ? 15 : 19);
  }
}

void calculator_draw(int w,int h) {
  rounded(12,8,w-24,32,9,NAV);
  struct ControlRect modes[CALC_PAGES];
  mode_boxes(modes,w);
  for (int i=0;i<CALC_PAGES;++i) {
    struct ControlRect r=modes[i];
    if ((int)page==i) cap(r,8,ACCENT);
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
  cap((struct ControlRect){12,48,w-24,page==PROGRAMMER ? 34 : 76},10,PAPER);
  struct ControlRect field=calculator_field(w);
  int cursor,left;
  size_t first=field_start(field.w,&cursor,&left);
  label(field.x+left,field.y+4,calculator.expression+first,DIM,1,field.x+field.w);
  if (window_focus()==WIN_CALCULATOR && !*calculator.answer)
    input_caret(field.x+left+cursor-1,field.y+3,1,18,ACCENT,calculator.expression);
  control_icon_action(back_button(w),IC_BACK,T_backspace,false);
  if (page==PROGRAMMER) { draw_programmer(w,h); return; }
  if (*calculator_copy_text()) control_icon_action(copy_button(w),IC_COPY,T_clipboard_copy,false);
  char number[EXPRESSION_BYTES+190];
  display_number(current_value(),number,sizeof number);
  const char *result=calculator.notice ? tr(calculator.notice) : calculating() ? tr(T_calculator_working) : number;
  int px=calculator.notice || calculating() ? 14 : 34;
  while (px>10 && text_width_pixels(result,px)>field.w) --px;
  int offset=field.w-text_width_pixels(result,px);
  if (offset<0) offset=0;
  row_label_pixels(field.x+offset,79,field.w-offset+1,42,result,calculator.notice ? DANGER_INK : *calculator.answer ? ACCENT : INK,px,false);
  int count=auxiliary_count();
  if (paged_keys()) {
    control_icon_action(auxiliary_arrow(w,false),IC_BACK,T_previous,false);
    control_icon_action(auxiliary_arrow(w,true),IC_FORWARD,T_next,false);
  }
  for (int i=0;i<count;++i) {
    struct ControlRect r=auxiliary_box(i,w);
    cap(r,7,angle_key(i) ? TINT : ROW_SURFACE);
    caption(r,auxiliary_label(i),angle_key(i) ? ACCENT : INK,14);
  }
  for (unsigned i=0;i<20;++i) {
    struct ControlRect r=key_box(i,w,h);
    bool op=i%4==3;
    cap(r,7,i==KEY_EQUALS ? ACCENT : op ? TINT : i<3 || i==16 ? NAV : PAPER);
    caption(r,labels[i],i==KEY_EQUALS ? ON_ACCENT : !i ? DANGER_INK : op ? ACCENT : INK,r.h<34 ? 17 : 23);
  }
}

static void replace_expression(const char *text) {
  edit();
  strcpy(calculator.expression,text);
  calculator.cursor=strlen(text);
}
static void select_page(enum CalcPage next) {
  if ((next==PROGRAMMER)!=(page==PROGRAMMER)) {
    cancel_calculation();
    struct CalcState previous=calculator;
    calculator=other_mode;
    other_mode=previous;
  }
  page=next;
  desktop_invalidate();
}

static void programmer_option(unsigned option) {
  if (option==word_size) return;
  bool refresh=*calculator.answer || calculating();
  edit();
  if (option==PROGRAMMER_WIDTHS) signed_words=!signed_words;
  else word_size=option;
  if (refresh) calculator_submit();
}

static void programmer_radix(unsigned base) {
  if (radix==base) return;
  radix=base;
  if (*calculator.answer) {
    copy_radix(calculator.answer,radix);
    strcpy(calculator.expression,calculator.answer);
    calculator.cursor=strlen(calculator.expression);
  } else edit();
  desktop_invalidate();
}

static void tap_programmer(int x,int y,int w,int h) {
  if (control_contains(programmer_clear(w),x,y)) { calculator_key(KEY_ESCAPE,true,false); return; }
  for (unsigned i=0;i<=PROGRAMMER_WIDTHS;++i) if (control_contains(word_option(i,w),x,y)) {
    programmer_option(i);
    return;
  }
  for (unsigned i=0;i<PROGRAMMER_BASES;++i) if (control_contains(radix_row(i,w),x,y)) {
    if (*calculator.answer && control_contains(radix_copy(i,w),x,y)) {
      char text[RESULT_BYTES];
      copy_radix(text,i);
      clipboard_copy(text);
    } else programmer_radix(i);
    return;
  }
  for (unsigned i=0;i<sizeof bit_keys/sizeof *bit_keys;++i) if (control_contains(bit_box(i,w,h),x,y)) {
    const char *token=bit_keys[i];
    if (*token=='=') calculator_submit();
    else if (!strcmp(token,"−")) insert("-");
    else if (!strcmp(token,"×")) insert("*");
    else if (!strcmp(token,"÷")) insert("/");
    else insert(token);
    return;
  }
}

static void auxiliary(int i) {
  if (page==SCIENTIFIC) {
    if (angle_key(i)) {
      use_degrees=!use_degrees;
      desktop_invalidate();
      return;
    }
    const struct ScienceKey *key=&science_keys[science_page][i];
    const char *term=use_degrees && key->degrees ? key->degrees : key->term;
    if (*calculator.answer && strchr(term,'(')) {
      char formula[EXPRESSION_BYTES+1];
      snprintf(formula,sizeof formula,"%s%s)",term,calculator.answer);
      replace_expression(formula);
      calculator_submit();
    } else insert(term);
    return;
  }
  if (page==CONVERT) {
    const char *value=calculator_copy_text();
    if (!*value) return;
    char formula[EXPRESSION_BYTES+1];
    const struct Conversion *unit=&conversions[conversion_page][i];
    int length=snprintf(formula,sizeof formula,"convert(%s,%s,%s)",value,unit->from,unit->to);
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
  struct ControlRect modes[CALC_PAGES];
  mode_boxes(modes,w);
  for (int i=0;i<CALC_PAGES;++i) if (control_contains(modes[i],x,y)) {
    select_page((enum CalcPage)i);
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
  if (page==PROGRAMMER) { tap_programmer(x,y,w,h); return; }
  if (control_contains(copy_button(w),x,y)) {
    if (*calculator_copy_text()) clipboard_copy(calculator_copy_text());
    return;
  }
  int count=auxiliary_count();
  if (paged_keys()) {
    for (int i=0;i<2;++i) if (control_contains(auxiliary_arrow(w,i),x,y)) {
      change_auxiliary_page(i);
      return;
    }
  }
  for (int i=0;i<count;++i)
    if (control_contains(auxiliary_box(i,w),x,y)) { auxiliary(i); return; }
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
