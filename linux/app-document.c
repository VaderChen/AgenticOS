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

enum Operation { IDLE, PICK_OPEN, PICK_COPY, READ_TEXT, WRITE_TEXT, COPY_TEXT, MARKDOWN };
static struct {
  char path[PATH_MAX], target[PATH_MAX], name[768], version[160], format;
  char *input, *output;
  size_t length, sent, received, capacity;
  int fd;
  pid_t worker, retiring;
  unsigned request;
  enum Operation operation;
  bool eof;
} doc = {.fd=-1,.format='0'};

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
  webview_editor_reply(doc.request,message);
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
  doc.operation = IDLE;
  doc.request = 0;
  forget_file();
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
  default: return;
  }
  doc.operation = operation;
  doc.eof = false;
  doc.worker = desktop_start_helper("/opt/agenticos/agenticos",args,&doc.fd,false);
  if (doc.worker <= 0) reply("E\tio");
  else if (fcntl(doc.fd,F_SETFL,O_NONBLOCK) < 0) {
    kill(doc.worker,SIGTERM);
    doc.retiring = doc.worker;
    doc.worker = 0;
    reply("E\tio");
  } else if (!doc.length) shutdown(doc.fd,SHUT_WR);
}
static void chosen(const char *path,void *unused) {
  (void)unused;
  if (strnlen(path,sizeof doc.target) >= sizeof doc.target || path[0] != '/') {
    reply("E\tinvalid");
    return;
  }
  strcpy(doc.target,path);
  begin(doc.operation == PICK_OPEN ? READ_TEXT : COPY_TEXT);
}
void app_document_open_path(unsigned id,const char *path) {
  if (app_document_busy()) { webview_editor_reply(id,"E\tio"); return; }
  doc.request = id;
  doc.operation = PICK_OPEN;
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
static bool valid_version(const char *value) {
  return value && *value && strlen(value) < sizeof doc.version &&
         value[strspn(value,"0123456789abcdef:")] == 0;
}
static void result(void) {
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
    if (needed > WEB_EDITOR_REPLY_LIMIT-64) { close_fd(); kill(doc.worker,SIGTERM); return; }
    if (needed > doc.capacity) {
      size_t capacity = (needed+16383)&~(size_t)16383;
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
  if (doc.retiring > 0) {
    pid_t waited = waitpid(doc.retiring,NULL,WNOHANG);
    if (waited > 0 || (waited < 0 && errno == ECHILD)) doc.retiring = 0;
  }
  if ((doc.operation == PICK_OPEN || doc.operation == PICK_COPY) && !file_picker_belongs_to(WIN_CONTENT)) {
    reply("C");
    return;
  }
  if (doc.worker <= 0) return;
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
  if (waited > 0 && WIFEXITED(status) && !WEXITSTATUS(status) && doc.eof &&
      doc.received && !memchr(doc.output,0,doc.received)) {
    doc.output[doc.received] = 0;
    result();
  } else reply("E\tio");
}
