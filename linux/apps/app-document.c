#define _GNU_SOURCE
#include "app-document.h"
#include "../input/clipboard.h"
#include "../files/file-picker.h"
#include "../files/files-view.h"
#include "../files/file-wire.h"
#include "../monitor/monitor-view.h"
#include "../shell/power.h"
#include "strings.h"
#include "../ui/surface.h"
#include "../terminal/terminal.h"
#include "../webview/client.h"
#include "../webview/protocol.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum Operation { IDLE, PICK_ARCHIVE, PICK_PACK, PICK_EXTRACT, PICK_REA, PICK_LOG, PICK_STORAGE, PICK_OPEN, PICK_QUERY, PICK_TABLE, PICK_TABLE_COPY, COPY_TABLE, PICK_COPY, READ_TEXT, READ_QUERY, READ_TABLE, WRITE_TEXT, COPY_TEXT, MARKDOWN,
                 PICK_IMAGE, PICK_IMAGE_SAVE, READ_IMAGE, SAVE_IMAGE, IMPORT_BITMAP, EXPORT_BITMAP,
                 PICK_MAIL_ATTACH, PICK_MAIL_SAVE, PICK_CALENDAR_SAVE, PICK_CALENDAR_OPEN, MAIL, MAIL_SEND, MAIL_SAVE, CALENDAR, CALENDAR_SAVE, CALENDAR_OPEN, CONTACTS, TASKS, INVENTORY, HABITS, OCCASIONS, SHOPPING, PACKING, LENDING, DAYBOOK, MATTER, WEATHER, REA_HEX, REA_FILE, LOG_FILE, LOG_SYSTEM, FRAME_TRANSFER, PROMPT_REQUEST, ANALYSIS_REQUEST, STORAGE_LIST, REGEX_TOOL, SPATIAL,
                 PICK_SHEET, PICK_SHEET_COPY, PICK_SHEET_PDF, SHEET_OPEN, SHEET_PDF, SHEET_NEW, SHEET_PAGE, SHEET_SAVE, SHEET_UPDATE, OFFICE_STATUS, ARCHIVE_OPEN, ARCHIVE_PAGE, ARCHIVE_VERIFY, ARCHIVE_PACK, ARCHIVE_EXTRACT, ARCHIVE_EDIT };
enum { MAIL_ATTACHMENTS = 4 };
#include "app-view.h"
#include "../shell/windows.h"
#include "app-uart.h"
#include "../files/archive-drop.h"
static struct DocumentState {
  struct UartSession uart;
  struct ArchiveDrop drop;
  struct {
    char path[PATH_MAX], target[PATH_MAX], name[768], version[160], format, office_kind, next_kind;
    char *input, *output;
    char rea_offset[12], archive_index[64 * 6];
    char table_extension[sizeof "jsonl"];
    size_t length, sent, received, capacity;
    int fd, preview_cache;
    pid_t worker, retiring;
    uint64_t deadline;
    uint64_t clipboard_revision;
    unsigned request, spatial_stop;
    enum Operation operation;
    bool eof, office;
  } doc;
  struct { char *data; size_t size, used; } image_input;
  char mail_phrase[513];
  struct {
    char paths[MAIL_ATTACHMENTS][PATH_MAX];
    size_t count;
  } mail_files;
  uint64_t mirror_revision;
  bool spatial_live, spatial_ok;

} documents[CONTENT_LIMIT] = {
  [0 ... CONTENT_LIMIT-1] = {.uart={.fd=-1},.doc={.fd=-1,.preview_cache=-1,.format='0'}}
};
static struct DocumentState *ds=documents;
void app_document_bind(unsigned slot) { ds=&documents[slot]; }

const char *app_document_basename(unsigned slot) {
  if(slot>=CONTENT_LIMIT)return "";
  const char *name=strrchr(documents[slot].doc.path,'/');
  return name?name+1:"";
}

static void clear_image_input(void) {
  if (ds->image_input.data) explicit_bzero(ds->image_input.data,ds->image_input.used);
  free(ds->image_input.data);
  ds->image_input.data = NULL;
  ds->image_input.size = ds->image_input.used = 0;
}

bool app_document_busy(void) { return ds->doc.operation != IDLE; }
int app_document_fd(void) { return ds->uart.fd>=0 ? ds->uart.fd : ds->doc.fd; }
short app_document_events(void) { return POLLIN | (ds->doc.sent < ds->doc.length ? POLLOUT : 0); }

