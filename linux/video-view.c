#define _GNU_SOURCE
#include "video-view.h"
#include "clipboard.h"
#include "collection.h"
#include "file-picker.h"
#include "files-view.h"
#include "input-text.h"
#include "monitor-view.h"
#include "strings.h"
#include "surface.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum Field { PROMPT, MODELS, FIRST, LAST, FIELDS };
enum Job { NONE, PROBE, ESTIMATE, GENERATE, FETCH_TEXT, FETCH_KEYFRAMES };
enum DownloadChoice { DOWNLOAD_CANCEL, DOWNLOAD_TEXT, DOWNLOAD_KEYFRAMES, DOWNLOAD_CHOICES };
static const unsigned headings[FIELDS] = {T_video_prompt,T_video_models,T_video_first,T_video_last};
static const char *const sizes[] = {"384x256","640x352","832x480"};
static const char *const lengths[] = {"0.9 s","2.3 s","5.2 s"};
static const char *const frames[] = {"22","56","124"};
static char fields[FIELDS][DESKTOP_EDIT_BYTES];
static char message[960], saved[PATH_MAX], line[2*PATH_MAX+32];
static char recent_images[PATH_MAX];
static size_t used;
static int focus = -1, size_index, length_index, stream = -1, percent;
static bool setup, available, has_result, cancelling;
static bool choosing_download;
static enum DownloadChoice download_focus;
static unsigned long long text_bytes, keyframe_bytes, received_bytes, transfer_bytes, free_bytes, needed_bytes;
static pid_t worker;
static enum Job job;
static unsigned status = T_video_check;
static void start(enum Job next);

static bool downloading(enum Job mode) { return mode == FETCH_TEXT || mode == FETCH_KEYFRAMES; }
static bool sizes_record(const char *value,unsigned long long *left,unsigned long long *right) {
  char extra;
  return sscanf(value,"%llu %llu %c",left,right,&extra) == 2 && *left <= *right && *right > 0;
}

static unsigned hex_digit(unsigned char c) {
  if (c >= '0' && c <= '9') return c-'0';
  if (c >= 'a' && c <= 'f') return c-'a'+10;
  return 16;
}
static bool output_path(const char *encoded) {
  size_t length = strlen(encoded);
  if (!length || length%2 || length/2 >= sizeof saved) return false;
  for (size_t i = 0; i < length; i+=2) {
    unsigned high = hex_digit(encoded[i]), low = hex_digit(encoded[i+1]);
    unsigned byte = high*16+low;
    if (high >= 16 || low >= 16 || !byte || byte < 32 || byte == 127) { saved[0] = 0; return false; }
    saved[i/2] = (char)byte;
  }
  saved[length/2] = 0;
  return saved[0] == '/';
}

static void take_record(const char *text) {
  if (text[1] != '\t') return;
  const char *value = text+2;
  if (text[0] == 'L' || text[0] == 'E') {
    if (text[0] == 'E') status = T_video_failed;
    snprintf(message,sizeof message,"%s",value);
  } else if (text[0] == 'P') {
    char *end = NULL;
    long step = strtol(value,&end,10);
    if (end != value && !*end && step >= percent && step <= 100) percent = (int)step;
  } else if (text[0] == 'M') {
    unsigned long long plain, images;
    if (sizes_record(value,&plain,&images) && plain > 0) {
      text_bytes = plain;
      keyframe_bytes = images;
    }
  } else if (text[0] == 'B' && downloading(job)) {
    unsigned long long received,total;
    if (sizes_record(value,&received,&total)) {
      received_bytes = received;
      transfer_bytes = total;
    }
  } else if (text[0] == 'F' && downloading(job)) {
    unsigned long long space,needed;
    if (sizes_record(value,&space,&needed)) {
      free_bytes = space;
      needed_bytes = needed;
    }
  } else if (text[0] == 'O') {
    if (!output_path(value)) saved[0] = 0;
  } else if (text[0] == 'S') {
    has_result = true;
    if (!strcmp(value,"ready")) { status = T_video_ready; available = true; }
    else if (!strcmp(value,"no_engine")) status = T_video_no_engine;
    else if (!strcmp(value,"no_models")) status = T_video_no_models;
    else if (!strcmp(value,"models_ready")) status = T_video_models_ready;
    else if (!strcmp(value,"model_no_space")) status = T_video_model_no_space;
    else if (!strcmp(value,"model_location")) status = T_video_model_location;
    else if (!strcmp(value,"done") && saved[0] == '/') status = T_video_done;
    else if (!strcmp(value,"estimated")) status = T_video_estimated;
    else if (!strcmp(value,"cancelled")) status = downloading(job) ? T_video_model_paused : T_video_cancelled;
    else status = T_video_failed;
  }
}

