#define _GNU_SOURCE
#include "app-document.h"
#include "clipboard.h"
#include "file-picker.h"
#include "files-view.h"
#include "file-wire.h"
#include "monitor-view.h"
#include "power.h"
#include "strings.h"
#include "surface.h"
#include "webview/client.h"
#include "webview/protocol.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum Operation { IDLE, PICK_OPEN, PICK_COPY, READ_TEXT, WRITE_TEXT, COPY_TEXT, MARKDOWN,
                 PICK_IMAGE, PICK_IMAGE_SAVE, READ_IMAGE, SAVE_IMAGE, IMPORT_BITMAP, EXPORT_BITMAP, MAIL, CALENDAR, WEATHER };
static struct {
  char path[PATH_MAX], target[PATH_MAX], name[768], version[160], format;
  char *input, *output;
  size_t length, sent, received, capacity;
  int fd;
  pid_t worker, retiring;
  uint64_t deadline;
  uint64_t clipboard_revision;
  unsigned request;
  enum Operation operation;
  bool eof;
} doc = {.fd=-1,.format='0'};
static struct { char *data; size_t size, used; } image_input;
static char mail_phrase[513];
static uint64_t mirror_revision;

static void clear_image_input(void) {
  if (image_input.data) explicit_bzero(image_input.data,image_input.used);
  free(image_input.data);
  image_input.data = NULL;
  image_input.size = image_input.used = 0;
}

bool app_document_busy(void) { return doc.operation != IDLE; }
int app_document_fd(void) { return doc.fd; }
short app_document_events(void) { return POLLIN | (doc.sent < doc.length ? POLLOUT : 0); }