static void release_buffers(void) {
  if (ds->doc.input) explicit_bzero(ds->doc.input,ds->doc.length);
  if (ds->doc.output) explicit_bzero(ds->doc.output,ds->doc.received);
  free(ds->doc.input);
  free(ds->doc.output);
  ds->doc.input = ds->doc.output = NULL;
  ds->doc.length = ds->doc.sent = ds->doc.received = ds->doc.capacity = 0;
}
static void close_fd(void) {
  if (ds->doc.fd >= 0) close(ds->doc.fd);
  ds->doc.fd = -1;
}
static void reply(const char *message) {
  if (ds->spatial_live && ds->doc.operation == SPATIAL) {
    ds->spatial_live = false;
    ds->spatial_ok = !strncmp(message,"{",1) && !ds->doc.spatial_stop;
  }
  if (ds->doc.request) webview_editor_reply(ds->doc.request,message);
  if (ds->doc.spatial_stop) webview_editor_reply(ds->doc.spatial_stop,"{\"ok\":true}");
  close_fd();
  release_buffers();
  ds->doc.operation = IDLE;
  ds->doc.request = 0;
  ds->doc.spatial_stop = 0;
}
static void clear_preview_cache(void) {
  if (ds->doc.preview_cache >= 0) close(ds->doc.preview_cache);
  ds->doc.preview_cache = -1;
}
static void forget_file(void) {
  clear_preview_cache();
  ds->doc.path[0] = ds->doc.name[0] = ds->doc.version[0] = 0;
  ds->doc.format = '0';
  ds->doc.office_kind = 'd';
}
static void clear_mail(void) {
  explicit_bzero(ds->mail_phrase,sizeof ds->mail_phrase);
  explicit_bzero(&ds->mail_files,sizeof ds->mail_files);
}
void app_document_reset(void) {
  archive_drop_clear(&ds->drop);
  uart_close(&ds->uart);
  ds->spatial_live = ds->spatial_ok = false;
  if (ds->doc.worker > 0) {
    kill(ds->doc.worker,SIGTERM);
    ds->doc.retiring = ds->doc.worker;
    ds->doc.worker = 0;
  }
  close_fd();
  release_buffers();
  clear_image_input();
  clear_mail();
  ds->doc.operation = IDLE;
  ds->doc.request = 0;
  ds->doc.spatial_stop = 0;
  forget_file();
}
void app_document_mirror_clipboard(void) {
  if (clipboard_guest_available()) ds->mirror_revision = clipboard_files.revision;
}
static void launch_document_job(enum Operation operation,char **args);
static void begin(enum Operation operation) {
  char length[24], format[] = {ds->doc.format,0};
  snprintf(length,sizeof length,"%zu",ds->doc.length);
  char *args[4+MAIL_ATTACHMENTS] = {"agenticos","--files","--ui",NULL,ds->doc.target,NULL,length,NULL};
  switch (operation) {
  case READ_QUERY:
  case READ_TABLE: args[3] = "table-read"; break;
  case READ_TEXT: args[3] = "document-read"; break;
  case WRITE_TEXT: args[3] = "document-save"; args[5] = ds->doc.version; break;
  case COPY_TABLE: args[3] = "table-copy"; args[5] = ds->doc.table_extension; break;
  case COPY_TEXT: args[3] = "document-copy"; args[5] = format; break;
  case MARKDOWN: args[3] = "document-markdown"; args[4] = length; break;
  case READ_IMAGE: case SAVE_IMAGE:
    args[1] = "--paint-file";
    args[2] = operation == READ_IMAGE ? "open" : "save";
    args[3] = ds->doc.target;
    args[4] = operation == SAVE_IMAGE ? length : NULL;
    args[5] = NULL;
    break;
  case IMPORT_BITMAP: case EXPORT_BITMAP:
    args[1] = "--paint-file";
    args[2] = operation == IMPORT_BITMAP ? "from-bitmap" : "to-bitmap";
    args[3] = length;
    args[4] = NULL;
    break;
  case CALENDAR_OPEN:
    args[1] = "--calendar-import";
    args[2] = "read";
    args[3] = ds->doc.target;
    args[4] = NULL;
    break;
  case CALENDAR_SAVE:
    args[1] = "--calendar-ics";
    args[2] = ds->doc.target;
    args[3] = NULL;
    break;
  case MATTER:
    args[1] = "--matter-ui";
    args[2] = NULL;
    break;
  case DAYBOOK: case HABITS: case OCCASIONS: case SHOPPING: case PACKING: case LENDING: case INVENTORY: case TASKS: case CONTACTS: {
    static char *const commands[] = {
      [DAYBOOK]="--daybook-ui", [HABITS]="--habits-ui", [OCCASIONS]="--occasions-ui", [PACKING]="--packing-ui", [SHOPPING]="--shopping-ui",
      [LENDING]="--lending-ui", [INVENTORY]="--inventory-ui", [TASKS]="--tasks-ui", [CONTACTS]="--contacts-ui"
    };
    args[1] = commands[operation];
    args[2] = NULL;
    break;
  }
  case CALENDAR: case WEATHER: case MAIL: case MAIL_SEND: case MAIL_SAVE:
    args[1] = operation == CALENDAR ? "--calendar-ui" : operation == WEATHER ? "--weather-ui" : "--mail-ui";
    args[2] = NULL;
    if (operation == MAIL_SAVE) {
      args[2] = "--save-attachment";
      args[3] = ds->doc.target;
      args[4] = NULL;
    } else if (operation == MAIL_SEND && ds->mail_files.count) {
      args[2] = "--attach";
      for (size_t i=0; i<ds->mail_files.count; ++i) args[3+i] = ds->mail_files.paths[i];
      args[3+ds->mail_files.count] = NULL;
    }
    break;
  case REA_FILE:
    args[1] = "--rea";
    args[2] = "--file";
    args[3] = ds->doc.path;
    args[4] = ds->doc.rea_offset;
    args[5] = NULL;
    break;
  case REA_HEX:
    args[1] = "--rea";
    args[2] = NULL;
    break;
  case FRAME_TRANSFER:
    args[1] = "--render-performance";
    args[2] = "--json";
    args[3] = NULL;
    break;
  case PROMPT_REQUEST: case ANALYSIS_REQUEST:
    args[1] = "--local-tool";
    args[2] = operation == ANALYSIS_REQUEST ? "--analysis-request" : "--prompt-request";
    args[3] = NULL;
    break;
  case STORAGE_LIST:
    args[1] = "--storage-report";
    args[2] = "--inventory";
    args[3] = ds->doc.target;
    args[4] = NULL;
    break;
  case LOG_FILE:
    args[1] = "--log-tail";
    args[2] = ds->doc.target;
    args[3] = "100";
    args[4] = NULL;
    break;
  case LOG_SYSTEM:
    args[0] = "agenticos-monitor";
    args[1] = "system-log";
    args[2] = "100";
    args[3] = "--json";
    args[4] = NULL;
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
    args[1] = ds->doc.office ? "--office-ui" : "--spreadsheet-ui";
    args[2] = operation == SHEET_PDF ? "pdf" : operation == SHEET_SAVE ? "save" : operation == SHEET_UPDATE ? "update" : "read";
    char kind = operation == SHEET_NEW ? ds->doc.next_kind : ds->doc.office_kind;
    char *empty = !ds->doc.office ? "-" : kind == 'p' ? "pptx" : "docx";
    args[3] = operation == SHEET_OPEN ? ds->doc.target : operation == SHEET_NEW || !*ds->doc.path ? empty : ds->doc.path;
    args[4] = operation == SHEET_SAVE || operation == SHEET_PDF ? ds->doc.target : "--stdin";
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
  launch_document_job(operation,args);
}
static void launch_document_job(enum Operation operation,char **args) {
  ds->doc.operation = operation;
  ds->doc.eof = false;
  if (operation == MATTER) ds->doc.deadline = hal.millis()+95000;
  else if (operation >= MAIL) ds->doc.deadline = hal.millis()+(operation>=ARCHIVE_OPEN ? 1800000 : 45000);
  const char *failure = operation == EXPORT_BITMAP ? "OK" : "E\tio";
  if (operation == SHEET_OPEN || operation == SHEET_NEW || operation == SHEET_UPDATE ||
      operation == SHEET_SAVE) clear_preview_cache();
  if (ds->doc.office && (operation == SHEET_OPEN || operation == SHEET_PAGE) && *args[3] == '/') {
    if (ds->doc.preview_cache < 0)
      ds->doc.preview_cache = memfd_create("agenticos-office",MFD_CLOEXEC);
    ds->doc.worker = desktop_start_office_read(args,&ds->doc.fd,ds->doc.preview_cache);
  } else {
    ds->doc.worker = desktop_start_helper(operation == LOG_SYSTEM ? MONITOR_CLI_PATH : "/opt/agenticos/agenticos",args,&ds->doc.fd,false);
  }
  if (ds->doc.worker <= 0) reply(failure);
  else if (fcntl(ds->doc.fd,F_SETFL,O_NONBLOCK) < 0) {
    kill(ds->doc.worker,SIGTERM);
    ds->doc.retiring = ds->doc.worker;
    ds->doc.worker = 0;
    reply(failure);
  } else if (!ds->doc.length) shutdown(ds->doc.fd,SHUT_WR);
}
static void chosen(const char *path,void *unused) {
  (void)unused;
  if (strnlen(path,sizeof ds->doc.target) >= sizeof ds->doc.target || path[0] != '/') {
    reply("E\tinvalid");
    return;
  }
  strcpy(ds->doc.target,path);
  enum Operation operation = ds->doc.operation == PICK_OPEN ? READ_TEXT :
                             ds->doc.operation == PICK_QUERY ? READ_QUERY :
                             ds->doc.operation == PICK_TABLE ? READ_TABLE :
                             ds->doc.operation == PICK_TABLE_COPY ? COPY_TABLE :
                             ds->doc.operation == PICK_IMAGE ? READ_IMAGE :
                             ds->doc.operation == PICK_IMAGE_SAVE ? SAVE_IMAGE :
                             ds->doc.operation == PICK_SHEET ? SHEET_OPEN :
                             ds->doc.operation == PICK_SHEET_PDF ? SHEET_PDF :
                             ds->doc.operation == PICK_SHEET_COPY ? SHEET_SAVE : COPY_TEXT;
  begin(operation);
}
void app_document_open_path(unsigned id,const char *path,enum DocumentKind kind) {
  if (app_document_busy() || screen_guard_active() || power_waiting()) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  ds->doc.request = id;
  if (kind == DOCUMENT_IMAGE) clear_image_input();
  ds->doc.operation = kind == DOCUMENT_IMAGE ? PICK_IMAGE : kind == DOCUMENT_TABLE ? PICK_TABLE : PICK_OPEN;
  chosen(path,NULL);
}
static bool take_input(const char *text) {
  size_t length = strlen(text);
  if (length > WEB_EDITOR_FILE_LIMIT) { reply("E\tpreview_limits"); return false; }
  ds->doc.input = strdup(text);
  if (!ds->doc.input) { reply("E\tio"); return false; }
  ds->doc.length = length;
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
    else if (mode == 5 && !memcmp(value,"jsonl",5)) extension = "jsonl";
    else if (strcmp(extension,"json")) { reply("E\tinvalid"); return; }
    strcpy(ds->doc.table_extension,extension);
  }
  if (!take_input(text+1)) return;
  char suggestion[256];
  if (*ds->doc.name) {
    const char *dot = strrchr(ds->doc.name,'.');
    size_t source = dot && dot != ds->doc.name ? (size_t)(dot-ds->doc.name) : strlen(ds->doc.name);
    size_t end = source < 200 ? source : 200;
    while (end && ((unsigned char)ds->doc.name[end] & 0xc0) == 0x80) --end;
    snprintf(suggestion,sizeof suggestion,"%.*s (copy).%s",(int)end,ds->doc.name,!table && dot && dot[1] && strlen(dot+1)<24 ? dot+1 : extension);
  } else snprintf(suggestion,sizeof suggestion,"%s.%s",tr(T_text_untitled),extension);
  char directory[PATH_MAX];
  snprintf(directory,sizeof directory,"%s",*ds->doc.path ? ds->doc.path : ".");
  char *slash = strrchr(directory,'/');
  if (slash) slash[slash == directory ? 1 : 0] = 0;
  ds->doc.operation = table ? PICK_TABLE_COPY : PICK_COPY;
  file_picker_save(content_window((unsigned)(ds-documents)),directory,suggestion,T_picker_save_document,chosen,NULL);
}
void app_document_request(unsigned id,const char *request) {
  if ((screen_guard_active() || power_waiting()) &&
      (!strcmp(request,"paste") || !strncmp(request,"clip\n",5))) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  if (app_document_busy()) { webview_editor_reply(id,"E\tio"); return; }
  ds->doc.request = id;
  bool table = !strcmp(request,"table-open");
  bool query = !strcmp(request,"query-open");
  bool report = !strcmp(request,"report-open");
  if (query || table || report || !strcmp(request,"open")) {
    char directory[PATH_MAX];
    snprintf(directory,sizeof directory,"%s",*ds->doc.path ? ds->doc.path : ".");
    char *slash = strrchr(directory,'/');
    if (slash) slash[slash == directory ? 1 : 0] = 0;
    ds->doc.operation = query ? PICK_QUERY : table ? PICK_TABLE : PICK_OPEN;
    file_picker_open(content_window((unsigned)(ds-documents)),directory,report ? "xml" : query ? "json" : table ? "csv,tsv,json,jsonl,ndjson" : "*",chosen,NULL);
  } else if (!strcmp(request,"new")) {
    forget_file();
    reply("D\t\n");
  } else if (!strncmp(request,"copy\n",5)) {
    choose_copy(request+5,false);
  } else if (!strncmp(request,"table-copy\n",11)) {
    choose_copy(request+11,true);
  } else if (!strncmp(request,"save\n",5) && *ds->doc.path) {
    if (take_input(request+5)) {
      strcpy(ds->doc.target,ds->doc.path);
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
  if (!strcmp(request,"install-office")) {
    webview_editor_reply(id,terminal_install_office() ? "OK" : "E\tunavailable");
    return;
  }
  ds->doc.request = id;
  ds->doc.office = office;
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
    ds->doc.next_kind = office ? request[4] : 'd';
    begin(SHEET_NEW);
  } else if (open_extensions || pdf || !strncmp(request,"save\n",5)) {
    char directory[PATH_MAX];
    snprintf(directory,sizeof directory,"%s",*ds->doc.path ? ds->doc.path : ".");
    char *slash = strrchr(directory,'/');
    if (slash) slash[slash == directory ? 1 : 0] = 0;
    if (open_extensions) {
      ds->doc.operation = PICK_SHEET;
      file_picker_open(content_window((unsigned)(ds-documents)),directory,open_extensions,chosen,NULL);
    } else if (take_input(request+(pdf ? 4 : 5))) {
      char suggestion[256];
      const char *name = *ds->doc.path ? strrchr(ds->doc.path,'/')+1 : tr(T_text_untitled);
      const char *dot = strrchr(name,'.');
      size_t end = dot ? (size_t)(dot-name) : strlen(name);
      if (end > 200) end = 200;
      while (end && ((unsigned char)name[end] & 0xc0) == 0x80) --end;
      const char *extension = pdf ? "pdf" : !office ? "xlsx" : ds->doc.office_kind == 'p' ? "pptx" : "docx";
      snprintf(suggestion,sizeof suggestion,"%.*s%s.%s",(int)end,name,*ds->doc.path && !pdf ? " (copy)" : "",extension);
      ds->doc.operation = pdf ? PICK_SHEET_PDF : PICK_SHEET_COPY;
      file_picker_save(content_window((unsigned)(ds-documents)),directory,suggestion,T_picker_save_document,chosen,NULL);
    }
  } else if (!strncmp(request,"update\n",7) && *ds->doc.path) {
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
  ds->doc.request = id;
  ds->doc.office = office;
  ds->doc.operation = PICK_SHEET;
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
      ds->image_input.data = malloc(length+1);
    if (ds->image_input.data) ds->image_input.size = length;
    webview_editor_reply(id,ds->image_input.data ? "OK" : "E\tinvalid_image");
    return;
  }
  if (!strncmp(request,"image-part\n",11)) {
    const char *part = request+11;
    size_t length = strlen(part);
    bool valid = length && length <= ds->image_input.size-ds->image_input.used;
    if (valid) {
      memcpy(ds->image_input.data+ds->image_input.used,part,length);
      ds->image_input.used += length;
    } else clear_image_input();
    webview_editor_reply(id,valid ? "OK" : "E\tinvalid_image");
    return;
  }
  ds->doc.request = id;
  if (!strcmp(request,"image-paste")) {
    clear_image_input();
    if (clipboard_host_has_image()) {
      ds->doc.input = clipboard_read_host_image(&ds->doc.length);
      if (ds->doc.input) begin(IMPORT_BITMAP);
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
    if (clipboard_single_file(ds->doc.target,sizeof ds->doc.target)) { begin(READ_IMAGE); return; }
    reply("C");
  } else if (!strcmp(request,"image-copy") && ds->image_input.size && ds->image_input.used == ds->image_input.size) {
    ds->image_input.data[ds->image_input.used] = 0;
    bool copied = clipboard_take_image(ds->image_input.data,ds->image_input.used);
    if (copied) ds->image_input.data = NULL;
    clear_image_input();
    if (copied) app_document_mirror_clipboard();
    reply(copied ? "OK" : "E\tinvalid_image");
  } else if (!strcmp(request,"image-open")) {
    clear_image_input();
    ds->doc.operation = PICK_IMAGE;
    file_picker_open(content_window((unsigned)(ds-documents)),".","png,jpg,jpeg,bmp,gif,webp",chosen,NULL);
  } else if (!strcmp(request,"image-save") && ds->image_input.size && ds->image_input.used == ds->image_input.size) {
    ds->doc.input = ds->image_input.data;
    ds->doc.length = ds->image_input.size;
    ds->image_input.data = NULL;
    clear_image_input();
    char suggestion[256];
    snprintf(suggestion,sizeof suggestion,"%s.png",tr(T_text_untitled));
    ds->doc.operation = PICK_IMAGE_SAVE;
    file_picker_save(content_window((unsigned)(ds-documents)),".",suggestion,T_picker_save_document,chosen,NULL);
  } else {
    clear_image_input();
    reply("E\tinvalid_image");
  }
}

static void rea_chosen(const char *path,void *unused) {
  (void)unused;
  if (ds->doc.operation != PICK_REA) return;
  if (screen_guard_active() || power_waiting() || path[0]!='/' ||
      strnlen(path,sizeof ds->doc.path)>=sizeof ds->doc.path) {
    reply("E\tinvalid");
    return;
  }
  strcpy(ds->doc.path,path);
  strcpy(ds->doc.rea_offset,"0");
  begin(REA_FILE);
}
void app_document_uart_request(unsigned id,const char *request) {
  if (app_document_busy() || screen_guard_active() || power_waiting())
    webview_editor_reply(id,"E\tunavailable");
  else if (!strncmp(request,"clip\n",5)) app_document_request(id,request);
  else uart_send(&ds->uart,id,request);
}
void app_document_rea_request(unsigned id,const char *request) {
  if (app_document_busy() || screen_guard_active() || power_waiting()) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  if (!strncmp(request,"clip\n",5) || !strcmp(request,"paste")) {
    app_document_request(id,request);
    return;
  }
  ds->doc.request=id;
  if (!strcmp(request,"open")) {
    ds->doc.operation=PICK_REA;
    file_picker_open(content_window((unsigned)(ds-documents)),".","*",rea_chosen,NULL);
  } else if (!strncmp(request,"page\n",5) && *ds->doc.path && request[5] &&
             strlen(request+5)<sizeof ds->doc.rea_offset &&
             strspn(request+5,"0123456789")==strlen(request+5)) {
    strcpy(ds->doc.rea_offset,request+5);
    begin(REA_FILE);
  } else if (!strncmp(request,"hex\n",4) && strlen(request+4)<=256*1024) {
    if (take_input(request+4)) begin(REA_HEX);
  } else reply("E\tinvalid");
}

/* 路徑只由原生選檔器提供。網頁只能重讀本視窗先前成功載入的檔案。 */
void app_document_frame_request(unsigned id) {
  if (app_document_busy() || screen_guard_active() || power_waiting()) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  ds->doc.request=id;
  begin(FRAME_TRANSFER);
}

static void read_source_chosen(const char *path,void *unused) {
  (void)unused;
  bool folder=ds->doc.operation==PICK_STORAGE;
  if (!folder && ds->doc.operation!=PICK_LOG) return;
  if (folder && (window_focus()!=app_view_owner() || !window_content_visible(app_view_owner()))) {
    reply("E\tunavailable");
    return;
  }
  if (screen_guard_active() || power_waiting() || path[0]!='/' ||
      strnlen(path,sizeof ds->doc.target)>=sizeof ds->doc.target) {
    reply("E\tunavailable");
    return;
  }
  strcpy(ds->doc.target,path);
  begin(folder ? STORAGE_LIST : LOG_FILE);
}
void app_document_storage_request(unsigned id) {
  if (app_document_busy() || screen_guard_active() || power_waiting() ||
      window_focus()!=app_view_owner() || !window_content_visible(app_view_owner())) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  ds->doc.request=id;
  ds->doc.operation=PICK_STORAGE;
  file_picker_open(content_window((unsigned)(ds-documents)),".",NULL,read_source_chosen,NULL);
}
void app_document_log_request(unsigned id,const char *request) {
  if (app_document_busy() || screen_guard_active() || power_waiting()) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  ds->doc.request=id;
  if (!strcmp(request,"log-open")) {
    ds->doc.operation=PICK_LOG;
    file_picker_open(content_window((unsigned)(ds-documents)),".","*",read_source_chosen,NULL);
  } else if (!strcmp(request,"log-refresh") && ds->doc.path[0]=='/') {
    strcpy(ds->doc.target,ds->doc.path);
    begin(LOG_FILE);
  } else if (!strcmp(request,"log-system")) begin(LOG_SYSTEM);
  else reply("E\tunavailable");
}

/* 固定參數啟動背景程序。範本名稱、欄位與內容都留在標準輸入。 */
void app_document_local_request(unsigned id,const char *request,bool analysis) {
  if (app_document_busy() || screen_guard_active() || power_waiting() ||
      window_focus()!=app_view_owner() || !window_content_visible(app_view_owner()) ||
      !*request || strlen(request)>256*1024) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  ds->doc.request=id;
  if (take_input(request)) begin(analysis ? ANALYSIS_REQUEST : PROMPT_REQUEST);
}

void app_document_regex_request(unsigned id,const char *request) {
  if (app_document_busy() || screen_guard_active() || power_waiting() || strlen(request)>256*1024) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  ds->doc.request=id;
  if (take_input(request)) begin(REGEX_TOOL);
}

static void calendar_chosen(const char *path,void *unused) {
  (void)unused;
  if (ds->doc.operation != PICK_CALENDAR_SAVE && ds->doc.operation != PICK_CALENDAR_OPEN) return;
  if (screen_guard_active() || power_waiting() || path[0] != '/' ||
      strnlen(path,sizeof ds->doc.target) >= sizeof ds->doc.target) {
    reply("E\tunavailable");
    return;
  }
  const char *dot = strrchr(path,'.');
  if (!dot || strcasecmp(dot,".ics")) {
    reply("{\"error\":\"extension\"}");
    return;
  }
  strcpy(ds->doc.target,path);
  begin(ds->doc.operation == PICK_CALENDAR_OPEN ? CALENDAR_OPEN : CALENDAR_SAVE);
}

void app_document_daily_request(unsigned id,const char *request,enum DailyPage page) {
  size_t limit = page == DAILY_CALENDAR && *request == '{' ? 160*1024 : 4096;
  if (app_document_busy() || screen_guard_active() || power_waiting() || strlen(request)>limit) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  ds->doc.request=id;
  if (page == DAILY_CALENDAR && !strcmp(request,"ics-open")) {
    ds->doc.operation = PICK_CALENDAR_OPEN;
    file_picker_open(content_window((unsigned)(ds-documents)),".","ics",calendar_chosen,NULL);
  } else if (page == DAILY_CALENDAR && !strncmp(request,"ics\n",4)) {
    if (!take_input(request+4)) return;
    ds->doc.operation = PICK_CALENDAR_SAVE;
    file_picker_save(content_window((unsigned)(ds-documents)),".","Calendar.ics",T_picker_save_document,calendar_chosen,NULL);
  } else if (take_input(request)) {
    switch (page) {
    case DAILY_CALENDAR: begin(CALENDAR); break;
    case DAILY_WEATHER: begin(WEATHER); break;
    case DAILY_MATTER: begin(MATTER); break;
    case DAILY_DAYBOOK: begin(DAYBOOK); break;
    case DAILY_SHOPPING: begin(SHOPPING); break;
    case DAILY_PACKING: begin(PACKING); break;
    case DAILY_OCCASIONS: begin(OCCASIONS); break;
    case DAILY_HABITS: begin(HABITS); break;
    case DAILY_LENDING: begin(LENDING); break;
    case DAILY_INVENTORY: begin(INVENTORY); break;
    case DAILY_TASKS: begin(TASKS); break;
    case DAILY_CONTACTS: begin(CONTACTS); break;
    default: reply("E\tinvalid"); break;
    }
  }
}

void app_document_spatial_request(unsigned id,const char *request) {
  if (!strcmp(request,"progress")) {
    webview_editor_reply(id,ds->spatial_live ? "{\"active\":true}" :
                         ds->spatial_ok ? "{\"ok\":true}" : "E\tio");
    return;
  }
  if (!strcmp(request,"stop")) {
    if (ds->doc.operation == SPATIAL && ds->doc.worker > 0) {
      if (ds->doc.spatial_stop) {
        webview_editor_reply(id,"E\tunavailable");
        return;
      }
      ds->doc.spatial_stop = id;
      kill(ds->doc.worker,SIGTERM);
      close_fd();
      return;
    }
    webview_editor_reply(id,"{\"ok\":true}");
    return;
  }
  if (app_document_busy() || ds->doc.retiring > 0 || screen_guard_active() ||
      power_waiting() || strlen(request)>512) {
    webview_editor_reply(id,"E\tunavailable");
    return;
  }
  ds->doc.request = id;
  if (take_input(request)) begin(SPATIAL);
}
static void mail_attachments_chosen(const char *directory,const char *const *names,size_t count,void *unused) {
  (void)unused;
  if (ds->doc.operation != PICK_MAIL_ATTACH) return;
  if (!*ds->mail_phrase || screen_guard_active() || power_waiting() || directory[0] != '/' ||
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
  explicit_bzero(&ds->mail_files,sizeof ds->mail_files);
  for (size_t i=0; i<count; ++i)
    snprintf(ds->mail_files.paths[i],PATH_MAX,"%s/%s",directory,names[i]);
  ds->mail_files.count = count;
  reply(response);
}
static void mail_save_chosen(const char *path,void *unused) {
  (void)unused;
  if (ds->doc.operation != PICK_MAIL_SAVE) return;
  if (!*ds->mail_phrase || screen_guard_active() || power_waiting() || path[0] != '/' ||
      strnlen(path,sizeof ds->doc.target) >= sizeof ds->doc.target) {
    reply("E\tunavailable");
    return;
  }
  strcpy(ds->doc.target,path);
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
  if (*ds->mail_phrase && !strcmp(request,"mail-forget")) {
    explicit_bzero(&ds->mail_files,sizeof ds->mail_files);
    webview_editor_reply(id,"{\"ok\":true,\"value\":true}");
    return;
  }
  if (*ds->mail_phrase && !strcmp(request,"mail-attach")) {
    ds->doc.request = id;
    ds->doc.operation = PICK_MAIL_ATTACH;
    file_picker_open_many(content_window((unsigned)(ds-documents)),".","*",MAIL_ATTACHMENTS,mail_attachments_chosen,NULL);
    return;
  }
  const char *command;
  char suggestion[NAME_MAX+1] = "";
  enum Operation operation = MAIL;
  if (!strncmp(request,"mail-unlock\n",12)) {
    const char *phrase = request+12;
    size_t length = strlen(phrase);
    if (!length || length >= sizeof ds->mail_phrase || strpbrk(phrase,"\r\n")) {
      webview_editor_reply(id,"E\tlocked");
      return;
    }
    clear_mail();
    memcpy(ds->mail_phrase,phrase,length);
    command = "{\"op\":\"unlock\"}";
  } else if (*ds->mail_phrase && !strncmp(request,"mail\n",5)) command = request+5;
  else if (*ds->mail_phrase && !strncmp(request,"mail-send\n",10)) {
    operation = MAIL_SEND;
    command = request+10;
  } else if (*ds->mail_phrase && !strncmp(request,"mail-save\n",10)) {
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
  ds->doc.request = id;
  int length = asprintf(&ds->doc.input,"%s\n%s",ds->mail_phrase,command);
  if (length < 0) {
    ds->doc.input = NULL;
    reply("E\tio");
    return;
  }
  ds->doc.length = (size_t)length;
  if (operation == PICK_MAIL_SAVE) {
    ds->doc.operation = operation;
    file_picker_save(content_window((unsigned)(ds-documents)),".",suggestion,T_picker_save_attachment,mail_save_chosen,NULL);
  } else begin(operation);
}
static bool valid_version(const char *value) {
  return value && *value && strlen(value) < sizeof ds->doc.version &&
         value[strspn(value,"0123456789abcdef:")] == 0;
}
#include "app-archive.h"
static void result(void) {
  if (ds->doc.operation>=ARCHIVE_OPEN) {
    if (ds->doc.operation==ARCHIVE_EDIT) files_text_created(ds->doc.path);
    if (ds->doc.operation==ARCHIVE_OPEN) strcpy(ds->doc.path,ds->doc.target);
    if (ds->doc.operation==ARCHIVE_PACK || ds->doc.operation==ARCHIVE_EXTRACT) {
      if (ds->doc.received && ds->doc.output[ds->doc.received-1]=='\n')
        ds->doc.output[ds->doc.received-1]=0;
      if (!archive_path(ds->doc.output)) { reply("E\tio"); return; }
      files_text_created(ds->doc.output);
    }
    reply(ds->doc.output);
    return;
  }
  if (ds->doc.operation == SHEET_PDF) {
    if (strncmp(ds->doc.output,"{\"error\":",9) && strstr(ds->doc.output,"\"exported\":true")) files_text_created(ds->doc.target);
    reply(ds->doc.output);
    return;
  }
  if (ds->doc.operation == SHEET_UPDATE) {
    if (strncmp(ds->doc.output,"{\"error\":",9) && strstr(ds->doc.output,"\"saved\":true")) files_text_saved(ds->doc.path);
    reply(ds->doc.output);
    return;
  }
  if (ds->doc.operation == SHEET_OPEN || ds->doc.operation == SHEET_NEW || ds->doc.operation == SHEET_SAVE) {
    if (strncmp(ds->doc.output,"{\"error\":",9) == 0) { reply(ds->doc.output); return; }
    if (ds->doc.operation == SHEET_NEW) {
      forget_file();
      ds->doc.office_kind = ds->doc.next_kind;
    } else {
      strcpy(ds->doc.path,ds->doc.target);
      const char *ext = strrchr(ds->doc.path,'.');
      if (ds->doc.office) ds->doc.office_kind = ext && !strcasecmp(ext,".pptx") ? 'p' : 'd';
    }
    if (ds->doc.operation == SHEET_SAVE) files_text_created(ds->doc.path);
    reply(ds->doc.output);
    return;
  }
  if (ds->doc.operation == READ_IMAGE || ds->doc.operation == SAVE_IMAGE ||
      ds->doc.operation == IMPORT_BITMAP || ds->doc.operation >= MAIL) {
    if (ds->doc.operation >= MAIL && ds->doc.operation <= MAIL_SAVE && strstr(ds->doc.output,"\"code\":\"locked\""))
      clear_mail();
    if (ds->doc.operation == LOG_FILE) strcpy(ds->doc.path,ds->doc.target);
    if (ds->doc.operation == LOG_SYSTEM) forget_file();
    if (ds->doc.operation == CALENDAR_SAVE && strstr(ds->doc.output,"\"saved\":true"))
      files_text_created(ds->doc.target);
    if (ds->doc.operation == MAIL_SEND && strstr(ds->doc.output,"\"sent\":true"))
      explicit_bzero(&ds->mail_files,sizeof ds->mail_files);
    reply(ds->doc.output);
    return;
  }
  char *body = ds->doc.output, *header = strsep(&body,"\n");
  if (!strncmp(header,"E\t",2) && strspn(header+2,"abcdefghijklmnopqrstuvwxyz_") == strlen(header+2)) {
    reply(header);
    return;
  }
  char *message = NULL;
  if (ds->doc.operation == MARKDOWN && !strcmp(header,"M") && body)
    asprintf(&message,"M\n%s",body);
  else if ((ds->doc.operation == READ_TEXT || ds->doc.operation == READ_QUERY || ds->doc.operation == READ_TABLE) && !strncmp(header,"T\t",2)) {
    char *fields = header+2, *version = strsep(&fields,"\t");
    char *hex = strsep(&body,"\n"), *name = strsep(&body,"\n");
    char resolved[PATH_MAX];
    if (valid_version(version) && fields && *fields >= '0' && *fields <= '3' && !fields[1] &&
        hex && name && strlen(name) < sizeof ds->doc.name && body &&
        file_wire_decode_path(hex,resolved,sizeof resolved) && resolved[0] == '/' &&
        asprintf(&message,"D\t%s\n%s",name,body) >= 0) {
      /* 匯入查詢設定只讀取參數，保留目前表格的來源與版本。 */
      if (ds->doc.operation != READ_QUERY) {
        strcpy(ds->doc.path,resolved);
        strcpy(ds->doc.name,name);
        strcpy(ds->doc.version,version);
        ds->doc.format = *fields;
      }
    }
  } else if (ds->doc.operation == COPY_TABLE && (*header == 'S' || *header == 'U') &&
             header[1] == '\t' && valid_version(header+2) && body && *body) {
    /* 匯出副本不改變目前開啟的來源與版本。 */
    files_text_created(ds->doc.target);
    asprintf(&message,"%c\t%s",*header,body);
  } else if ((ds->doc.operation == WRITE_TEXT || ds->doc.operation == COPY_TEXT) &&
             (*header == 'S' || *header == 'U') && header[1] == '\t' && valid_version(header+2)) {
    char *name = ds->doc.operation == COPY_TEXT ? strsep(&body,"\n") : ds->doc.name;
    if (name && *name && strlen(name) < sizeof ds->doc.name && asprintf(&message,"%c\t%s",*header,name) >= 0) {
      if (ds->doc.operation == COPY_TEXT) {
        strcpy(ds->doc.path,ds->doc.target);
        strcpy(ds->doc.name,name);
        files_text_created(ds->doc.path);
      }
      strcpy(ds->doc.version,header+2);
      files_text_saved(ds->doc.path);
    }
  }
  reply(message ? message : "E\tio");
  if (message) explicit_bzero(message,strlen(message));
  free(message);
}
static void receive(void) {
  char chunk[16384];
  for (int i = 0; i < 8; ++i) {
    ssize_t n = read(ds->doc.fd,chunk,sizeof chunk);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (n <= 0) { ds->doc.eof = n == 0; close_fd(); return; }
    size_t needed = ds->doc.received+(size_t)n+1;
    size_t limit = ds->doc.operation == EXPORT_BITMAP ? CLIPBOARD_BITMAP_LIMIT+1 : WEB_EDITOR_REPLY_LIMIT-64;
    if (needed > limit) { close_fd(); kill(ds->doc.worker,SIGTERM); return; }
    if (needed > ds->doc.capacity) {
      size_t capacity = (needed+16383)&~(size_t)16383;
      if (capacity > limit) capacity = limit;
      char *next = realloc(ds->doc.output,capacity);
      if (!next) { close_fd(); kill(ds->doc.worker,SIGTERM); return; }
      ds->doc.output = next;
      ds->doc.capacity = capacity;
    }
    memcpy(ds->doc.output+ds->doc.received,chunk,(size_t)n);
    ds->doc.received += (size_t)n;
    if (ds->doc.operation == SPATIAL && ds->doc.request && ds->doc.received >= 10 &&
        !memcmp(ds->doc.output,"AOS-AUDIO ",10)) {
      char *line = memchr(ds->doc.output,'\n',ds->doc.received);
      if (!line) continue;
      *line = 0;
      ds->spatial_live = true;
      ds->spatial_ok = false;
      webview_editor_reply(ds->doc.request,ds->doc.output+10);
      ds->doc.request = 0;
      size_t used = (size_t)(line+1-ds->doc.output);
      ds->doc.received -= used;
      memmove(ds->doc.output,line+1,ds->doc.received);
    }
  }
}
void app_document_poll(void) {
  bool guarded = screen_guard_active() || power_waiting();
  uart_poll(&ds->uart,guarded);
  if (guarded) {
    ds->mirror_revision = 0;
    clear_mail();
    clear_image_input();
  }
  if (ds->doc.retiring > 0) {
    pid_t waited = waitpid(ds->doc.retiring,NULL,WNOHANG);
    if (waited > 0 || (waited < 0 && errno == ECHILD)) ds->doc.retiring = 0;
  }
  if ((ds->doc.operation == PICK_STORAGE || ds->doc.operation == PICK_LOG ||
       ds->doc.operation == PICK_ARCHIVE || ds->doc.operation == PICK_PACK || ds->doc.operation == PICK_EXTRACT || ds->doc.operation == PICK_REA || ds->doc.operation == PICK_OPEN || ds->doc.operation == PICK_QUERY || ds->doc.operation == PICK_TABLE || ds->doc.operation == PICK_TABLE_COPY || ds->doc.operation == PICK_COPY || ds->doc.operation == PICK_IMAGE ||
       ds->doc.operation == PICK_IMAGE_SAVE || ds->doc.operation == PICK_MAIL_ATTACH ||
       ds->doc.operation == PICK_MAIL_SAVE || ds->doc.operation == PICK_CALENDAR_SAVE || ds->doc.operation == PICK_CALENDAR_OPEN || ds->doc.operation == PICK_SHEET ||
       ds->doc.operation == PICK_SHEET_COPY || ds->doc.operation == PICK_SHEET_PDF) && !file_picker_belongs_to(content_window((unsigned)(ds-documents)))) {
    reply("C");
    return;
  }
  if (ds->mirror_revision && ds->doc.operation == IDLE && !ds->doc.retiring) {
    size_t length;
    const char *encoded = clipboard_image(&length);
    if (encoded && ds->mirror_revision == clipboard_files.revision) {
      ds->doc.input = strdup(encoded);
      if (ds->doc.input) {
        ds->doc.clipboard_revision = ds->mirror_revision;
        ds->doc.length = length;
        begin(EXPORT_BITMAP);
      }
    }
    ds->mirror_revision = 0;
  }
  if (ds->doc.worker <= 0) return;
  bool foreground_read=ds->doc.operation==LOG_FILE || ds->doc.operation==LOG_SYSTEM ||
                       ds->doc.operation==FRAME_TRANSFER || ds->doc.operation==PROMPT_REQUEST ||
                       ds->doc.operation==ANALYSIS_REQUEST || ds->doc.operation==STORAGE_LIST;
  if ((foreground_read && (guarded || hal.millis()>=ds->doc.deadline ||
                    window_focus()!=app_view_owner() || !window_content_visible(app_view_owner()))) ||
      ((ds->doc.operation == WEATHER || ds->doc.operation == MATTER || ds->doc.operation == DAYBOOK || ds->doc.operation == OCCASIONS || ds->doc.operation == SHOPPING || ds->doc.operation == PACKING || ds->doc.operation == HABITS || ds->doc.operation == LENDING || ds->doc.operation == INVENTORY || ds->doc.operation == TASKS || ds->doc.operation == CONTACTS || ds->doc.operation == REA_HEX || ds->doc.operation == REA_FILE || ds->doc.operation == REGEX_TOOL || ds->doc.operation == CALENDAR || ds->doc.operation == CALENDAR_SAVE || ds->doc.operation == CALENDAR_OPEN || ds->doc.operation == SPATIAL) &&
       (guarded || hal.millis() >= ds->doc.deadline)) ||
      (ds->doc.operation >= SHEET_OPEN && (guarded || hal.millis() >= ds->doc.deadline)) ||
      (ds->doc.operation >= MAIL && ds->doc.operation <= MAIL_SAVE && (!*ds->mail_phrase || hal.millis() >= ds->doc.deadline)) ||
      (guarded && (ds->doc.operation == READ_IMAGE || ds->doc.operation == IMPORT_BITMAP ||
                   ds->doc.operation == EXPORT_BITMAP))) {
    kill(ds->doc.worker,SIGTERM);
    ds->doc.retiring = ds->doc.worker;
    ds->doc.worker = 0;
    reply(ds->doc.operation == MAIL_SEND && !guarded ? "E\tdelivery_unknown" : "E\tunavailable");
    return;
  }
  if (ds->doc.fd >= 0 && ds->doc.sent < ds->doc.length) {
    size_t pending = ds->doc.length-ds->doc.sent;
    ssize_t n = send(ds->doc.fd,ds->doc.input+ds->doc.sent,pending,MSG_NOSIGNAL);
    if (n > 0) ds->doc.sent += (size_t)n;
    if (n < 0 && errno != EAGAIN && errno != EINTR) ds->doc.sent = ds->doc.length;
    if (ds->doc.sent == ds->doc.length) shutdown(ds->doc.fd,SHUT_WR);
  }
  if (ds->doc.fd >= 0) receive();
  if (ds->doc.fd >= 0) return;
  int status;
  pid_t waited = waitpid(ds->doc.worker,&status,WNOHANG);
  if (!waited || (waited < 0 && errno == EINTR)) return;
  ds->doc.worker = 0;
  bool completed = waited > 0 && WIFEXITED(status) && !WEXITSTATUS(status) && ds->doc.eof;
  if (ds->doc.operation == EXPORT_BITMAP) {
    if (completed && ds->doc.received > 40 && !memcmp(ds->doc.output,"\x28\0\0\0",4) &&
        clipboard_offer_bitmap(ds->doc.output,ds->doc.received,ds->doc.clipboard_revision))
      ds->doc.output = NULL;
    reply("OK");
  } else if (completed && ds->doc.received && !memchr(ds->doc.output,0,ds->doc.received)) {
    ds->doc.output[ds->doc.received] = 0;
    result();
  } else reply("E\tio");
}