int video_view_fd(void) { return stream; }
bool video_view_reap_pending(void) { return worker > 0 && stream < 0; }
void video_view_poll(void) {
  if (worker <= 0) return;
  bool changed = false;
  if (stream >= 0) {
    char bytes[4096];
    for (int pass = 0; pass < 4; ++pass) {
      ssize_t read_count = read(stream,bytes,sizeof bytes);
      if (read_count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) break;
      if (read_count <= 0) { close(stream); stream = -1; break; }
      changed = true;
      for (ssize_t i = 0; i < read_count; ++i) {
        if (bytes[i] == '\n') {
          if (used && used < sizeof line) { line[used] = 0; take_record(line); }
          used = 0;
        } else if (used < sizeof line) line[used++] = bytes[i];
      }
    }
  }
  if (stream < 0) {
    int code;
    pid_t waited = waitpid(worker,&code,WNOHANG);
    if (waited == 0 || (waited < 0 && errno == EINTR)) return;
    worker = 0;
    changed = true;
    if (cancelling && status != T_video_done && status != T_video_models_ready) {
      status = downloading(job) ? T_video_model_paused : T_video_cancelled;
      saved[0] = 0;
    }
    else if (!has_result || waited < 0 || !WIFEXITED(code) ||
             (WEXITSTATUS(code) && status != T_video_model_no_space && status != T_video_model_location)) {
      status = T_video_failed;
      saved[0] = 0;
    }
    bool check_models = downloading(job) && status == T_video_models_ready;
    job = NONE;
    if (check_models) start(PROBE);
  }
  if (changed && window_content_visible(WIN_VIDEO)) desktop_invalidate();
}

static void start(enum Job next) {
  if (worker > 0) return;
  bool fetch = downloading(next);
  if (!fetch && next != PROBE && !*fields[PROMPT]) {
    setup = false;
    focus = PROMPT;
    input_caret_reset();
    desktop_invalidate();
    return;
  }
  char *args[24] = {"agenticos","--video",fetch ? "download-models" :
                    next == PROBE ? "probe" : next == GENERATE ? "generate" : "estimate"};
  int argc = 3;
  if (fetch) {
    args[argc++] = next == FETCH_TEXT ? "text" : "keyframes";
  } else if (next != PROBE) {
    args[argc++] = "--prompt"; args[argc++] = fields[PROMPT];
    args[argc++] = "--size"; args[argc++] = (char *)sizes[size_index];
    args[argc++] = "--frames"; args[argc++] = (char *)frames[length_index];
    if (*fields[FIRST]) { args[argc++] = "--first"; args[argc++] = fields[FIRST]; }
    if (*fields[LAST]) { args[argc++] = "--last"; args[argc++] = fields[LAST]; }
  } else {
    available = false;
    if (*fields[FIRST] || *fields[LAST]) args[argc++] = "--keyframes";
  }
  if (*fields[MODELS]) {
    if (!fetch && next != PROBE) args[argc++] = "--models";
    args[argc++] = fields[MODELS];
  }
  args[argc] = NULL;
  focus = -1;
  desktop_discard_input();
  has_result = cancelling = false;
  used = 0; percent = 0;
  received_bytes = transfer_bytes = free_bytes = needed_bytes = 0;
  saved[0] = message[0] = 0;
  status = fetch ? T_video_model_downloading :
           next == PROBE ? T_video_check : next == ESTIMATE ? T_video_estimating : T_video_generating;
  job = next;
  worker = desktop_start_helper("/opt/agenticos/agenticos",args,&stream,false);
  if (worker > 0) {
    shutdown(stream,SHUT_WR);
    if (fcntl(stream,F_SETFL,O_NONBLOCK) < 0) { close(stream); stream = -1; kill(worker,SIGTERM); }
  } else { job = NONE; status = T_video_failed; }
  desktop_invalidate();
}