static void release_buffers(void) {
  if (doc.input) explicit_bzero(doc.input,doc.length);
  if (doc.output) explicit_bzero(doc.output,doc.received);
  free(doc.input);
  free(doc.output);
  doc.input = doc.output = NULL;
  doc.length = doc.sent = doc.received = doc.capacity = 0;
}
static void close_fd(void) {
  if (doc.fd >= 0) close(doc.fd);
  doc.fd = -1;
}
static void reply(const char *message) {
  if (doc.request) webview_editor_reply(doc.request,message);
  close_fd();
  release_buffers();
  doc.operation = IDLE;
  doc.request = 0;
}
static void forget_file(void) {
  doc.path[0] = doc.name[0] = doc.version[0] = 0;
  doc.format = '0';
}
void app_document_reset(void) {
  if (doc.worker > 0) {
    kill(doc.worker,SIGTERM);
    doc.retiring = doc.worker;
    doc.worker = 0;
  }
  close_fd();
  release_buffers();
  clear_image_input();
  explicit_bzero(mail_phrase,sizeof mail_phrase);
  doc.operation = IDLE;
  doc.request = 0;
  forget_file();
}
void app_document_mirror_clipboard(void) {
  if (clipboard_guest_available()) mirror_revision = clipboard_files.revision;
}
static void begin(enum Operation operation) {
  char length[24], format[] = {doc.format,0};
  snprintf(length,sizeof length,"%zu",doc.length);
  char *args[] = {"agenticos","--files","--ui",NULL,doc.target,NULL,length,NULL};
  switch (operation) {
  case READ_TEXT: args[3] = "document-read"; break;
  case WRITE_TEXT: args[3] = "document-save"; args[5] = doc.version; break;
  case COPY_TEXT: args[3] = "document-copy"; args[5] = format; break;
  case MARKDOWN: args[3] = "document-markdown"; args[4] = length; break;
  case READ_IMAGE: case SAVE_IMAGE:
    args[1] = "--paint-file";
    args[2] = operation == READ_IMAGE ? "open" : "save";
    args[3] = doc.target;
    args[4] = operation == SAVE_IMAGE ? length : NULL;
    args[5] = NULL;
    break;
  case IMPORT_BITMAP: case EXPORT_BITMAP:
    args[1] = "--paint-file";
    args[2] = operation == IMPORT_BITMAP ? "from-bitmap" : "to-bitmap";
    args[3] = length;
    args[4] = NULL;
    break;
  case CALENDAR: case WEATHER: case MAIL:
    args[1] = operation == CALENDAR ? "--calendar-ui" : operation == WEATHER ? "--weather-ui" : "--mail-ui";
    args[2] = NULL;
    break;
  default: return;
  }
  doc.operation = operation;
  doc.eof = false;
  if (operation == MAIL || operation==WEATHER || operation==CALENDAR) doc.deadline = hal.millis()+45000;
  const char *failure = operation == EXPORT_BITMAP ? "OK" : "E\tio";
  doc.worker = desktop_start_helper("/opt/agenticos/agenticos",args,&doc.fd,false);
  if (doc.worker <= 0) reply(failure);
  else if (fcntl(doc.fd,F_SETFL,O_NONBLOCK) < 0) {
    kill(doc.worker,SIGTERM);
    doc.retiring = doc.worker;
    doc.worker = 0;
    reply(failure);
  } else if (!doc.length) shutdown(doc.fd,SHUT_WR);
}
static void chosen(const char *path,void *unused) {
  (void)unused;
  if (strnlen(path,sizeof doc.target) >= sizeof doc.target || path[0] != '/') {
    reply("E\tinvalid");
    return;
  }
  strcpy(doc.target,path);
  enum Operation operation = doc.operation == PICK_OPEN ? READ_TEXT :
                             doc.operation == PICK_IMAGE ? READ_IMAGE :
                             doc.operation == PICK_IMAGE_SAVE ? SAVE_IMAGE : COPY_TEXT;
  begin(operation);
}
void app_document_open_path(unsigned id,const char *path,bool image) {
  if (app_document_busy() || screen_guard_active() || power_waiting()) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  doc.request = id;
  if (image) clear_image_input();
  doc.operation = image ? PICK_IMAGE : PICK_OPEN;
  chosen(path,NULL);
}
static bool take_input(const char *text) {
  size_t length = strlen(text);
  if (length > WEB_EDITOR_FILE_LIMIT) { reply("E\tpreview_limits"); return false; }
  doc.input = strdup(text);
  if (!doc.input) { reply("E\tio"); return false; }
  doc.length = length;
  return true;
}
static void choose_copy(const char *value) {
  const char *text = strchr(value,'\n');
  if (!text) { reply("E\tinvalid"); return; }
  size_t mode = (size_t)(text-value);
  const char *extension = mode == 4 && !memcmp(value,"html",4) ? "html" :
                          mode == 4 && !memcmp(value,"json",4) ? "json" :
                          mode == 2 && !memcmp(value,"md",2) ? "md" : "txt";
  if (!take_input(text+1)) return;
  char suggestion[256];
  if (*doc.name) {
    const char *dot = strrchr(doc.name,'.');
    size_t source = dot && dot != doc.name ? (size_t)(dot-doc.name) : strlen(doc.name);
    size_t end = source < 200 ? source : 200;
    while (end && ((unsigned char)doc.name[end] & 0xc0) == 0x80) --end;
    snprintf(suggestion,sizeof suggestion,"%.*s (copy).%s",(int)end,doc.name,dot && dot[1] && strlen(dot+1)<24 ? dot+1 : extension);
  } else snprintf(suggestion,sizeof suggestion,"%s.%s",tr(T_text_untitled),extension);
  char directory[PATH_MAX];
  snprintf(directory,sizeof directory,"%s",*doc.path ? doc.path : ".");
  char *slash = strrchr(directory,'/');
  if (slash) slash[slash == directory ? 1 : 0] = 0;
  doc.operation = PICK_COPY;
  file_picker_save(WIN_CONTENT,directory,suggestion,T_picker_save_document,chosen,NULL);
}
void app_document_request(unsigned id,const char *request) {
  if ((screen_guard_active() || power_waiting()) &&
      (!strcmp(request,"paste") || !strncmp(request,"clip\n",5))) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  if (app_document_busy()) { webview_editor_reply(id,"E\tio"); return; }
  doc.request = id;
  if (!strcmp(request,"open")) {
    char directory[PATH_MAX];
    snprintf(directory,sizeof directory,"%s",*doc.path ? doc.path : ".");
    char *slash = strrchr(directory,'/');
    if (slash) slash[slash == directory ? 1 : 0] = 0;
    doc.operation = PICK_OPEN;
    file_picker_open(WIN_CONTENT,directory,"*",chosen,NULL);
  } else if (!strcmp(request,"new")) {
    forget_file();
    reply("D\t\n");
  } else if (!strncmp(request,"copy\n",5)) {
    choose_copy(request+5);
  } else if (!strncmp(request,"save\n",5) && *doc.path) {
    if (take_input(request+5)) {
      strcpy(doc.target,doc.path);
      begin(WRITE_TEXT);
    }
  } else if (!strncmp(request,"markdown\n",9)) {
    if (take_input(request+9)) begin(MARKDOWN);
  } else if (!strncmp(request,"clip\n",5) && request[5] && strlen(request+5) < CLIPBOARD_CAPACITY) {
    clipboard_copy(request+5);
    reply("OK");
  } else if (!strcmp(request,"paste")) {
    char text[CLIPBOARD_CAPACITY+2] = "P\n";
    if (clipboard_paste(text+2)) reply(text);
    else reply("C");
    explicit_bzero(text,sizeof text);
  } else reply("E\tinvalid");
}

