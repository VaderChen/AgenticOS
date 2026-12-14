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
#include <strings.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum Operation { IDLE, PICK_OPEN, PICK_QUERY, PICK_TABLE, PICK_TABLE_COPY, COPY_TABLE, PICK_COPY, READ_TEXT, READ_QUERY, READ_TABLE, WRITE_TEXT, COPY_TEXT, MARKDOWN,
                 PICK_IMAGE, PICK_IMAGE_SAVE, READ_IMAGE, SAVE_IMAGE, IMPORT_BITMAP, EXPORT_BITMAP,
                 PICK_MAIL_ATTACH, PICK_MAIL_SAVE, MAIL, MAIL_SEND, MAIL_SAVE, CALENDAR, WEATHER, REGEX_TOOL, SPATIAL,
                 PICK_SHEET, PICK_SHEET_COPY, PICK_SHEET_PDF, SHEET_OPEN, SHEET_PDF, SHEET_NEW, SHEET_PAGE, SHEET_SAVE, SHEET_UPDATE, OFFICE_STATUS };
enum { MAIL_ATTACHMENTS = 4 };
static struct {
  char path[PATH_MAX], target[PATH_MAX], name[768], version[160], format, office_kind, next_kind;
  char *input, *output;
  char table_extension[5];
  size_t length, sent, received, capacity;
  int fd;
  pid_t worker, retiring;
  uint64_t deadline;
  uint64_t clipboard_revision;
  unsigned request, spatial_stop;
  enum Operation operation;
  bool eof, office;
} doc = {.fd=-1,.format='0'};
static struct { char *data; size_t size, used; } image_input;
static char mail_phrase[513];
static struct {
  char paths[MAIL_ATTACHMENTS][PATH_MAX];
  size_t count;
} mail_files;
static uint64_t mirror_revision;
static bool spatial_live, spatial_ok;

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
  if (spatial_live && doc.operation == SPATIAL) {
    spatial_live = false;
    spatial_ok = !strncmp(message,"{",1) && !doc.spatial_stop;
  }
  if (doc.request) webview_editor_reply(doc.request,message);
  if (doc.spatial_stop) webview_editor_reply(doc.spatial_stop,"{\"ok\":true}");
  close_fd();
  release_buffers();
  doc.operation = IDLE;
  doc.request = 0;
  doc.spatial_stop = 0;
}
static void forget_file(void) {
  doc.path[0] = doc.name[0] = doc.version[0] = 0;
  doc.format = '0';
  doc.office_kind = 'd';
}
static void clear_mail(void) {
  explicit_bzero(mail_phrase,sizeof mail_phrase);
  explicit_bzero(&mail_files,sizeof mail_files);
}
void app_document_reset(void) {
  spatial_live = spatial_ok = false;
  if (doc.worker > 0) {
    kill(doc.worker,SIGTERM);
    doc.retiring = doc.worker;
    doc.worker = 0;
  }
  close_fd();
  release_buffers();
  clear_image_input();
  clear_mail();
  doc.operation = IDLE;
  doc.request = 0;
  doc.spatial_stop = 0;
  forget_file();
}
void app_document_mirror_clipboard(void) {
  if (clipboard_guest_available()) mirror_revision = clipboard_files.revision;
}
static void begin(enum Operation operation) {
  char length[24], format[] = {doc.format,0};
  snprintf(length,sizeof length,"%zu",doc.length);
  char *args[4+MAIL_ATTACHMENTS] = {"agenticos","--files","--ui",NULL,doc.target,NULL,length,NULL};
  switch (operation) {
  case READ_QUERY:
  case READ_TABLE: args[3] = "table-read"; break;
  case READ_TEXT: args[3] = "document-read"; break;
  case WRITE_TEXT: args[3] = "document-save"; args[5] = doc.version; break;
  case COPY_TABLE: args[3] = "table-copy"; args[5] = doc.table_extension; break;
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
  case CALENDAR: case WEATHER: case MAIL: case MAIL_SEND: case MAIL_SAVE:
    args[1] = operation == CALENDAR ? "--calendar-ui" : operation == WEATHER ? "--weather-ui" : "--mail-ui";
    args[2] = NULL;
    if (operation == MAIL_SAVE) {
      args[2] = "--save-attachment";
      args[3] = doc.target;
      args[4] = NULL;
    } else if (operation == MAIL_SEND && mail_files.count) {
      args[2] = "--attach";
      for (size_t i=0; i<mail_files.count; ++i) args[3+i] = mail_files.paths[i];
      args[3+mail_files.count] = NULL;
    }
    break;
  case REGEX_TOOL:
    args[1] = "--regex-ui";
    args[2] = NULL;
    break;
  case SPATIAL:
    args[1] = "--audio-spatial";
    args[2] = "--ui";
    args[3] = NULL;
    break;
  case SHEET_OPEN: case SHEET_NEW: case SHEET_PAGE: case SHEET_PDF: case SHEET_SAVE: case SHEET_UPDATE:
    args[1] = doc.office ? "--office-ui" : "--spreadsheet-ui";
    args[2] = operation == SHEET_PDF ? "pdf" : operation == SHEET_SAVE ? "save" : operation == SHEET_UPDATE ? "update" : "read";
    char kind = operation == SHEET_NEW ? doc.next_kind : doc.office_kind;
    char *empty = !doc.office ? "-" : kind == 'p' ? "pptx" : "docx";
    args[3] = operation == SHEET_OPEN ? doc.target : operation == SHEET_NEW || !*doc.path ? empty : doc.path;
    args[4] = operation == SHEET_SAVE || operation == SHEET_PDF ? doc.target : "--stdin";
    args[5] = operation == SHEET_SAVE || operation == SHEET_PDF ? "--stdin" : NULL;
    args[6] = NULL;
    break;
  case OFFICE_STATUS:
    args[1] = "--office-ui";
    args[2] = "status";
    args[3] = NULL;
    break;
  default: return;
  }
  doc.operation = operation;
  doc.eof = false;
  if (operation >= MAIL) doc.deadline = hal.millis()+45000;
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
                             doc.operation == PICK_QUERY ? READ_QUERY :
                             doc.operation == PICK_TABLE ? READ_TABLE :
                             doc.operation == PICK_TABLE_COPY ? COPY_TABLE :
                             doc.operation == PICK_IMAGE ? READ_IMAGE :
                             doc.operation == PICK_IMAGE_SAVE ? SAVE_IMAGE :
                             doc.operation == PICK_SHEET ? SHEET_OPEN :
                             doc.operation == PICK_SHEET_PDF ? SHEET_PDF :
                             doc.operation == PICK_SHEET_COPY ? SHEET_SAVE : COPY_TEXT;
  begin(operation);
}
void app_document_open_path(unsigned id,const char *path,enum DocumentKind kind) {
  if (app_document_busy() || screen_guard_active() || power_waiting()) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  doc.request = id;
  if (kind == DOCUMENT_IMAGE) clear_image_input();
  doc.operation = kind == DOCUMENT_IMAGE ? PICK_IMAGE : kind == DOCUMENT_TABLE ? PICK_TABLE : PICK_OPEN;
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
static void choose_copy(const char *value,bool table) {
  const char *text = strchr(value,'\n');
  if (!text) { reply("E\tinvalid"); return; }
  size_t mode = (size_t)(text-value);
  const char *extension = mode == 4 && !memcmp(value,"html",4) ? "html" :
                          mode == 4 && !memcmp(value,"json",4) ? "json" :
                          mode == 2 && !memcmp(value,"md",2) ? "md" : "txt";
  if (table) {
    if (mode == 3 && !memcmp(value,"csv",3)) extension = "csv";
    else if (mode == 3 && !memcmp(value,"tsv",3)) extension = "tsv";
    else if (strcmp(extension,"json")) { reply("E\tinvalid"); return; }
    strcpy(doc.table_extension,extension);
  }
  if (!take_input(text+1)) return;
  char suggestion[256];
  if (*doc.name) {
    const char *dot = strrchr(doc.name,'.');
    size_t source = dot && dot != doc.name ? (size_t)(dot-doc.name) : strlen(doc.name);
    size_t end = source < 200 ? source : 200;
    while (end && ((unsigned char)doc.name[end] & 0xc0) == 0x80) --end;
    snprintf(suggestion,sizeof suggestion,"%.*s (copy).%s",(int)end,doc.name,!table && dot && dot[1] && strlen(dot+1)<24 ? dot+1 : extension);
  } else snprintf(suggestion,sizeof suggestion,"%s.%s",tr(T_text_untitled),extension);
  char directory[PATH_MAX];
  snprintf(directory,sizeof directory,"%s",*doc.path ? doc.path : ".");
  char *slash = strrchr(directory,'/');
  if (slash) slash[slash == directory ? 1 : 0] = 0;
  doc.operation = table ? PICK_TABLE_COPY : PICK_COPY;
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
  bool table = !strcmp(request,"table-open");
  bool query = !strcmp(request,"query-open");
  if (query || table || !strcmp(request,"open")) {
    char directory[PATH_MAX];
    snprintf(directory,sizeof directory,"%s",*doc.path ? doc.path : ".");
    char *slash = strrchr(directory,'/');
    if (slash) slash[slash == directory ? 1 : 0] = 0;
    doc.operation = query ? PICK_QUERY : table ? PICK_TABLE : PICK_OPEN;
    file_picker_open(WIN_CONTENT,directory,query ? "json" : table ? "csv,tsv,json" : "*",chosen,NULL);
  } else if (!strcmp(request,"new")) {
    forget_file();
    reply("D\t\n");
  } else if (!strncmp(request,"copy\n",5)) {
    choose_copy(request+5,false);
  } else if (!strncmp(request,"table-copy\n",11)) {
    choose_copy(request+11,true);
  } else if (!strncmp(request,"save\n",5) && *doc.path) {
    if (take_input(request+5)) {
      strcpy(doc.target,doc.path);
      begin(WRITE_TEXT);
    }
  } else if (!strncmp(request,"markdown\n",9)) {
    if (take_input(request+9)) begin(MARKDOWN);
  } else if (!strncmp(request,"clip\n",5) && request[5] && strlen(request+5) < CLIPBOARD_CAPACITY) {
    reply(clipboard_copy(request+5) ? "OK" : "E\tclipboard");
  } else if (!strcmp(request,"paste")) {
    char text[CLIPBOARD_CAPACITY+2] = "P\n";
    if (clipboard_paste(text+2)) reply(text);
    else reply("C");
    explicit_bzero(text,sizeof text);
  } else reply("E\tinvalid");
}

static void table_request(unsigned id,const char *request,bool office) {
  if (app_document_busy() || screen_guard_active() || power_waiting()) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  if (!strcmp(request,"paste") || !strncmp(request,"clip\n",5)) {
    app_document_request(id,request);
    return;
  }
  doc.request = id;
  doc.office = office;
  bool pdf = !strncmp(request,"pdf\n",4);
  const char *open_extensions = !strcmp(request,"open") ? (office ? "docx,pptx" : "xlsx") :
      office && (!strcmp(request,"open-docx") || !strcmp(request,"open-pptx")) ? request+5 : NULL;
  enum ClipboardFormat format = office ? CLIP_OFFICE : CLIP_GRID;
  if (!strncmp(request,office ? "rich-store\n" : "grid-store\n",11)) {
    reply(clipboard_copy_formatted(format,request+11) ? "OK" : "E\tclipboard");
  } else if (!strcmp(request,office ? "rich-read" : "grid-read")) {
    char result[CLIPBOARD_CAPACITY+2] = "P\n";
    uint64_t revision;
    if (clipboard_paste_versioned(result+2,&revision)) {
      const char *formatted = clipboard_formatted(format,revision);
      reply(formatted ? formatted : result);
    } else reply("C");
    explicit_bzero(result,sizeof result);
  } else if (!office && !strncmp(request,"grid-copy\n",10)) {
    const char *value = request+10;
    if (!*value || strlen(value) >= CLIPBOARD_CAPACITY || !clipboard_copy(value)) {
      reply("E\tclipboard");
      return;
    }
    char result[32];
    snprintf(result,sizeof result,"OK\n%llu",(unsigned long long)clipboard_files.revision);
    reply(result);
  } else if (!office && !strcmp(request,"grid-paste")) {
    char result[CLIPBOARD_CAPACITY+32];
    uint64_t revision;
    if (clipboard_paste_versioned(result+32,&revision)) {
      char prefix[32];
      size_t length = (size_t)snprintf(prefix,sizeof prefix,"P%llu\n",(unsigned long long)revision);
      memcpy(result+32-length,prefix,length);
      reply(result+32-length);
    } else reply("C");
    explicit_bzero(result,sizeof result);
  } else if (office && !strcmp(request,"status")) {
    begin(OFFICE_STATUS);
  } else if ((!office && !strcmp(request,"new")) ||
             (office && (!strcmp(request,"new-docx") || !strcmp(request,"new-pptx")))) {
    doc.next_kind = office ? request[4] : 'd';
    begin(SHEET_NEW);
  } else if (open_extensions || pdf || !strncmp(request,"save\n",5)) {
    char directory[PATH_MAX];
    snprintf(directory,sizeof directory,"%s",*doc.path ? doc.path : ".");
    char *slash = strrchr(directory,'/');
    if (slash) slash[slash == directory ? 1 : 0] = 0;
    if (open_extensions) {
      doc.operation = PICK_SHEET;
      file_picker_open(WIN_CONTENT,directory,open_extensions,chosen,NULL);
    } else if (take_input(request+(pdf ? 4 : 5))) {
      char suggestion[256];
      const char *name = *doc.path ? strrchr(doc.path,'/')+1 : tr(T_text_untitled);
      const char *dot = strrchr(name,'.');
      size_t end = dot ? (size_t)(dot-name) : strlen(name);
      if (end > 200) end = 200;
      while (end && ((unsigned char)name[end] & 0xc0) == 0x80) --end;
      const char *extension = pdf ? "pdf" : !office ? "xlsx" : doc.office_kind == 'p' ? "pptx" : "docx";
      snprintf(suggestion,sizeof suggestion,"%.*s%s.%s",(int)end,name,*doc.path && !pdf ? " (copy)" : "",extension);
      doc.operation = pdf ? PICK_SHEET_PDF : PICK_SHEET_COPY;
      file_picker_save(WIN_CONTENT,directory,suggestion,T_picker_save_document,chosen,NULL);
    }
  } else if (!strncmp(request,"update\n",7) && *doc.path) {
    if (take_input(request+7)) begin(SHEET_UPDATE);
  } else if (!strncmp(request,"page\n",5)) {
    if (take_input(request+5)) begin(SHEET_PAGE);
  } else reply("E\tinvalid");
}
void app_document_spreadsheet_request(unsigned id,const char *request) {
  if (!strncmp(request,"sheet-",6)) table_request(id,request+6,false);
  else if (!strcmp(request,"paste") || !strncmp(request,"clip\n",5)) table_request(id,request,false);
  else webview_editor_reply(id,"E\tinvalid");
}
void app_document_office_request(unsigned id,const char *request) {
  table_request(id,request,true);
}
static void open_table_path(unsigned id,const char *path,bool office) {
  if (app_document_busy() || screen_guard_active() || power_waiting()) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  doc.request = id;
  doc.office = office;
  doc.operation = PICK_SHEET;
  chosen(path,NULL);
}
void app_document_spreadsheet_open_path(unsigned id,const char *path) { open_table_path(id,path,false); }
void app_document_office_open_path(unsigned id,const char *path) { open_table_path(id,path,true); }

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

void app_document_regex_request(unsigned id,const char *request) {
  if (app_document_busy() || screen_guard_active() || power_waiting() || strlen(request)>256*1024) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  doc.request=id;
  if (take_input(request)) begin(REGEX_TOOL);
}

void app_document_daily_request(unsigned id,const char *request,bool weather) {
  if (app_document_busy() || screen_guard_active() || power_waiting() || strlen(request)>4096) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  doc.request=id;
  if (take_input(request)) begin(weather ? WEATHER : CALENDAR);
}

void app_document_spatial_request(unsigned id,const char *request) {
  if (!strcmp(request,"progress")) {
    webview_editor_reply(id,spatial_live ? "{\"active\":true}" :
                         spatial_ok ? "{\"ok\":true}" : "E\tio");
    return;
  }
  if (!strcmp(request,"stop")) {
    if (doc.operation == SPATIAL && doc.worker > 0) {
      if (doc.spatial_stop) {
        webview_editor_reply(id,"E\tunavailable");
        return;
      }
      doc.spatial_stop = id;
      kill(doc.worker,SIGTERM);
      close_fd();
      return;
    }
    webview_editor_reply(id,"{\"ok\":true}");
    return;
  }
  if (app_document_busy() || doc.retiring > 0 || screen_guard_active() ||
      power_waiting() || strlen(request)>512) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  doc.request = id;
  if (take_input(request)) begin(SPATIAL);
}
static void mail_attachments_chosen(const char *directory,const char *const *names,size_t count,void *unused) {
  (void)unused;
  if (doc.operation != PICK_MAIL_ATTACH) return;
  if (!*mail_phrase || screen_guard_active() || power_waiting() || directory[0] != '/' ||
      !count || count > MAIL_ATTACHMENTS) {
    reply("E\tunavailable");
    return;
  }
  static const char hex[] = "0123456789abcdef";
  char response[3+MAIL_ATTACHMENTS*(2*NAME_MAX+1)] = "A\t", *out = response + 2;
  for (size_t i=0; i<count; ++i) {
    const char *name = names[i];
    size_t size = strnlen(name,NAME_MAX+1);
    if (!size || size > NAME_MAX || strchr(name,'/') || !strcmp(name,".") || !strcmp(name,"..") ||
        strlen(directory) + size + 1 >= PATH_MAX) {
      reply("E\tattachment_input");
      return;
    }
    for (size_t j=0; j<size; ++j) {
      unsigned char byte = name[j];
      *out++ = hex[byte >> 4];
      *out++ = hex[byte & 15];
    }
    *out++ = '\n';
  }
  *out = 0;
  explicit_bzero(&mail_files,sizeof mail_files);
  for (size_t i=0; i<count; ++i)
    snprintf(mail_files.paths[i],PATH_MAX,"%s/%s",directory,names[i]);
  mail_files.count = count;
  reply(response);
}
static void mail_save_chosen(const char *path,void *unused) {
  (void)unused;
  if (doc.operation != PICK_MAIL_SAVE) return;
  if (!*mail_phrase || screen_guard_active() || power_waiting() || path[0] != '/' ||
      strnlen(path,sizeof doc.target) >= sizeof doc.target) {
    reply("E\tunavailable");
    return;
  }
  strcpy(doc.target,path);
  begin(MAIL_SAVE);
}
void app_document_mail_request(unsigned id,const char *request) {
  if (app_document_busy() || screen_guard_active() || power_waiting()) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  if (!strcmp(request,"mail-lock")) {
    clear_mail();
    webview_editor_reply(id,"{\"ok\":true}");
    return;
  }
  if (*mail_phrase && !strcmp(request,"mail-forget")) {
    explicit_bzero(&mail_files,sizeof mail_files);
    webview_editor_reply(id,"{\"ok\":true,\"value\":true}");
    return;
  }
  if (*mail_phrase && !strcmp(request,"mail-attach")) {
    doc.request = id;
    doc.operation = PICK_MAIL_ATTACH;
    file_picker_open_many(WIN_CONTENT,".","*",MAIL_ATTACHMENTS,mail_attachments_chosen,NULL);
    return;
  }
  const char *command;
  char suggestion[NAME_MAX+1] = "";
  enum Operation operation = MAIL;
  if (!strncmp(request,"mail-unlock\n",12)) {
    const char *phrase = request+12;
    size_t length = strlen(phrase);
    if (!length || length >= sizeof mail_phrase || strpbrk(phrase,"\r\n")) {
      webview_editor_reply(id,"E\tlocked");
      return;
    }
    clear_mail();
    memcpy(mail_phrase,phrase,length);
    command = "{\"op\":\"unlock\"}";
  } else if (*mail_phrase && !strncmp(request,"mail\n",5)) command = request+5;
  else if (*mail_phrase && !strncmp(request,"mail-send\n",10)) {
    operation = MAIL_SEND;
    command = request+10;
  } else if (*mail_phrase && !strncmp(request,"mail-save\n",10)) {
    const char *name = request+10, *separator = strchr(name,'\n');
    if (!separator || separator == name || separator-name >= (ptrdiff_t)sizeof suggestion) {
      webview_editor_reply(id,"E\tinvalid");
      return;
    }
    memcpy(suggestion,name,(size_t)(separator-name));
    if (suggestion[0] == '.' || strpbrk(suggestion,"/\\\r\t")) {
      webview_editor_reply(id,"E\tinvalid");
      return;
    }
    operation = PICK_MAIL_SAVE;
    command = separator+1;
  }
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
  if (operation == PICK_MAIL_SAVE) {
    doc.operation = operation;
    file_picker_save(WIN_CONTENT,".",suggestion,T_picker_save_attachment,mail_save_chosen,NULL);
  } else begin(operation);
}
static bool valid_version(const char *value) {
  return value && *value && strlen(value) < sizeof doc.version &&
         value[strspn(value,"0123456789abcdef:")] == 0;
}
static void result(void) {
  if (doc.operation == SHEET_PDF) {
    if (strncmp(doc.output,"{\"error\":",9) && strstr(doc.output,"\"exported\":true")) files_text_created(doc.target);
    reply(doc.output);
    return;
  }
  if (doc.operation == SHEET_UPDATE) {
    if (strncmp(doc.output,"{\"error\":",9) && strstr(doc.output,"\"saved\":true")) files_text_saved(doc.path);
    reply(doc.output);
    return;
  }
  if (doc.operation == SHEET_OPEN || doc.operation == SHEET_NEW || doc.operation == SHEET_SAVE) {
    if (strncmp(doc.output,"{\"error\":",9) == 0) { reply(doc.output); return; }
    if (doc.operation == SHEET_NEW) {
      forget_file();
      doc.office_kind = doc.next_kind;
    } else {
      strcpy(doc.path,doc.target);
      const char *ext = strrchr(doc.path,'.');
      if (doc.office) doc.office_kind = ext && !strcasecmp(ext,".pptx") ? 'p' : 'd';
    }
    if (doc.operation == SHEET_SAVE) files_text_created(doc.path);
    reply(doc.output);
    return;
  }
  if (doc.operation == READ_IMAGE || doc.operation == SAVE_IMAGE ||
      doc.operation == IMPORT_BITMAP || doc.operation >= MAIL) {
    if (doc.operation >= MAIL && doc.operation <= MAIL_SAVE && strstr(doc.output,"\"code\":\"locked\""))
      clear_mail();
    if (doc.operation == MAIL_SEND && strstr(doc.output,"\"sent\":true"))
      explicit_bzero(&mail_files,sizeof mail_files);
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
  else if ((doc.operation == READ_TEXT || doc.operation == READ_QUERY || doc.operation == READ_TABLE) && !strncmp(header,"T\t",2)) {
    char *fields = header+2, *version = strsep(&fields,"\t");
    char *hex = strsep(&body,"\n"), *name = strsep(&body,"\n");
    char resolved[PATH_MAX];
    if (valid_version(version) && fields && *fields >= '0' && *fields <= '3' && !fields[1] &&
        hex && name && strlen(name) < sizeof doc.name && body &&
        file_wire_decode_path(hex,resolved,sizeof resolved) && resolved[0] == '/' &&
        asprintf(&message,"D\t%s\n%s",name,body) >= 0) {
      /* 匯入查詢設定只讀取參數，保留目前表格的來源與版本。 */
      if (doc.operation != READ_QUERY) {
        strcpy(doc.path,resolved);
        strcpy(doc.name,name);
        strcpy(doc.version,version);
        doc.format = *fields;
      }
    }
  } else if (doc.operation == COPY_TABLE && (*header == 'S' || *header == 'U') &&
             header[1] == '\t' && valid_version(header+2) && body && *body) {
    /* 匯出副本不改變目前開啟的來源與版本。 */
    files_text_created(doc.target);
    asprintf(&message,"%c\t%s",*header,body);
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
    if (doc.operation == SPATIAL && doc.request && doc.received >= 10 &&
        !memcmp(doc.output,"AOS-AUDIO ",10)) {
      char *line = memchr(doc.output,'\n',doc.received);
      if (!line) continue;
      *line = 0;
      spatial_live = true;
      spatial_ok = false;
      webview_editor_reply(doc.request,doc.output+10);
      doc.request = 0;
      size_t used = (size_t)(line+1-doc.output);
      doc.received -= used;
      memmove(doc.output,line+1,doc.received);
    }
  }
}
void app_document_poll(void) {
  bool guarded = screen_guard_active() || power_waiting();
  if (guarded) {
    mirror_revision = 0;
    clear_mail();
    clear_image_input();
  }
  if (doc.retiring > 0) {
    pid_t waited = waitpid(doc.retiring,NULL,WNOHANG);
    if (waited > 0 || (waited < 0 && errno == ECHILD)) doc.retiring = 0;
  }
  if ((doc.operation == PICK_OPEN || doc.operation == PICK_QUERY || doc.operation == PICK_TABLE || doc.operation == PICK_TABLE_COPY || doc.operation == PICK_COPY || doc.operation == PICK_IMAGE ||
       doc.operation == PICK_IMAGE_SAVE || doc.operation == PICK_MAIL_ATTACH ||
       doc.operation == PICK_MAIL_SAVE || doc.operation == PICK_SHEET ||
       doc.operation == PICK_SHEET_COPY || doc.operation == PICK_SHEET_PDF) && !file_picker_belongs_to(WIN_CONTENT)) {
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
  if (((doc.operation == WEATHER || doc.operation == REGEX_TOOL || doc.operation == CALENDAR || doc.operation == SPATIAL) &&
       (guarded || hal.millis() >= doc.deadline)) ||
      (doc.operation >= SHEET_OPEN && (guarded || hal.millis() >= doc.deadline)) ||
      (doc.operation >= MAIL && doc.operation <= MAIL_SAVE && (!*mail_phrase || hal.millis() >= doc.deadline)) ||
      (guarded && (doc.operation == READ_IMAGE || doc.operation == IMPORT_BITMAP ||
                   doc.operation == EXPORT_BITMAP))) {
    kill(doc.worker,SIGTERM);
    doc.retiring = doc.worker;
    doc.worker = 0;
    reply(doc.operation == MAIL_SEND && !guarded ? "E\tdelivery_unknown" : "E\tunavailable");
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