void video_view_open(void) {
  static bool first = true;
  window_open(WIN_VIDEO);
  if (first) { first = false; start(PROBE); }
}

char *video_view_editor(void) { return focus >= 0 && worker <= 0 ? fields[focus] : NULL; }
void video_view_end_edit(void) {
  focus = -1;
  desktop_discard_input();
  desktop_invalidate();
}

static struct ControlRect field_rect(enum Field field,int w) {
  int y = field == PROMPT ? 77 : 77+(field-MODELS)*56;
  return (struct ControlRect){22,y,w-(field == PROMPT ? 44 : 134),32};
}
static struct ControlRect browse_box(enum Field field,int w) {
  return (struct ControlRect){w-62,field_rect(field,w).y-2,40,36};
}
static struct ControlRect clear_box(enum Field field,int w) {
  return (struct ControlRect){w-107,field_rect(field,w).y-2,40,36};
}
static void image_parent(const char *path,char parent[PATH_MAX]) {
  const char *slash = strrchr(path,'/');
  if (!slash) return;
  snprintf(parent,PATH_MAX,"%.*s",slash == path ? 1 : (int)(slash-path),path);
}
static void use_path(const char *path,void *context) {
  char *field = context;
  size_t bytes = strlen(path);
  if (bytes >= DESKTOP_EDIT_BYTES) {
    status = T_video_failed;
    snprintf(message,sizeof message,"%s",tr(T_picker_path_length));
  } else {
    memcpy(field,path,bytes+1);
    if (field == fields[MODELS]) start(PROBE);
    else image_parent(path,recent_images);
  }
  desktop_invalidate();
}
static void browse_path(enum Field field) {
  if (field == MODELS) {
    file_picker_open(WIN_VIDEO,fields[field],NULL,use_path,fields[field]);
  } else {
    char parent[PATH_MAX];
    strcpy(parent,recent_images);
    image_parent(fields[field],parent);
    file_picker_open(WIN_VIDEO,parent,"png,jpg,jpeg,webp",use_path,fields[field]);
  }
}
bool video_view_focus_input(int x,int y,int w) {
  if (worker > 0 || choosing_download) return false;
  for (enum Field field = setup ? MODELS : PROMPT; field < (setup ? FIELDS : MODELS); ++field) {
    if (control_contains(field_rect(field,w),x,y)) {
      if (focus != (int)field) desktop_commit_input();
      focus = field;
      input_caret_reset();
      desktop_invalidate();
      return true;
    }
  }
  return false;
}

static struct ControlRect option_rect(int index,int y,int w) {
  int width = (w-56)/3;
  return (struct ControlRect){22+index*(width+6),y,width,36};
}
static bool complete(void) { return status == T_video_done && saved[0] == '/'; }
enum VideoAction { ACTION_NONE, ACTION_CANCEL, ACTION_PAUSE, ACTION_SETUP, ACTION_COPY,
                   ACTION_DOWNLOAD, ACTION_FOLDER, ACTION_ESTIMATE, ACTION_PROBE, ACTION_GENERATE };