void app_document_image_request(unsigned id,const char *request) {
  if (app_document_busy() || screen_guard_active() || power_waiting()) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  if (!strncmp(request,"image-begin\n",12)) {
    const char *value = request+12;
    char *end;
    unsigned long length = strtoul(value,&end,10);
    clear_image_input();
    if (length && !*end && length <= WEB_EDITOR_REPLY_LIMIT-2048)
      image_input.data = malloc(length+1);
    if (image_input.data) image_input.size = length;
    webview_editor_reply(id,image_input.data ? "OK" : "E\tinvalid_image");
    return;
  }
  if (!strncmp(request,"image-part\n",11)) {
    const char *part = request+11;
    size_t length = strlen(part);
    bool valid = length && length <= image_input.size-image_input.used;
    if (valid) {
      memcpy(image_input.data+image_input.used,part,length);
      image_input.used += length;
    } else clear_image_input();
    webview_editor_reply(id,valid ? "OK" : "E\tinvalid_image");
    return;
  }
  doc.request = id;
  if (!strcmp(request,"image-paste")) {
    clear_image_input();
    if (clipboard_host_has_image()) {
      doc.input = clipboard_read_host_image(&doc.length);
      if (doc.input) begin(IMPORT_BITMAP);
      else reply("E\tinvalid_image");
      return;
    }
    const char *encoded = clipboard_image(NULL);
    if (encoded) {
      char *message = NULL;
      if (asprintf(&message,"D\t\n%s",encoded) >= 0) {
        reply(message);
        explicit_bzero(message,strlen(message));
        free(message);
      } else reply("E\tio");
      return;
    }
    if (*clipboard_files.path && clipboard_files.group.count <= 1) {
      int written = snprintf(doc.target,sizeof doc.target,"%s%s%s",clipboard_files.path,
                             clipboard_files.group.count && strcmp(clipboard_files.path,"/") ? "/" : "",
                             clipboard_files.group.count ? clipboard_files.group.names[0] : "");
      if (written > 0 && (size_t)written < sizeof doc.target) { begin(READ_IMAGE); return; }
    }
    reply("C");
  } else if (!strcmp(request,"image-copy") && image_input.size && image_input.used == image_input.size) {
    image_input.data[image_input.used] = 0;
    bool copied = clipboard_take_image(image_input.data,image_input.used);
    if (copied) image_input.data = NULL;
    clear_image_input();
    if (copied) app_document_mirror_clipboard();
    reply(copied ? "OK" : "E\tinvalid_image");
  } else if (!strcmp(request,"image-open")) {
    clear_image_input();
    doc.operation = PICK_IMAGE;
    file_picker_open(WIN_CONTENT,".","png,jpg,jpeg,bmp,gif,webp",chosen,NULL);
  } else if (!strcmp(request,"image-save") && image_input.size && image_input.used == image_input.size) {
    doc.input = image_input.data;
    doc.length = image_input.size;
    image_input.data = NULL;
    clear_image_input();
    char suggestion[256];
    snprintf(suggestion,sizeof suggestion,"%s.png",tr(T_text_untitled));
    doc.operation = PICK_IMAGE_SAVE;
    file_picker_save(WIN_CONTENT,".",suggestion,T_picker_save_document,chosen,NULL);
  } else {
    clear_image_input();
    reply("E\tinvalid_image");
  }
}