static const struct { enum Icon icon; unsigned title; bool labeled; } footer_actions[] = {
  [ACTION_CANCEL] = {IC_CLOSE,T_cancel_action,true},
  [ACTION_PAUSE] = {IC_PAUSE,T_video_model_pause,true},
  [ACTION_SETUP] = {IC_SETTINGS,T_video_setup,false},
  [ACTION_COPY] = {IC_COPY,T_files_copy_path,false},
  [ACTION_DOWNLOAD] = {IC_INSTALL,T_video_model_download,true},
  [ACTION_FOLDER] = {IC_FOLDER,T_video_output,false},
  [ACTION_ESTIMATE] = {IC_MONITOR,T_video_estimate,false},
  [ACTION_PROBE] = {IC_RELOAD,T_video_probe,false},
  [ACTION_GENERATE] = {IC_PLAY,T_video_generate,true},
};
enum { FOOTER_SLOTS = 3 };
static void footer_layout(enum VideoAction actions[FOOTER_SLOTS]) {
  if (worker > 0) {
    if (job != PROBE && !cancelling) actions[0] = downloading(job) ? ACTION_PAUSE : ACTION_CANCEL;
  } else if (setup) {
    if (text_bytes) actions[1] = ACTION_DOWNLOAD;
    actions[2] = ACTION_PROBE;
  } else {
    if (complete()) {
      actions[0] = ACTION_COPY;
      actions[1] = ACTION_FOLDER;
    } else if (available) actions[1] = ACTION_ESTIMATE;
    else actions[0] = ACTION_SETUP;
    if (available) actions[2] = ACTION_GENERATE;
  }
}
static struct ControlRect footer(int index,int w,int h,enum VideoAction action) {
  int width = (w-44)/3;
  return (struct ControlRect){14+index*(width+8),h-44,footer_actions[action].labeled ? width : 40,36};
}
static struct ControlRect page_button(bool settings) {
  return (struct ControlRect){settings ? 62 : 14,10,40,36};
}
static void open_saved(void) {
  char path[sizeof saved];
  snprintf(path,sizeof path,"%s",saved);
  char *slash = strrchr(path,'/');
  if (!slash) return;
  slash[slash == path ? 1 : 0] = 0;
  files_open_directory(path);
}

static void download_menu(void) {
  if (!text_bytes || worker > 0) return;
  choosing_download = true;
  download_focus = DOWNLOAD_CANCEL;
  desktop_invalidate();
}
static struct ControlRect download_panel(int w,int h) {
  int width = w > 566 ? 520 : w-44;
  return (struct ControlRect){(w-width)/2,h/2-113,width,226};
}
static struct ControlRect download_option(struct ControlRect panel,enum DownloadChoice choice) {
  if (choice == DOWNLOAD_CANCEL)
    return (struct ControlRect){panel.x+panel.w-137,panel.y+174,121,36};
  return (struct ControlRect){panel.x+16,panel.y+(choice == DOWNLOAD_TEXT ? 78 : 121),panel.w-32,36};
}
static void choose_download(enum DownloadChoice choice) {
  choosing_download = false;
  if (choice != DOWNLOAD_CANCEL) start(choice == DOWNLOAD_TEXT ? FETCH_TEXT : FETCH_KEYFRAMES);
  desktop_invalidate();
}

static void activate_footer(enum VideoAction action) {
  switch (action) {
  case ACTION_CANCEL: case ACTION_PAUSE:
    cancelling = true;
    kill(worker,SIGTERM);
    return;
  case ACTION_SETUP: setup = true; start(PROBE); return;
  case ACTION_COPY: clipboard_copy(saved); return;
  case ACTION_DOWNLOAD: download_menu(); return;
  case ACTION_FOLDER: open_saved(); return;
  case ACTION_ESTIMATE: start(ESTIMATE); return;
  case ACTION_PROBE: start(PROBE); return;
  case ACTION_GENERATE: start(GENERATE); return;
  case ACTION_NONE: return;
  }
}

void video_view_tap(int x,int y,int w,int h) {
  if (choosing_download) {
    struct ControlRect panel = download_panel(w,h);
    for (enum DownloadChoice choice = DOWNLOAD_CANCEL; choice < DOWNLOAD_CHOICES; ++choice) {
      if (control_contains(download_option(panel,choice),x,y)) { choose_download(choice); break; }
    }
    return;
  }
  if (video_view_focus_input(x,y,w)) return;
  video_view_end_edit();
  if (control_contains(page_button(false),x,y)) { setup = false; return; }
  if (control_contains(page_button(true),x,y)) { setup = true; return; }
  if (setup && worker <= 0) for (enum Field field = MODELS; field < FIELDS; ++field) {
    if (control_contains(browse_box(field,w),x,y)) { browse_path(field); return; }
    if (*fields[field] && control_contains(clear_box(field,w),x,y)) {
      fields[field][0] = 0;
      if (field == MODELS) start(PROBE);
      return;
    }
  }
  if (!setup && worker <= 0) for (int i = 0; i < 3; ++i) {
    if (control_contains(option_rect(i,138,w),x,y)) size_index = i;
    if (control_contains(option_rect(i,201,w),x,y)) length_index = i;
  }
  enum VideoAction actions[FOOTER_SLOTS] = {0};
  footer_layout(actions);
  for (int i=0; i<FOOTER_SLOTS; ++i) {
    if (!actions[i] || !control_contains(footer(i,w,h,actions[i]),x,y)) continue;
    activate_footer(actions[i]);
    return;
  }
}

bool video_view_key(unsigned key,bool down) {
  if (!down) return !video_view_editor();
  if (choosing_download) {
    if (key == KEY_ESCAPE) choose_download(DOWNLOAD_CANCEL);
    else if (key == KEY_ENTER || key == KEY_KP_ENTER) choose_download(download_focus);
    else if (key == KEY_LEFT || key == KEY_RIGHT || key == KEY_TAB || key == KEY_UP || key == KEY_DOWN) {
      unsigned step = key == KEY_LEFT || key == KEY_UP ? DOWNLOAD_CHOICES-1 : 1;
      download_focus = (download_focus+step)%DOWNLOAD_CHOICES;
      desktop_invalidate();
    }
    return true;
  }
  if (key == KEY_ESCAPE) {
    if (focus >= 0) video_view_end_edit();
    else window_close(WIN_VIDEO);
    return true;
  }
  if (key == KEY_TAB && worker <= 0) {
    desktop_commit_input();
    focus = setup ? (focus < MODELS || focus == LAST ? MODELS : focus+1) : PROMPT;
    input_caret_reset();
    desktop_invalidate();
    return true;
  }
  if (key == KEY_D && setup && focus < 0 && worker <= 0 && text_bytes) {
    download_menu();
    return true;
  }
  if (key == KEY_ENTER || key == KEY_KP_ENTER) {
    if (focus >= 0) { if (!desktop_commit_input()) video_view_end_edit(); }
    else if (setup) start(PROBE);
    else if (available) start(GENERATE);
    return true;
  }
  return !video_view_editor();
}

static void draw_field(enum Field field,int w) {
  struct ControlRect r = field_rect(field,w);
  bool active = focus == (int)field && window_focus() == WIN_VIDEO;
  label(r.x,r.y-21,tr(headings[field]),DIM,1,w-22);
  control_field(r.x,r.y,r.w,r.h,active);
  input_draw_line(r.x+9,r.y+8,r.x+r.w-9,fields[field],
                  field == MODELS ? "~/.local/share/agenticos/h3/models/h3" : NULL,active);
  if (field != PROMPT && worker <= 0) {
    struct ControlRect browse = browse_box(field,w), clear = clear_box(field,w);
    control_icon_action(browse,IC_FOLDER,T_picker_browse,false);
    if (*fields[field]) {
      control_icon_action(clear,IC_CLOSE,T_hint_reset_field,false);
    }
  }
}

static void gb(char *number,size_t cap,unsigned long long bytes) {
  unsigned long long units = bytes/100000000 + (bytes%100000000 >= 50000000);
  snprintf(number,cap,"%llu.%llu GB",units/10,units%10);
}
static void draw_download_menu(int w,int h) {
  control_hint_block((struct ControlRect){0,0,w,h});
  struct ControlRect panel = download_panel(w,h);
  control_card(panel.x,panel.y,panel.w,panel.h);
  label(panel.x+17,panel.y+15,tr(T_video_model_download),INK,2,panel.x+panel.w-14);
  row_label(panel.x+17,panel.y+47,panel.w-34,21,
            *fields[MODELS] ? fields[MODELS] : "~/.local/share/agenticos/h3/models/h3",DIM,1,false);
  for (enum DownloadChoice choice = DOWNLOAD_TEXT; choice <= DOWNLOAD_KEYFRAMES; ++choice) {
    struct ControlRect option = download_option(panel,choice);
    control_row(option.x,option.y,option.w,option.h,download_focus == choice);
    row_label(option.x+11,option.y,option.w-122,option.h,
              tr(choice == DOWNLOAD_TEXT ? T_video_model_text : T_video_model_frames),INK,1,false);
    char amount[32];
    gb(amount,sizeof amount,choice == DOWNLOAD_TEXT ? text_bytes : keyframe_bytes);
    row_label(option.x+option.w-104,option.y,96,option.h,amount,DIM,1,false);
  }
  struct ControlRect cancel = download_option(panel,DOWNLOAD_CANCEL);
  control_action(cancel.x,cancel.y,cancel.w,IC_CLOSE,tr(T_cancel_action),download_focus == DOWNLOAD_CANCEL);
}