void app_document_daily_request(unsigned id,const char *request,bool weather) {
  if (app_document_busy() || screen_guard_active() || power_waiting() || strlen(request)>4096) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  doc.request=id;
  if (take_input(request)) begin(weather ? WEATHER : CALENDAR);
}
void app_document_mail_request(unsigned id,const char *request) {
  if (app_document_busy() || screen_guard_active() || power_waiting()) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  if (!strcmp(request,"mail-lock")) {
    explicit_bzero(mail_phrase,sizeof mail_phrase);
    webview_editor_reply(id,"{\"ok\":true}");
    return;
  }
  const char *command;
  if (!strncmp(request,"mail-unlock\n",12)) {
    const char *phrase = request+12;
    size_t length = strlen(phrase);
    if (!length || length >= sizeof mail_phrase || strpbrk(phrase,"\r\n")) {
      webview_editor_reply(id,"E\tlocked");
      return;
    }
    explicit_bzero(mail_phrase,sizeof mail_phrase);
    memcpy(mail_phrase,phrase,length);
    command = "{\"op\":\"unlock\"}";
  } else if (*mail_phrase && !strncmp(request,"mail\n",5)) command = request+5;
  else {
    webview_editor_reply(id,"E\tlocked");
    return;
  }
  doc.request = id;
  int length = asprintf(&doc.input,"%s\n%s",mail_phrase,command);
  if (length < 0) {
    doc.input = NULL;
    reply("E\tio");
    return;
  }
  doc.length = (size_t)length;
  begin(MAIL);
}
static bool valid_version(const char *value) {
  return value && *value && strlen(value) < sizeof doc.version &&
         value[strspn(value,"0123456789abcdef:")] == 0;
}
static void result(void) {
  if (doc.operation == READ_IMAGE || doc.operation == SAVE_IMAGE ||
      doc.operation == IMPORT_BITMAP || doc.operation == MAIL || doc.operation == CALENDAR || doc.operation == WEATHER) {
    if (doc.operation == MAIL && strstr(doc.output,"\"code\":\"locked\""))
      explicit_bzero(mail_phrase,sizeof mail_phrase);
    reply(doc.output);
    return;
  }
  char *body = doc.output, *header = strsep(&body,"\n");
  if (!strncmp(header,"E\t",2) && strspn(header+2,"abcdefghijklmnopqrstuvwxyz_") == strlen(header+2)) {
    reply(header);
    return;
  }
  char *message = NULL;
  if (doc.operation == MARKDOWN && !strcmp(header,"M") && body)
    asprintf(&message,"M\n%s",body);
  else if (doc.operation == READ_TEXT && !strncmp(header,"T\t",2)) {
    char *fields = header+2, *version = strsep(&fields,"\t");
    char *hex = strsep(&body,"\n"), *name = strsep(&body,"\n");
    char resolved[PATH_MAX];
    if (valid_version(version) && fields && *fields >= '0' && *fields <= '3' && !fields[1] &&
        hex && name && strlen(name) < sizeof doc.name && body &&
        file_wire_decode_path(hex,resolved,sizeof resolved) && resolved[0] == '/' &&
        asprintf(&message,"D\t%s\n%s",name,body) >= 0) {
      strcpy(doc.path,resolved);
      strcpy(doc.name,name);
      strcpy(doc.version,version);
      doc.format = *fields;
    }
  } else if ((doc.operation == WRITE_TEXT || doc.operation == COPY_TEXT) &&
             (*header == 'S' || *header == 'U') && header[1] == '\t' && valid_version(header+2)) {
    char *name = doc.operation == COPY_TEXT ? strsep(&body,"\n") : doc.name;
    if (name && *name && strlen(name) < sizeof doc.name && asprintf(&message,"%c\t%s",*header,name) >= 0) {
      if (doc.operation == COPY_TEXT) {
        strcpy(doc.path,doc.target);
        strcpy(doc.name,name);
        files_text_created(doc.path);
      }
      strcpy(doc.version,header+2);
      files_text_saved(doc.path);
    }
  }
  reply(message ? message : "E\tio");
  if (message) explicit_bzero(message,strlen(message));
  free(message);
}
static void receive(void) {
  char chunk[16384];
  for (int i = 0; i < 8; ++i) {
    ssize_t n = read(doc.fd,chunk,sizeof chunk);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (n <= 0) { doc.eof = n == 0; close_fd(); return; }
    size_t needed = doc.received+(size_t)n+1;
    size_t limit = doc.operation == EXPORT_BITMAP ? CLIPBOARD_BITMAP_LIMIT+1 : WEB_EDITOR_REPLY_LIMIT-64;
    if (needed > limit) { close_fd(); kill(doc.worker,SIGTERM); return; }
    if (needed > doc.capacity) {
      size_t capacity = (needed+16383)&~(size_t)16383;
      if (capacity > limit) capacity = limit;
      char *next = realloc(doc.output,capacity);
      if (!next) { close_fd(); kill(doc.worker,SIGTERM); return; }
      doc.output = next;
      doc.capacity = capacity;
    }
    memcpy(doc.output+doc.received,chunk,(size_t)n);
    doc.received += (size_t)n;
  }
}
void app_document_poll(void) {
  bool guarded = screen_guard_active() || power_waiting();
  if (guarded) {
    mirror_revision = 0;
    explicit_bzero(mail_phrase,sizeof mail_phrase);
    clear_image_input();
  }
  if (doc.retiring > 0) {
    pid_t waited = waitpid(doc.retiring,NULL,WNOHANG);
    if (waited > 0 || (waited < 0 && errno == ECHILD)) doc.retiring = 0;
  }
  if ((doc.operation == PICK_OPEN || doc.operation == PICK_COPY || doc.operation == PICK_IMAGE ||
       doc.operation == PICK_IMAGE_SAVE) && !file_picker_belongs_to(WIN_CONTENT)) {
    reply("C");
    return;
  }
  if (mirror_revision && doc.operation == IDLE && !doc.retiring) {
    size_t length;
    const char *encoded = clipboard_image(&length);
    if (encoded && mirror_revision == clipboard_files.revision) {
      doc.input = strdup(encoded);
      if (doc.input) {
        doc.clipboard_revision = mirror_revision;
        doc.length = length;
        begin(EXPORT_BITMAP);
      }
    }
    mirror_revision = 0;
  }
  if (doc.worker <= 0) return;
  if (((doc.operation == WEATHER || doc.operation == CALENDAR) && (guarded || hal.millis() >= doc.deadline)) ||
      (doc.operation == MAIL && (!*mail_phrase || hal.millis() >= doc.deadline)) ||
      (guarded && (doc.operation == READ_IMAGE || doc.operation == IMPORT_BITMAP ||
                   doc.operation == EXPORT_BITMAP))) {
    kill(doc.worker,SIGTERM);
    doc.retiring = doc.worker;
    doc.worker = 0;
    reply("E\tunavailable");
    return;
  }
  if (doc.fd >= 0 && doc.sent < doc.length) {
    size_t pending = doc.length-doc.sent;
    ssize_t n = send(doc.fd,doc.input+doc.sent,pending,MSG_NOSIGNAL);
    if (n > 0) doc.sent += (size_t)n;
    if (n < 0 && errno != EAGAIN && errno != EINTR) doc.sent = doc.length;
    if (doc.sent == doc.length) shutdown(doc.fd,SHUT_WR);
  }
  if (doc.fd >= 0) receive();
  if (doc.fd >= 0) return;
  int status;
  pid_t waited = waitpid(doc.worker,&status,WNOHANG);
  if (!waited || (waited < 0 && errno == EINTR)) return;
  doc.worker = 0;
  bool completed = waited > 0 && WIFEXITED(status) && !WEXITSTATUS(status) && doc.eof;
  if (doc.operation == EXPORT_BITMAP) {
    if (completed && doc.received > 40 && !memcmp(doc.output,"\x28\0\0\0",4) &&
        clipboard_offer_bitmap(doc.output,doc.received,doc.clipboard_revision))
      doc.output = NULL;
    reply("OK");
  } else if (completed && doc.received && !memchr(doc.output,0,doc.received)) {
    doc.output[doc.received] = 0;
    result();
  } else reply("E\tio");
}