void video_view_draw(int w,int h) {
  control_icon_action(page_button(false),IC_PLAY,T_video_create,!setup);
  control_icon_action(page_button(true),IC_SETTINGS,T_video_setup,setup);
  control_card(12,51,w-24,197);
  if (setup) {
    draw_field(MODELS,w);
    draw_field(FIRST,w);
    draw_field(LAST,w);
  } else {
    draw_field(PROMPT,w);
    label(22,118,tr(T_video_size),DIM,1,w-22);
    label(22,181,tr(T_video_duration),DIM,1,w-22);
    for (int i = 0; i < 3; ++i) {
      struct ControlRect size = option_rect(i,138,w), time = option_rect(i,201,w);
      control_row(size.x,size.y,size.w,size.h,i == size_index);
      control_row(time.x,time.y,time.w,time.h,i == length_index);
      row_label(size.x,size.y,size.w,size.h,sizes[i],INK,1,true);
      row_label(time.x,time.y,time.w,time.h,lengths[i],INK,1,true);
    }
  }
  int top = 258;
  control_card(12,top,w-24,h-top-55);
  int label_x = 23;
  if (worker > 0) { linux_activity(23,top+10,ACCENT); label_x = 52; }
  bool fetch = downloading(job);
  unsigned caption = cancelling && worker > 0 ? T_video_stopping :
                     fetch && transfer_bytes && received_bytes == transfer_bytes ? T_video_model_verifying : status;
  label(label_x,top+14,tr(caption),INK,1,w-24);
  const char *detail = complete() ? strrchr(saved,'/')+1 : message;
  if ((job == GENERATE || fetch) && worker > 0) {
    int width = w-101, fill = width*percent/100;
    rounded(23,top+46,width,8,4,LINE);
    if (fill) rounded(23,top+46,fill,8,fill < 8 ? fill/2 : 4,ACCENT);
    char number[16]; snprintf(number,sizeof number,"%d%%",percent);
    label(w-66,top+40,number,DIM,1,w-23);
    if (fetch && transfer_bytes) {
      char received[24], total[24], amounts[60];
      gb(received,sizeof received,received_bytes);
      gb(total,sizeof total,transfer_bytes);
      snprintf(amounts,sizeof amounts,"%s / %s",received,total);
      row_label(23,top+56,168,21,amounts,DIM,1,false);
      row_label(196,top+56,w-219,21,detail,DIM,1,false);
    } else row_label(23,top+56,w-46,21,detail,DIM,1,false);
  } else if (status == T_video_model_no_space && needed_bytes) {
    char required[24], space[24], amounts[160];
    gb(required,sizeof required,needed_bytes);
    gb(space,sizeof space,free_bytes);
    snprintf(amounts,sizeof amounts,tr(T_video_model_space_values),required,space);
    row_label(23,top+36,w-46,26,amounts,DIM,1,false);
  } else row_label(23,top+36,w-46,26,detail,DIM,1,false);
  enum VideoAction actions[FOOTER_SLOTS] = {0};
  footer_layout(actions);
  for (int i=0; i<FOOTER_SLOTS; ++i) {
    enum VideoAction action = actions[i];
    if (!action) continue;
    struct ControlRect box = footer(i,w,h,action);
    enum Icon icon = footer_actions[action].icon;
    unsigned title = footer_actions[action].title;
    if (footer_actions[action].labeled) control_action(box.x,box.y,box.w,icon,tr(title),i == 2);
    else control_icon_action(box,icon,title,i == 2);
  }
  if (choosing_download) draw_download_menu(w,h);
}
