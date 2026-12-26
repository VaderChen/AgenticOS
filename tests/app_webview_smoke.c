/* 以正式視窗與收包程式測試縮放、停止回應及重新開啟，繪圖輸出以計數器觀察。 */
#undef NDEBUG
#include "../linux/webview/client.c"
const char local_chat_html[]="",local_chat_script[]="";
#include "../linux/apps/app-view.c"
#include <assert.h>
#include <poll.h>

static struct Window content;
static unsigned images, errors, waiting_indicators, closed, invalidations;
static bool visible = true;
static enum WinId focused = WIN_CONTENT;
static bool accept_layer_refresh, indexed_layer;
static unsigned layer_refreshes;
static bool gpu_pending, gpu_online, scene_fails;
static unsigned scene_renders;
static unsigned game_requests;
static unsigned table_launches, table_requests;
static unsigned document_requests, document_launches, native_documents;
static unsigned spreadsheet_requests, spreadsheet_launches, office_requests, office_launches, slide_launches;
static unsigned office_home_launches, office_presets;
static FilePickerChoice office_choice;
static void *office_choice_context;
static unsigned image_requests, mail_requests, image_launches, native_images, mail_launches;
static unsigned mailbox_launches;
static unsigned mailed_serial;
static bool locked_screen;
static char opened_document[PATH_MAX];
static char opened_spreadsheet[PATH_MAX];
static char opened_office[PATH_MAX];
static char opened_image[PATH_MAX];
static const uint32_t triangle_frame[16] = {0x12345678};
static const char unavailable[] = "web_unavailable";
static const char graphics_unavailable[] = "graphics_unavailable";
static const uint32_t *shown;
static uint64_t timestamp = 1000;
static uint64_t now(void) { return timestamp; }
const Hardware hal = {.millis = now};
uint64_t memory_pages(bool available) { (void)available; return 0; }
void desktop_invalidate(void) { invalidations++; }
void wallpaper_video_yield_dma(bool webview) { (void)webview; }
bool app_document_archive_drop(unsigned slot,const char *const *paths,size_t count,bool commit) {
  (void)slot;(void)paths;(void)count;(void)commit;
  assert(!"非壓縮檔測試不可新增檔案");
  return false;
}
void app_document_bind(unsigned slot) { (void)slot; }
void set_status(const char *id) { (void)id; }
void app_document_poll(void) {}
void app_document_reset(void) {}
static bool document_busy;
bool app_document_busy(void) { return document_busy; }
bool file_picker_belongs_to(enum WinId owner) { assert(owner == WIN_CONTENT); return office_choice != NULL; }
void file_picker_open(enum WinId owner,const char *directory,const char *extensions,FilePickerChoice choice,void *context) {
  assert(owner == WIN_CONTENT && !strcmp(directory,".") && !strcmp(extensions,"docx,xlsx,pptx"));
  assert(!office_choice && choice);
  office_choice = choice;
  office_choice_context = context;
}
static int regex_requests,calendar_copies,rea_requests;
static int archive_requests,archive_launches;
bool files_open_preview(const char *path) { (void)path; assert(false); return false; }
void app_document_archive_request(unsigned id,const char *request,const char *path) {
  assert(!strcmp(request,"selected") && path && !strcmp(path,"/example.zip"));
  archive_requests++;
  webview_editor_reply(id,"{}");
}
static int uart_requests;
void app_document_uart_request(unsigned id,const char *request) {
  assert(!strcmp(request,"{}"));
  uart_requests++;
  webview_editor_reply(id,"{}");
}
void app_document_rea_request(unsigned id,const char *request) {
  assert(!strcmp(request,"hex\n{}"));
  rea_requests++;
  webview_editor_reply(id,"{}");
}
static unsigned prompt_reads,analysis_reads,storage_reads,analysis_exports,report_imports;
void app_document_storage_request(unsigned id) {
  storage_reads++;
  webview_editor_reply(id,"{}");
}
void app_document_local_request(unsigned id,const char *request,bool analysis) {
  assert(!strcmp(request,"{}"));
  if (analysis) analysis_reads++; else prompt_reads++;
  webview_editor_reply(id,"{}");
}
static unsigned transfer_reads;
void app_document_frame_request(unsigned id) {
  transfer_reads++;
  webview_editor_reply(id,"{}");
}
static unsigned log_reads;
void app_document_log_request(unsigned id,const char *request) {
  assert(!strcmp(request,"log-system") || !strcmp(request,"log-open") || !strcmp(request,"log-refresh"));
  log_reads++;
  webview_editor_reply(id,"{}");
}
void app_document_regex_request(unsigned id,const char *request) {
  assert(!strcmp(request,"{}"));
  regex_requests++;
  webview_editor_reply(id,"{}");
}
static unsigned shopping_reads,shopping_copies;
static unsigned packing_reads,packing_copies;
static unsigned occasion_reads,occasion_copies,occasion_opens;
static unsigned habit_reads,habit_copies,habit_opens;
static unsigned daybook_reads,daybook_copies,daybook_opens,matter_reads;
static unsigned contact_reads,contact_copies,task_reads,task_copies,stock_reads,stock_copies,lending_reads,lending_copies;
void app_document_daily_request(unsigned id,const char *request,enum DailyPage page) {
  if(page==DAILY_MATTER){
    assert(id==7 && !strcmp(request,"{\"action\":\"list\"}"));
    ++matter_reads;
    webview_editor_reply(id,"{}");
    return;
  }
  if(page==DAILY_DAYBOOK){
    assert(id==7 && !strcmp(request,"{\"op\":\"daybook_query\"}"));
    ++daybook_reads;
    webview_editor_reply(id,"{}");
    return;
  }
  if(page==DAILY_SHOPPING){
    assert(id==7 && !strcmp(request,"{\"op\":\"shopping_query\"}"));
    ++shopping_reads;
    webview_editor_reply(id,"{}");
    return;
  }
  if(page==DAILY_PACKING){
    assert(id==7 && !strcmp(request,"{\"op\":\"packing_query\"}"));
    ++packing_reads;
    webview_editor_reply(id,"{}");
    return;
  }
  if(page==DAILY_OCCASIONS){
    assert(id==7 && !strcmp(request,"{\"op\":\"occasion_query\"}"));
    ++occasion_reads;
    webview_editor_reply(id,"{}");
    return;
  }
  if(page==DAILY_HABITS){
    assert(id==7 && !strcmp(request,"{\"op\":\"habit_query\"}"));
    ++habit_reads;
    webview_editor_reply(id,"{}");
    return;
  }
  if(page==DAILY_LENDING){
    assert(id==7 && !strcmp(request,"{\"op\":\"lending_query\"}"));
    ++lending_reads;
    webview_editor_reply(id,"{}");
    return;
  }
  if(page==DAILY_INVENTORY){
    assert(id==7 && !strcmp(request,"{\"op\":\"inventory_query\"}"));
    ++stock_reads;
    webview_editor_reply(id,"{}");
    return;
  }
  if(page==DAILY_TASKS){
    assert(id==7 && !strcmp(request,"{\"op\":\"task_query\"}"));
    task_reads++;
    webview_editor_reply(id,"{}");
    return;
  }
  assert(id==7 && page==DAILY_CONTACTS && !strcmp(request,"{\"op\":\"contacts_query\"}"));
  ++contact_reads;
  webview_editor_reply(id,"{}");
}
bool linux_host_fullscreen_supported(void) { return false; }
bool window_resizing(enum WinId id) { (void)id; return false; }
bool screen_guard_active(void) { return locked_screen; }
static bool shutting_down;
bool power_waiting(void) { return shutting_down; }
void app_document_request(unsigned id,const char *request) {
  if (av->active_editor == APP_EDITOR_ANALYSIS) {
    assert(id==17);
    if (!strcmp(request,"report-open")) ++report_imports;
    else { assert(!strcmp(request,"table-copy\ntsv\nA4\t24")); ++analysis_exports; }
    webview_editor_reply(id,"{}");
    return;
  }
  if (av->active_editor == APP_EDITOR_DAYBOOK) {
    assert(id==7 && !strcmp(request,"clip\nagenda"));
    ++daybook_copies;
    webview_editor_reply(id,"OK");
    return;
  }
  if (av->active_editor == APP_EDITOR_SHOPPING) {
    assert(id==7 && !strcmp(request,"clip\nshopping"));
    ++shopping_copies;
    webview_editor_reply(id,"OK");
    return;
  }
  if (av->active_editor == APP_EDITOR_PACKING) {
    assert(id==7 && !strcmp(request,"clip\npacking"));
    ++packing_copies;
    webview_editor_reply(id,"OK");
    return;
  }
  if (av->active_editor == APP_EDITOR_OCCASIONS) {
    assert(id==7 && !strcmp(request,"clip\noccasions"));
    ++occasion_copies;
    webview_editor_reply(id,"OK");
    return;
  }
  if (av->active_editor == APP_EDITOR_HABITS) {
    assert(id==7 && !strcmp(request,"clip\nhabits"));
    ++habit_copies;
    webview_editor_reply(id,"OK");
    return;
  }
  if (av->active_editor == APP_EDITOR_LENDING) {
    assert(id==7 && !strcmp(request,"clip\nloans"));
    ++lending_copies;
    webview_editor_reply(id,"OK");
    return;
  }
  if (av->active_editor == APP_EDITOR_INVENTORY) {
    assert(id==7 && !strcmp(request,"clip\nstock"));
    ++stock_copies;
    webview_editor_reply(id,"OK");
    return;
  }
  if (av->active_editor == APP_EDITOR_TASKS) {
    assert(id==7 && !strcmp(request,"clip\nlist"));
    task_copies++;
    webview_editor_reply(id,"OK");
    return;
  }
  if (av->active_editor == APP_EDITOR_CONTACTS) {
    assert(id==7 && !strcmp(request,"clip\nphone"));
    ++contact_copies;
    webview_editor_reply(id,"OK");
    return;
  }
  if (av->active_editor == APP_EDITOR_CALENDAR) {
    assert(id==7 && !strcmp(request,"clip\nmeeting"));
    ++calendar_copies;
    webview_editor_reply(id,"OK");
    return;
  }
  if (av->active_editor == APP_EDITOR_TABLE) {
    assert(id == 7 && (!strcmp(request,"table-open") || !strcmp(request,"table-copy\ncsv\na,b")));
    table_requests++;
    webview_editor_reply(id,"C");
    return;
  }
  assert(id == 7 && !strcmp(request,"open"));
  document_requests++;
  webview_editor_reply(id,"D\tExample.md\n# Markdown");
}
void app_document_image_request(unsigned id,const char *request) {
  assert(id == 7 && !strcmp(request,"image-open"));
  ++image_requests;
  webview_editor_reply(id,"C");
}
void app_document_mail_request(unsigned id,const char *request) {
  assert(id == 7 && !strcmp(request,"mail-lock"));
  ++mail_requests;
  webview_editor_reply(id,"{\"ok\":true}");
}
void app_document_spatial_request(unsigned id,const char *request) {
  (void)id; (void)request;
  assert(false);
}
void app_document_spreadsheet_request(unsigned id,const char *request) {
  assert(id == 7 && !strcmp(request,"sheet-page\n{}"));
  ++spreadsheet_requests;
  webview_editor_reply(id,"{}");
}
void app_document_spreadsheet_open_path(unsigned id,const char *path) {
  assert(id == 7);
  snprintf(opened_spreadsheet,sizeof opened_spreadsheet,"%s",path);
  webview_editor_reply(id,"{}");
}
void app_document_office_request(unsigned id,const char *request) {
  assert(id == 7);
  if (!strcmp(request,"new-pptx")) ++office_presets;
  else { assert(!strcmp(request,"page\n{\"part\":2}")); ++office_requests; }
  webview_editor_reply(id,"{}");
}
void app_document_office_open_path(unsigned id,const char *path) {
  assert(id == 7);
  snprintf(opened_office,sizeof opened_office,"%s",path);
  webview_editor_reply(id,"{}");
}
void app_document_open_path(unsigned id,const char *path,enum DocumentKind kind) {
  assert(id == 7);
  assert((kind == DOCUMENT_TABLE) == (av->active_editor == APP_EDITOR_TABLE));
  if (kind == DOCUMENT_IMAGE) {
    snprintf(opened_image,sizeof opened_image,"%s",path);
    webview_editor_reply(id,"D\tExample.png\npng");
  } else {
    snprintf(opened_document,sizeof opened_document,"%s",path);
    webview_editor_reply(id,"D\tExample.md\n# Markdown");
  }
}
bool text_editor_open(const char *path) {
  assert(!strcmp(path,"/fallback.md"));
  native_documents++;
  return true;
}
void files_open_image(const char *path) {
  assert(!strcmp(path,"/fallback.png"));
  ++native_images;
}
void send_frame(char kind, const char *text) {
  if (kind == APP_DOCUMENT_FRAME) {
    if (!strcmp(text,"archive-open")) ++archive_launches;
    else if (!strcmp(text,"paint-open")) ++image_launches;
    else if (!strcmp(text,"table-open")) ++table_launches;
    else if (!strcmp(text,"spreadsheet-open")) ++spreadsheet_launches;
    else if (!strcmp(text,"office-open")) ++office_launches;
    else if (!strcmp(text,"slides-open")) ++slide_launches;
    else if (!strcmp(text,"daily-occasions")) ++occasion_opens;
    else if (!strcmp(text,"daily-habits")) ++habit_opens;
    else if (!strcmp(text,"daily-tasks")) ++daybook_opens;
    else if (!strcmp(text,"office-home")) ++office_home_launches;
    else if (!strcmp(text,"mail-settings")) ++mail_launches;
    else if (!strcmp(text,"mail-open")) ++mailbox_launches;
    else if (!strncmp(text,"mailto\t",7)) {
      int consumed = 0;
      assert(sscanf(text+7,"%u\t%n",&mailed_serial,&consumed)==1 && consumed>0);
      assert(!strcmp(text+7+consumed,"mailto:test+tag@example.test?subject=Draft"));
    }
    else {
      assert(!strcmp(text,"open"));
      ++document_launches;
    }
    return;
  }
  assert(kind == APP_GAME_FRAME && !strcmp(text,"1|000|2"));
  game_requests++;
}
unsigned desktop_locale(void) { return 0; }
enum WinId window_focus(void) { return focused; }
void window_open(enum WinId id) { assert(id == WIN_CONTENT); }
void window_open_content(const char *id) { (void)id; window_open(WIN_CONTENT); }
const struct Window *window_get(enum WinId id) { assert(id == WIN_CONTENT); return &content; }
bool window_content_visible(enum WinId id) { assert(id == WIN_CONTENT); return visible; }
void window_close(enum WinId id) { assert(id == WIN_CONTENT); closed++; app_view_close(); }
const char *tr(unsigned id) {
  if (id == T_proc_signal_warning) return "Force quitting may discard unsaved work.";
  if (id == T_web_unavailable) return unavailable;
  if (id == T_graphics_unavailable) return graphics_unavailable;
  return "";
}
static unsigned close_captions;
enum ThemePreset theme_drawing(void) { return 0; }
struct ThemeDrawing theme_drawing_spec(enum ThemePreset preset) {
  (void)preset;
  return (struct ThemeDrawing){.radius=6};
}
void rounded(int x,int y,int w,int h,int radius,unsigned color) {
  (void)radius; (void)color;
  assert(av->close_dialog && x>=0 && y>=0 && w>0 && h>0);
}
int text_width_pixels(const char *s,int pixels) { return strlen(s)*pixels/2; }
unsigned next_unicode(const char **s) { return (unsigned char)*(*s)++; }
int rich_advance(unsigned cp,int size) { (void)cp; return size/2; }
void row_label_pixels(int x,int y,int w,int h,const char *s,uint32_t color,int pixels,bool center) {
  (void)s; (void)color;
  assert(av->close_dialog && center && pixels>=12 && x>=0 && y>=0 && w>0 && h>0);
  ++close_captions;
}
void rect(int x, int y, int w, int h, uint32_t color) {
  if (av->close_dialog && color==PANEL_RIM) return;
  assert(x == 0 && y == 0 && w > 0 && h > 0 && color == BG);
}
void label(int x, int y, const char *s, uint32_t color, int scale, int right) {
  (void)x; (void)y; (void)color; (void)scale; (void)right;
  assert(s == unavailable || s == graphics_unavailable);
  errors++;
}
void window_draw_loading(enum WinId id, const char *stage, uint64_t started, int w) {
  (void)stage; (void)started; (void)w;
  assert(id == WIN_CONTENT);
  waiting_indicators++;
}
void linux_image_blit(int x, int y, int w, int h, const uint32_t *p, unsigned stride, bool rgba, bool retain) {
  (void)x; (void)y; (void)w; (void)h; (void)stride;
  if (rgba) assert(w == 4 && h == 4 && stride == 4 && p[0] == triangle_frame[0]);
  images++;
  shown = p;
  indexed_layer = retain && !rgba;
}
void linux_image_blit_scaled(int x,int y,int w,int h,const uint32_t *p,unsigned sw,unsigned sh) {
  assert(sw && sh);
  linux_image_blit(x,y,w,h,p,sw,false,true);
}
void linux_image_detach(const uint32_t *p) {
  if (p == shown) indexed_layer = false;
}
void linux_blit_rgb(int x, int y, int w, int h, const uint32_t *p, unsigned sw, unsigned sh) {
  (void)x; (void)y; (void)w; (void)h; (void)sw; (void)sh;
  images++;
  shown = p;
  indexed_layer = false;
}
bool linux_refresh_image_patches(const uint32_t *previous,const uint32_t *pixels,unsigned count,
                                 unsigned first,unsigned length,const struct LayerPatch *patches,unsigned n) {
  assert(!n || patches);
  if (!accept_layer_refresh || !indexed_layer || previous != shown)
    return false;
  assert(pixels && count == 16);
  assert(!length || (first < count && length <= count-first));
  shown = pixels;
  layer_refreshes++;
  return true;
}
bool graphics_starting(void) { return gpu_pending; }
bool graphics_supports_dma(void) { return false; }
bool graphics_dma_active(void) { return false; }
bool graphics_import_dma(const struct DmaFrame *frame,int fd) { (void)frame; (void)fd; return false; }
void graphics_release_dma(void) {}
bool linux_refresh_dma_layer(unsigned count) { (void)count; return false; }
bool linux_image_blit_dma(int x,int y,int w,int h,unsigned sw,unsigned sh) {
  (void)x; (void)y; (void)w; (void)h; (void)sw; (void)sh;
  assert(false);
  return false;
}
const char *graphics_device(void) { return gpu_online ? "測試 GPU" : NULL; }
const uint32_t *graphics_scene(unsigned w, unsigned h, const struct Vertex *v, unsigned n) {
  assert(gpu_online && !gpu_pending && w == 4 && h == 4 && n == 3 && v[0].color[0] == 0xff);
  scene_renders++;
  if (scene_fails) {
    scene_fails = gpu_online = false;
    return NULL;
  }
  return triangle_frame;
}

static void check_3d_startup(void) {
  unsigned frames = images, indicators = waiting_indicators, unavailable_before = errors;
  gpu_pending = true;
  app_view_message('v', "0 0 0 ff0000\n32767 0 0 00ff00\n0 32767 0 0000ff\n");
  app_view_draw(4, 4);
  assert(waiting_indicators == indicators + 1 && !scene_renders && images == frames);
  gpu_pending = false;
  scene_fails = gpu_online = true;
  app_view_draw(4, 4);
  assert(scene_renders == 1 && errors == unavailable_before + 1 && images == frames);
  gpu_online = true;
  app_view_draw(4, 4);
  app_view_draw(4, 4);
  assert(scene_renders == 2 && images == frames + 2);
  gpu_online = false;
  gpu_pending = true;
  app_view_draw(4, 4);
  assert(scene_renders == 2 && images == frames + 3 && waiting_indicators == indicators + 1);
  app_view_close();
}

static void deliver(int peer, const void *data, size_t bytes) {
  assert(write(peer, data, bytes) == (ssize_t)bytes);
  app_view_poll();
}
static struct WebPacket expect(int peer, unsigned type) {
  struct WebPacket packet;
  assert(recv(peer, &packet, sizeof packet, MSG_DONTWAIT) == sizeof packet && packet.type == type);
  char payload[256];
  assert(packet.bytes <= sizeof payload);
  if (packet.bytes)
    assert(recv(peer, payload, packet.bytes, MSG_DONTWAIT) == packet.bytes);
  return packet;
}
static void expect_quiet(int peer) {
  char data;
  assert(recv(peer, &data, 1, MSG_DONTWAIT) == -1 && errno == EAGAIN);
}
static int open_app(unsigned features) {
  int sockets[2];
  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
  wc->channel = sockets[0];
  content.w = 8;
  content.h = 44;
  app_view_message('b', "<button>OK</button>");
  struct WebPacket hello = {.type = WEB_READY, .x = features};
  deliver(sockets[1], &hello, sizeof hello);
  if (features & (WEB_EDITOR_SUPPORT | WEB_POINTER_HOVER_SUPPORT | WEB_SECONDARY_TAP_SUPPORT)) {
    struct WebPacket supported = expect(sockets[1], WEB_FEATURES);
    assert((supported.x & WEB_SECONDARY_TAP_SUPPORT) == (features & WEB_SECONDARY_TAP_SUPPORT));
  }
  expect(sockets[1], WEB_LANG);
  expect(sockets[1], WEB_SCRIPT);
  struct WebPacket load = expect(sockets[1], WEB_LOAD);
  assert(load.x == 4 && load.y == 4);
  return sockets[1];
}

static void check_editor(void) {
  assert(app_view_open_document("/fallback.md"));
  assert(document_launches == 1);
  app_view_message(APP_DOCUMENT_FRAME,"!");
  assert(native_documents == 1);
  assert(app_view_open_document("/first.md"));
  assert(document_launches == 2);
  app_view_message('o',"Document Editor");
  app_view_message(APP_DOCUMENT_FRAME,"+");
  int peer = open_app(WEB_DROP_TEXT_SUPPORT|WEB_KEY_CONTROL_SUPPORT|WEB_EDITOR_SUPPORT|WEB_EDITOR_OPEN_SUPPORT|WEB_POINTER_HOVER_SUPPORT);
  expect(peer,WEB_EDITOR_OPEN);
  assert(!app_view_open_document("/busy.md"));
  const struct WebPacket selected = {WEB_EDITOR_REQUEST,7,0,8};
  deliver(peer,&selected,sizeof selected);
  deliver(peer,"selected",8);
  assert(!strcmp(opened_document,"/first.md") && expect(peer,WEB_EDITOR_REPLY).x == 7);
  const uint32_t pixels[16] = {0};
  const struct WebPacket frame = {WEB_FRAME,4,4,sizeof pixels};
  deliver(peer,&frame,sizeof frame);
  deliver(peer,pixels,sizeof pixels);
  expect(peer,WEB_ACK);
  assert(app_view_share_text(WIN_CONTENT,1,2,"中文",false));
  expect_quiet(peer);
  assert(app_view_share_text(WIN_CONTENT,1,2,"中文",true));
  struct WebPacket drop=expect(peer,WEB_DROP_TEXT);
  assert(drop.x==1 && drop.y==2 && drop.bytes==strlen("中文"));
  app_view_hover(3,37,true);
  struct WebPacket hover = expect(peer,WEB_POINTER_HOVER);
  assert(hover.x==1 && hover.y==1);
  app_view_hover(3,37,true);
  expect_quiet(peer);
  app_view_hover(3,37,false);
  hover = expect(peer,WEB_POINTER_HOVER);
  assert(hover.x==UINT32_MAX && hover.y==UINT32_MAX);
  app_view_tap(1,1,4,4);
  expect(peer,WEB_EDITOR_POINTER_DOWN);
  assert(app_view_motion(3,2,4,4,true));
  expect(peer,WEB_EDITOR_POINTER_MOVE);
  assert(app_view_motion(4,2,4,4,false));
  assert(expect(peer,WEB_EDITOR_POINTER_UP).x == 3);
  app_view_scroll(3,2,4,4,1);
  expect(peer,WEB_EDITOR_WHEEL_DOWN);
  const struct WebPacket request = {WEB_EDITOR_REQUEST,7,0,4};
  deliver(peer,&request,sizeof request);
  deliver(peer,"open",2);
  assert(!document_requests);
  deliver(peer,"en",2);
  assert(document_requests == 1 && expect(peer,WEB_EDITOR_REPLY).x == 7);
  app_view_open_document("/cancelled.md");
  app_view_poll();
  expect(peer,WEB_EDITOR_OPEN);
  const struct WebPacket skipped = {WEB_EDITOR_REQUEST,7,0,13};
  deliver(peer,&skipped,sizeof skipped);
  deliver(peer,"skip-selected",13);
  assert(!strcmp(opened_document,"/first.md"));
  expect(peer,WEB_EDITOR_REPLY);
  deliver(peer,&selected,sizeof selected);
  deliver(peer,"selected",8);
  assert(!strcmp(opened_document,"/first.md"));
  expect(peer,WEB_EDITOR_REPLY);
  app_view_message('o',"Document Editor");
  app_view_message(APP_DOCUMENT_FRAME,"+");
  app_view_message('b',"<button>OK</button>");
  expect_quiet(peer);
  app_view_tap(1,2,4,4);
  expect(peer,WEB_EDITOR_POINTER_DOWN);
  document_busy = true;
  assert(!app_view_can_close());
  assert(expect(peer,WEB_EDITOR_POINTER_UP).y==2);
  app_view_poll();
  expect_quiet(peer);
  document_busy = false;
  focused = WIN_MEDIA;
  app_view_poll();
  expect_quiet(peer);
  focused = WIN_CONTENT;
  app_view_poll();
  assert(!app_view_motion(2,2,4,4,true));
  expect(peer,WEB_EDITOR_CHECK_CLOSE);
  assert(!app_view_can_close());
  expect_quiet(peer);
  timestamp += 3000;
  app_view_poll();
  expect_quiet(peer);
  assert(!av->close_dialog);
  assert(!app_view_can_close() && av->close_dialog && av->close_choice == CLOSE_CANCEL);
  app_view_draw(460,300);
  assert(close_captions == 5);
  app_view_draw(260,180);
  assert(close_captions == 11);
  app_view_scroll(1,1,4,4,1);
  app_view_hover(3,37,true);
  app_view_tap(0,0,460,300);
  expect_quiet(peer);
  assert(app_view_key(KEY_ENTER,true,false) && !av->close_dialog);
  assert(!app_view_can_close() && av->close_dialog);
  assert(app_view_key(KEY_TAB,true,false) && av->close_choice == CLOSE_RETRY);
  assert(app_view_key(KEY_ENTER,true,false) && !av->close_dialog);
  expect(peer,WEB_EDITOR_CHECK_CLOSE);
  unsigned previous = closed;
  focused = WIN_MEDIA;
  deliver(peer,&request,sizeof request);
  deliver(peer,"stay",4);
  expect(peer,WEB_EDITOR_REPLY);
  focused = WIN_CONTENT;
  app_view_poll();
  assert(closed == previous && !av->close_requested);
  expect_quiet(peer);
  assert(!app_view_can_close());
  expect(peer,WEB_EDITOR_CHECK_CLOSE);
  focused = WIN_MEDIA;
  const struct WebPacket accept = {WEB_EDITOR_REQUEST,7,0,5};
  deliver(peer,&accept,sizeof accept);
  deliver(peer,"close",5);
  assert(closed == previous + 1 && webview_descriptor() < 0);
  focused = WIN_CONTENT;
  close(peer);
}

static void check_stalled_editor(void) {
  app_view_message('o',"Document Editor");
  app_view_message(APP_DOCUMENT_FRAME,"+");
  int peer = open_app(WEB_EDITOR_SUPPORT);
  const uint32_t pixels[16] = {0};
  const struct WebPacket frame = {WEB_FRAME,4,4,sizeof pixels};
  deliver(peer,&frame,sizeof frame);
  deliver(peer,pixels,sizeof pixels);
  expect(peer,WEB_ACK);
  unsigned previous = closed;
  assert(!app_view_can_close());
  expect(peer,WEB_EDITOR_CHECK_CLOSE);
  timestamp += 3000;
  assert(!app_view_can_close() && av->close_dialog);
  struct ControlRect force = close_button(close_card(460,300),CLOSE_FORCE);
  document_busy = true;
  app_view_tap(force.x+1,force.y+1,460,300);
  assert(closed == previous && !av->close_dialog);
  document_busy = false;
  assert(!app_view_can_close() && av->close_dialog);
  app_view_tap(force.x+1,force.y+1,460,300);
  assert(closed == previous+1 && !av->close_dialog && webview_descriptor() < 0);
  close(peer);
}

static void check_image_editor(void) {
  assert(app_view_open_image("/fallback.png") && image_launches == 1);
  app_view_message(APP_DOCUMENT_FRAME,"!");
  assert(native_images == 1);
  assert(app_view_open_image("/first.png") && image_launches == 2);
  assert(!app_view_open_document("/wrong-editor.md"));
  app_view_message('o',"Paint");
  app_view_message(APP_DOCUMENT_FRAME,"paint");
  int peer = open_app(WEB_EDITOR_SUPPORT|WEB_EDITOR_OPEN_SUPPORT);
  expect(peer,WEB_EDITOR_OPEN);
  const struct WebPacket selected = {WEB_EDITOR_REQUEST,7,0,8};
  deliver(peer,&selected,sizeof selected);
  deliver(peer,"selected",8);
  assert(!strcmp(opened_image,"/first.png") && expect(peer,WEB_EDITOR_REPLY).x == 7);
  assert(app_view_open_image("/cancelled.png") && image_launches == 2);
  app_view_poll();
  expect(peer,WEB_EDITOR_OPEN);
  const struct WebPacket skipped = {WEB_EDITOR_REQUEST,7,0,13};
  deliver(peer,&skipped,sizeof skipped);
  deliver(peer,"skip-selected",13);
  expect(peer,WEB_EDITOR_REPLY);
  deliver(peer,&selected,sizeof selected);
  deliver(peer,"selected",8);
  expect(peer,WEB_EDITOR_REPLY);
  assert(!strcmp(opened_image,"/first.png"));
  assert(app_view_open_image("/second.png") && image_launches == 2);
  app_view_poll();
  expect(peer,WEB_EDITOR_OPEN);
  deliver(peer,&selected,sizeof selected);
  deliver(peer,"selected",8);
  expect(peer,WEB_EDITOR_REPLY);
  assert(!strcmp(opened_image,"/second.png"));
  app_view_close();
  close(peer);
}

static void check_spreadsheet_editor(void) {
  assert(app_view_open_spreadsheet("/first.xlsx") && spreadsheet_launches == 1);
  app_view_message('o',"Spreadsheet");
  app_view_message(APP_DOCUMENT_FRAME,"spreadsheet");
  int peer = open_app(WEB_EDITOR_SUPPORT|WEB_EDITOR_OPEN_SUPPORT|WEB_KEY_CONTROL_SUPPORT);
  expect(peer,WEB_EDITOR_OPEN);
  struct WebPacket editor = {WEB_EDITOR_REQUEST,7,0,8};
  deliver(peer,&editor,sizeof editor);
  deliver(peer,"selected",8);
  assert(!strcmp(opened_spreadsheet,"/first.xlsx"));
  expect(peer,WEB_EDITOR_REPLY);
  const char page[] = "sheet-page\n{}";
  editor.bytes = sizeof page-1;
  deliver(peer,&editor,sizeof editor);
  deliver(peer,page,editor.bytes);
  assert(spreadsheet_requests == 1 && expect(peer,WEB_EDITOR_REPLY).x == 7);
  assert(app_view_key(KEY_F2,true,false));
  assert(expect(peer,WEB_KEY_DOWN).y == 0xffbf);
  assert(app_view_key(KEY_F2,false,false));
  expect(peer,WEB_KEY_UP);
  assert(app_view_key(KEY_G,true,true));
  struct WebPacket go_to = expect(peer,WEB_KEY_DOWN);
  assert(go_to.y == 'g' && (go_to.x & WEB_KEY_CONTROL));
  assert(app_view_key(KEY_G,false,true));
  expect(peer,WEB_KEY_UP);
  const unsigned moves[][2] = {{KEY_LEFT,0xff51},{KEY_UP,0xff52},{KEY_RIGHT,0xff53},
                               {KEY_DOWN,0xff54},{KEY_HOME,0xff50},{KEY_END,0xff57}};
  for (unsigned i=0; i<sizeof moves/sizeof *moves; ++i) {
    assert(app_view_key(KEY_LEFT_SHIFT,true,true));
    assert(app_view_key(moves[i][0],true,true));
    struct WebPacket move = expect(peer,WEB_KEY_DOWN);
    assert(move.y == moves[i][1] && (move.x & WEB_KEY_CONTROL) && (move.x & WEB_KEY_SHIFT));
    assert(app_view_key(moves[i][0],false,true) && app_view_key(KEY_LEFT_SHIFT,false,true));
    expect(peer,WEB_KEY_UP);
  }
  assert(app_view_key(KEY_SPACE,true,true));
  struct WebPacket column_key = expect(peer,WEB_KEY_DOWN);
  assert(column_key.y == ' ' && (column_key.x & WEB_KEY_CONTROL));
  assert(app_view_key(KEY_SPACE,false,true));
  expect(peer,WEB_KEY_UP);
  assert(app_view_key(KEY_LEFT_SHIFT,true,false) && app_view_key(KEY_SPACE,true,false));
  struct WebPacket row_key = expect(peer,WEB_KEY_DOWN);
  assert(row_key.y == ' ' && (row_key.x & WEB_KEY_SHIFT));
  assert(app_view_key(KEY_SPACE,false,false) && app_view_key(KEY_LEFT_SHIFT,false,false));
  expect(peer,WEB_KEY_UP);
  assert(app_view_key(KEY_F3,true,false));
  struct WebPacket insert_name = expect(peer,WEB_KEY_DOWN);
  assert(insert_name.y == 0xffc0 && !(insert_name.x & WEB_KEY_CONTROL));
  assert(app_view_key(KEY_F3,false,false));
  expect(peer,WEB_KEY_UP);
  assert(app_view_key(KEY_F3,true,true));
  struct WebPacket manage_names = expect(peer,WEB_KEY_DOWN);
  assert(manage_names.y == 0xffc0 && (manage_names.x & WEB_KEY_CONTROL));
  assert(app_view_key(KEY_F3,false,true));
  expect(peer,WEB_KEY_UP);
  assert(app_view_key(KEY_F5,true,false));
  assert(expect(peer,WEB_KEY_DOWN).y == 0xffc2);
  assert(app_view_key(KEY_F5,false,false));
  expect(peer,WEB_KEY_UP);
  assert(app_view_key(KEY_LEFT_SHIFT,true,false) && app_view_key(KEY_F11,true,false));
  struct WebPacket add_sheet = expect(peer,WEB_KEY_DOWN);
  assert(add_sheet.y == 0xffc8 && (add_sheet.x & WEB_KEY_SHIFT));
  assert(app_view_key(KEY_F11,false,false) && app_view_key(KEY_LEFT_SHIFT,false,false));
  expect(peer,WEB_KEY_UP);
  app_view_close();
  close(peer);
}

static unsigned sample_reads;
static const char sample_json[] = "{\"source\":\"desktop_submit\",\"refresh_millihertz\":60000,\"samples_us\":[17000]}";
size_t display_sample_line(char *out,size_t capacity) {
  sample_reads++;
  assert(capacity >= sizeof sample_json);
  memcpy(out,sample_json,sizeof sample_json);
  return sizeof sample_json-1;
}
static void check_frame_access(void) {
  const char *roles[]={"copy-only","regex","frame-report","frame-report","frame-report","frame-report","frame-report"};
  for (unsigned mode=0;mode<7;mode++) for (unsigned i=0;i<7;i++) {
    app_view_message('o',"Frame");
    if (mode==6 && i!=1) app_view_message(APP_DOCUMENT_FRAME,"window\tdevelopment.test-stability");
    if (mode==4 && i!=1) app_view_message(APP_DOCUMENT_FRAME,"window\tutilities.storage-report");
    app_view_message(APP_DOCUMENT_FRAME,((mode==4 || mode==6) && i>=1) || ((mode==3 || mode==5) && i>=2) ? "analysis" : mode==2 && i>=2 ? "agent-workflows" : roles[i]);
    int peer=open_app(WEB_EDITOR_SUPPORT);
    locked_screen=i==2;
    visible=i!=3;
    focused=i==4 ? WIN_MEDIA : WIN_CONTENT;
    const char *cmd=mode==6 ? (i==5 ? "report-open\n/tmp/a.xml" : "report-open") :
                    mode==5 ? (i==5 ? "save\n/tmp" : "table-copy\ntsv\nA4\t24") :
                    mode==4 ? (i==5 ? "storage-pick\n/tmp" : "storage-pick") : i==5 ? (mode==3 ? "prompt\n{}" : "open") : mode==3 ? "analysis\n{}" : mode==2 ? "prompt\n{}" : mode ? "frame-transfer" : "frame-samples";
    struct WebPacket request={WEB_EDITOR_REQUEST,17,0,strlen(cmd)},result;
    deliver(peer,&request,sizeof request);
    deliver(peer,cmd,request.bytes);
    assert(recv(peer,&result,sizeof result,MSG_DONTWAIT)==sizeof result);
    char reply[200]={0};
    assert(result.type==WEB_EDITOR_REPLY && result.x==17 && result.bytes<sizeof reply);
    assert(recv(peer,reply,result.bytes,MSG_DONTWAIT)==result.bytes);
    assert(!strcmp(reply,i==6 ? (mode ? "{}" : sample_json) : "E\tunavailable"));
    assert(sample_reads==(mode || i==6));
    assert(transfer_reads==(mode>1 || (mode==1 && i==6)));
    assert(prompt_reads==(mode>2 || (mode==2 && i==6)));
    assert(analysis_reads==(mode>3 || (mode==3 && i==6)));
    assert(storage_reads==(mode>4 || (mode==4 && i==6)));
    assert(analysis_exports==(mode>5 || (mode==5 && i==6)));
    assert(report_imports==(mode==6 && i==6));
    locked_screen=false;
    visible=true;
    focused=WIN_CONTENT;
    assert(app_view_can_close());
    app_view_close();
    close(peer);
  }
}

static void check_log_access(void) {
  const char *roles[]={"copy-only","frame-report","log-viewer","log-viewer","log-viewer","log-viewer","log-viewer","log-viewer","log-viewer"};
  for (unsigned i=0;i<9;i++) {
    app_view_message('o',"Frame");
    app_view_message(APP_DOCUMENT_FRAME,roles[i]);
    int peer=open_app(WEB_EDITOR_SUPPORT);
    locked_screen=i==2;
    visible=i!=3;
    focused=i==4 ? WIN_MEDIA : WIN_CONTENT;
    const char *cmd=i==5 ? "log-open\n/tmp/x" : i==7 ? "log-open" : i==8 ? "log-refresh" : "log-system";
    struct WebPacket request={WEB_EDITOR_REQUEST,17,0,strlen(cmd)},result;
    deliver(peer,&request,sizeof request);
    deliver(peer,cmd,request.bytes);
    assert(recv(peer,&result,sizeof result,MSG_DONTWAIT)==sizeof result);
    char reply[200]={0};
    assert(result.type==WEB_EDITOR_REPLY && result.x==17 && result.bytes<sizeof reply);
    assert(recv(peer,reply,result.bytes,MSG_DONTWAIT)==result.bytes);
    assert(!strcmp(reply,i>=6 ? "{}" : "E\tunavailable"));
    assert(log_reads==(i>=6 ? i-5 : 0));
    locked_screen=false;
    visible=true;
    focused=WIN_CONTENT;
    assert(app_view_can_close());
    app_view_close();
    close(peer);
  }
}

static void check_app_permissions(void) {
  assert(app_view_open_archive("/example.zip") && archive_launches==1);
  app_view_message('o',"Archive");
  app_view_message(APP_DOCUMENT_FRAME,"archive");
  int archive_peer=open_app(WEB_EDITOR_SUPPORT|WEB_EDITOR_OPEN_SUPPORT);
  app_view_poll();
  expect(archive_peer,WEB_EDITOR_OPEN);
  const struct WebPacket archive_request={WEB_EDITOR_REQUEST,7,0,8};
  deliver(archive_peer,&archive_request,sizeof archive_request);
  deliver(archive_peer,"selected",8);
  assert(expect(archive_peer,WEB_EDITOR_REPLY).x==7 && archive_requests==1);
  app_view_close();
  close(archive_peer);
  struct { const char *role, *request; } pages[] = {
    {"","mail-lock"}, {"paint","image-open"}, {"mail","mail-lock"},
    {"calendar","clip\nmeeting"},
    {"copy-only","regex\n{}"}, {"regex","mail-lock"}, {"regex","regex\n{}"},
    {"copy-only","hex\n{}"}, {"rea","hex\n{}"}, {"copy-only","{}"}, {"uart","{}"},
    {"copy-only","{\"op\":\"contacts_query\"}"}, {"contacts","ics\n{}"},
    {"contacts","{\"op\":\"contacts_query\"}"}, {"contacts","clip\nphone"},
    {"tasks","ics\n{}"}, {"tasks","mailto:test@example.test"}, {"copy-only","{\"op\":\"task_query\"}"},
    {"tasks","{\"op\":\"task_query\"}"}, {"tasks","clip\nlist"},
    {"inventory","mailto:fake@test"}, {"inventory","ics\n{}"}, {"copy-only","{\"op\":\"inventory_query\"}"},
    {"inventory","{\"op\":\"inventory_query\"}"}, {"inventory","clip\nstock"},
    {"lending","mailto:fake@test"}, {"lending","ics\n{}"}, {"copy-only","{\"op\":\"lending_query\"}"},
    {"lending","{\"op\":\"lending_query\"}"}, {"lending","clip\nloans"},
    {"daybook","daily-mail"}, {"daybook","mailto:test@example.test"}, {"copy-only","{\"op\":\"daybook_query\"}"},
    {"tasks","daily-tasks"}, {"daybook","{\"op\":\"daybook_query\"}"}, {"daybook","clip\nagenda"}, {"daybook","daily-tasks"},
    {"habits","mailto:fake@test"}, {"habits","ics\n{}"}, {"copy-only","{\"op\":\"habit_query\"}"},
    {"habits","daily-habits"}, {"habits","{\"op\":\"habit_query\"}"}, {"habits","clip\nhabits"}, {"daybook","daily-habits"},
    {"copy-only","matter-authorize"}, {"matter","clip\nsecret"}, {"matter","matter-authorize"},
    {"matter","matter\n{\"action\":\"list\"}"},
    {"occasions","mailto:fake@test"}, {"occasions","ics\n{}"}, {"copy-only","{\"op\":\"occasion_query\"}"},
    {"occasions","daily-occasions"}, {"occasions","{\"op\":\"occasion_query\"}"}, {"occasions","clip\noccasions"}, {"daybook","daily-occasions"},
    {"packing","mailto:fake@test"}, {"packing","ics\n{}"}, {"copy-only","{\"op\":\"packing_query\"}"},
    {"packing","daily-occasions"}, {"packing","{\"op\":\"packing_query\"}"}, {"packing","clip\npacking"},
    {"shopping","mailto:fake@test"}, {"shopping","ics\n{}"}, {"copy-only","{\"op\":\"shopping_query\"}"},
    {"shopping","daily-occasions"}, {"shopping","{\"op\":\"shopping_query\"}"}, {"shopping","clip\nshopping"},
  };
  for (size_t i = 0; i < sizeof pages/sizeof *pages; ++i) {
    app_view_message('o',"Workbench");
    if (*pages[i].role) app_view_message(APP_DOCUMENT_FRAME,pages[i].role);
    int peer = open_app(WEB_EDITOR_SUPPORT);
    struct WebPacket request = {WEB_EDITOR_REQUEST,7,0,strlen(pages[i].request)};
    deliver(peer,&request,sizeof request);
    deliver(peer,pages[i].request,request.bytes);
    assert(expect(peer,WEB_EDITOR_REPLY).x == 7);
    assert(image_requests == (i >= 1) && mail_requests == (i >= 2));
    assert(calendar_copies == (i>=3));
    assert(regex_requests == (i >= 6));
    assert(rea_requests == (i >= 8));
    assert(uart_requests == (i >= 10));
    assert(daybook_reads == (i>=34) && daybook_copies == (i>=35) && daybook_opens == (i>=36));
    assert(matter_reads == (i>=47));
    assert(shopping_reads == (i>=65) && shopping_copies == (i>=66));
    assert(packing_reads == (i>=59) && packing_copies == (i>=60));
    assert(occasion_reads == (i>=52) && occasion_copies == (i>=53) && occasion_opens == (i>=54));
    assert(habit_reads == (i>=41) && habit_copies == (i>=42) && habit_opens == (i>=43));
    assert(lending_reads == (i>=28) && lending_copies == (i>=29));
    assert(stock_reads == (i>=23) && stock_copies == (i>=24));
    assert(task_reads == (i>=18) && task_copies == (i>=19));
    assert(contact_reads == (i >= 13) && contact_copies == (i >= 14));
    app_view_close();
    close(peer);
  }
}

static void check_office_editor(void) {
  assert(app_view_open_office("/first.pptx") && slide_launches == 1);
  app_view_message('o',"Office Documents");
  app_view_message(APP_DOCUMENT_FRAME,"slides");
  int peer = open_app(WEB_SLIDE_REVERSE_SUPPORT|WEB_SLIDE_BOOKMARK_SUPPORT|WEB_SLIDE_REDO_SUPPORT|WEB_SLIDE_SHUFFLE_SUPPORT|WEB_SLIDE_HISTORY_SUPPORT|WEB_SLIDE_HIGHLIGHT_SUPPORT|WEB_SLIDE_COLOR_SUPPORT|WEB_SLIDE_INK_SUPPORT|WEB_SLIDE_POINTER_SUPPORT|WEB_SLIDE_RANGE_SUPPORT|WEB_SLIDE_JUMP_SUPPORT|WEB_SLIDE_SUPPORT|WEB_EDITOR_SUPPORT|WEB_EDITOR_OPEN_SUPPORT|WEB_KEY_CONTROL_SUPPORT);
  expect(peer,WEB_EDITOR_OPEN);
  struct WebPacket packet = {WEB_EDITOR_REQUEST,7,0,8};
  deliver(peer,&packet,sizeof packet);
  deliver(peer,"selected",8);
  assert(!strcmp(opened_office,"/first.pptx"));
  expect(peer,WEB_EDITOR_REPLY);
  assert(!app_view_slide_action("next;exit"));
  assert(!app_view_slide_action("goto:0") && !app_view_slide_action("goto:01"));
  assert(!app_view_slide_action("goto:1000000") && !app_view_slide_action("goto:2;exit"));
  assert(!app_view_slide_action("range:0:1") && !app_view_slide_action("range:2:1"));
  assert(!app_view_slide_action("range:1:01") && !app_view_slide_action("range:1:1000000"));
  assert(!app_view_slide_action("range:2:3;exit") && !app_view_slide_action("range:2"));
  assert(app_view_slide_action("range:2:999999"));
  struct WebPacket span = expect(peer,WEB_SLIDE_RANGE);
  assert(span.x==2 && span.y==999999 && !span.bytes);
  assert(app_view_slide_action("goto:42"));
  struct WebPacket jump = expect(peer,WEB_SLIDE_ACTION);
  assert(jump.x==UINT32_MAX && jump.y==42 && !jump.bytes);
  focused = WIN_MEDIA;
  assert(!app_view_slide_action("start"));
  focused = WIN_CONTENT;
  locked_screen = true;
  assert(!app_view_slide_action("start"));
  locked_screen = false;
  visible = false;
  assert(!app_view_slide_action("next"));
  visible = true;
  expect_quiet(peer);
  assert(wc->allow_slide_ink && !strcmp(web_slide_action(22),"pointer"));
  assert(wc->allow_slide_history && !strcmp(web_slide_action(32),"highlighter"));
  assert(wc->allow_slide_shuffle && !strcmp(web_slide_action(35),"shuffle"));
  assert(wc->allow_slide_redo && !strcmp(web_slide_action(37),"redoink"));
  assert(wc->allow_slide_bookmark && !strcmp(web_slide_action(38),"bookmark"));
  assert(wc->allow_slide_reverse && !strcmp(web_slide_action(42),"reverse"));
  wc->allow_slide_reverse=false;
  assert(!app_view_slide_action("reverse"));
  expect_quiet(peer);
  wc->allow_slide_reverse=true;
  wc->allow_slide_bookmark=false;
  for(unsigned i=38;i<42;++i) assert(!app_view_slide_action(web_slide_action(i)));
  expect_quiet(peer);
  wc->allow_slide_bookmark=true;
  wc->allow_slide_redo=false;
  assert(!app_view_slide_action("redoink"));
  expect_quiet(peer);
  wc->allow_slide_redo=true;
  wc->allow_slide_shuffle=false;
  assert(!app_view_slide_action("shuffle") && !app_view_slide_action("ordered"));
  expect_quiet(peer);
  wc->allow_slide_shuffle=true;
  wc->allow_slide_history=false;
  assert(!app_view_slide_action("back") && !app_view_slide_action("forward"));
  expect_quiet(peer);
  wc->allow_slide_history=true;
  assert(wc->allow_slide_highlight);
  wc->allow_slide_highlight=false;
  assert(!app_view_slide_action("highlighter"));
  expect_quiet(peer);
  wc->allow_slide_highlight=true;
  assert(wc->allow_slide_color);
  wc->allow_slide_color=false;
  assert(!app_view_slide_action("pen-blue"));
  expect_quiet(peer);
  wc->allow_slide_color=true;
  wc->allow_slide_ink=false;
  assert(!app_view_slide_action("pen") && !app_view_slide_action("undoink") && !app_view_slide_action("clearink"));
  expect_quiet(peer);
  wc->allow_slide_ink=true;
  assert(wc->allow_slide_pointer);
  wc->allow_slide_pointer=false;
  assert(!app_view_slide_action("white") && !app_view_slide_action("laser") && !app_view_slide_action("pointer"));
  expect_quiet(peer);
  wc->allow_slide_pointer=true;
  assert(!strcmp(web_slide_action(19),"end"));
  for (unsigned i=0;web_slide_action(i);i++) {
    assert(app_view_slide_action(web_slide_action(i)));
    struct WebPacket action = expect(peer,WEB_SLIDE_ACTION);
    assert(action.x==i && !action.y && !action.bytes);
  }
  const struct { unsigned code, letter; } formats[] = {{KEY_B,'b'}, {KEY_I,'i'}, {KEY_U,'u'}, {KEY_5,'5'}, {KEY_EQUAL,'='}, {KEY_D,'d'}, {KEY_R,'r'}, {KEY_L,'l'}, {KEY_E,'e'}, {KEY_J,'j'}};
  for (size_t i = 0; i < sizeof formats / sizeof *formats; ++i) {
    assert(app_view_key(formats[i].code,true,true));
    struct WebPacket key = expect(peer,WEB_KEY_DOWN);
    assert(key.x == ((formats[i].code+8)|WEB_KEY_CONTROL) && key.y == formats[i].letter);
    assert(app_view_key(formats[i].code,false,true));
    expect(peer,WEB_KEY_UP);
  }
  const char page[] = "page\n{\"part\":2}";
  packet.bytes = sizeof page-1;
  deliver(peer,&packet,sizeof packet);
  deliver(peer,page,packet.bytes);
  assert(office_requests == 1 && expect(peer,WEB_EDITOR_REPLY).x == 7);
  assert(app_view_key(KEY_Z,true,true));
  struct WebPacket shortcut = expect(peer,WEB_KEY_DOWN);
  assert(shortcut.x == ((KEY_Z+8)|WEB_KEY_CONTROL) && shortcut.y == 'z');
  assert(app_view_key(KEY_Z,false,true));
  expect(peer,WEB_KEY_UP);
  assert(app_view_key(KEY_LEFT_SHIFT,true,true) && app_view_key(KEY_EQUAL,true,true));
  shortcut = expect(peer,WEB_KEY_DOWN);
  assert(shortcut.x == ((KEY_EQUAL+8)|WEB_KEY_CONTROL|WEB_KEY_SHIFT) && shortcut.y == '+');
  assert(app_view_key(KEY_EQUAL,false,true) && app_view_key(KEY_LEFT_SHIFT,false,true));
  expect(peer,WEB_KEY_UP);
  assert(app_view_key(KEY_LEFT_SHIFT,true,true) && app_view_key(KEY_PASTE,true,true));
  shortcut = expect(peer,WEB_KEY_DOWN);
  assert(shortcut.x == ((KEY_PASTE+8)|WEB_KEY_CONTROL|WEB_KEY_SHIFT) && shortcut.y == 'V');
  assert(app_view_key(KEY_PASTE,false,true) && app_view_key(KEY_LEFT_SHIFT,false,true));
  expect(peer,WEB_KEY_UP);
  assert(app_view_key(KEY_LEFT_SHIFT,true,true) && app_view_key(KEY_Z,true,true));
  shortcut = expect(peer,WEB_KEY_DOWN);
  assert(shortcut.x == ((KEY_Z+8)|WEB_KEY_CONTROL|WEB_KEY_SHIFT) && shortcut.y == 'Z');
  assert(app_view_key(KEY_Z,false,true) && app_view_key(KEY_LEFT_SHIFT,false,true));
  expect(peer,WEB_KEY_UP);
  assert(app_view_key(KEY_Y,true,true));
  shortcut = expect(peer,WEB_KEY_DOWN);
  assert(shortcut.x == ((KEY_Y+8)|WEB_KEY_CONTROL) && shortcut.y == 'y');
  assert(app_view_key(KEY_Y,false,true));
  expect(peer,WEB_KEY_UP);
  assert(app_view_key(KEY_F,true,true));
  shortcut = expect(peer,WEB_KEY_DOWN);
  assert(shortcut.x == ((KEY_F+8)|WEB_KEY_CONTROL) && shortcut.y == 'f');
  assert(app_view_key(KEY_F,false,true));
  expect(peer,WEB_KEY_UP);
  assert(app_view_key(KEY_H,true,true));
  shortcut = expect(peer,WEB_KEY_DOWN);
  assert(shortcut.x == ((KEY_H+8)|WEB_KEY_CONTROL) && shortcut.y == 'h');
  assert(app_view_key(KEY_H,false,true));
  expect(peer,WEB_KEY_UP);
  assert(app_view_key(KEY_M,true,true));
  shortcut = expect(peer,WEB_KEY_DOWN);
  assert(shortcut.x == ((KEY_M+8)|WEB_KEY_CONTROL) && shortcut.y == 'm');
  assert(app_view_key(KEY_M,false,true));
  expect(peer,WEB_KEY_UP);
  app_view_close();
  close(peer);
}

static void office_web_request(int peer,const char *request) {
  const struct WebPacket packet = {WEB_EDITOR_REQUEST,7,0,strlen(request)};
  deliver(peer,&packet,sizeof packet);
  deliver(peer,request,packet.bytes);
}
static void check_table_editor(void) {
  assert(!app_view_open_table("relative.csv") && !app_view_open_table("/bad.pdf"));
  assert(app_view_open_table("/list.TSV") && table_launches == 1);
  app_view_message('o',"Table Tools");
  app_view_message(APP_DOCUMENT_FRAME,"table");
  int peer = open_app(WEB_EDITOR_SUPPORT|WEB_EDITOR_OPEN_SUPPORT);
  expect(peer,WEB_EDITOR_OPEN);
  office_web_request(peer,"selected");
  assert(expect(peer,WEB_EDITOR_REPLY).x == 7 && !strcmp(opened_document,"/list.TSV"));
  opened_document[0] = 0;
  office_web_request(peer,"selected");
  assert(expect(peer,WEB_EDITOR_REPLY).x == 7 && !opened_document[0]);
  office_web_request(peer,"open");
  assert(expect(peer,WEB_EDITOR_REPLY).x == 7 && table_requests == 1);
  office_web_request(peer,"save\n不允許寫入");
  assert(expect(peer,WEB_EDITOR_REPLY).x == 7 && table_requests == 1);
  office_web_request(peer,"copy\nhtml\n不可用一般副本");
  assert(expect(peer,WEB_EDITOR_REPLY).x == 7 && table_requests == 1);
  office_web_request(peer,"table-copy\ncsv\na,b");
  assert(expect(peer,WEB_EDITOR_REPLY).x == 7 && table_requests == 2);
  app_view_close();
  close(peer);
}
static void check_office_suite(void) {
  app_view_message('o',"Agentic Office");
  app_view_message(APP_DOCUMENT_FRAME,"office-suite");
  int peer = open_app(WEB_EDITOR_SUPPORT);
  /* 啟動頁沒有未存文件，關機時不再開新文件，也不等待網頁回覆才可關閉。 */
  shutting_down = true;
  unsigned launches_before = slide_launches;
  office_web_request(peer,"new-pptx");
  assert(expect(peer,WEB_EDITOR_REPLY).bytes == strlen("E\tunavailable"));
  assert(slide_launches == launches_before && app_view_can_close());
  app_view_close();
  assert(webview_descriptor() < 0);
  close(peer);
  shutting_down = false;
  app_view_message('o',"Agentic Office");
  app_view_message(APP_DOCUMENT_FRAME,"office-suite");
  peer = open_app(WEB_EDITOR_SUPPORT);
  assert(app_view_can_close());
  office_web_request(peer,"page\n{}");
  assert(expect(peer,WEB_EDITOR_REPLY).bytes == strlen("E\tinvalid"));
  office_web_request(peer,"open");
  expect(peer,WEB_EDITOR_REPLY);
  assert(office_choice);
  FilePickerChoice picked = office_choice;
  office_choice = NULL;
  picked("/suite.XLSX",office_choice_context);
  assert(spreadsheet_launches == 2 && av->document_open.editor == APP_EDITOR_SPREADSHEET);
  app_view_close();
  close(peer);

  app_view_message('o',"Agentic Office");
  app_view_message(APP_DOCUMENT_FRAME,"office-suite");
  peer = open_app(WEB_EDITOR_SUPPORT);
  office_web_request(peer,"new-pptx");
  expect(peer,WEB_EDITOR_REPLY);
  assert(slide_launches == 2 && av->document_open.editor == APP_EDITOR_SLIDES);
  close_content();
  close(peer);
  app_view_message('o',"Office Documents");
  app_view_message(APP_DOCUMENT_FRAME,"slides");
  peer = open_app(WEB_EDITOR_SUPPORT|WEB_EDITOR_OPEN_SUPPORT);
  expect(peer,WEB_EDITOR_OPEN);
  office_web_request(peer,"selected");
  expect(peer,WEB_EDITOR_REPLY);
  assert(office_presets == 1);
  assert(!app_view_slide_action("start")); /* 舊版 WebView */
  office_web_request(peer,"office-home");
  expect(peer,WEB_EDITOR_REPLY);
  assert(office_home_launches == 1);
  app_view_close();
  close(peer);
}

static void check_mail_settings(void) {
  locked_screen = true;
  assert(!app_view_open_mail() && !mailbox_launches);
  locked_screen = false;
  assert(app_view_open_mail() && mailbox_launches == 1);
  app_view_open_mail_settings();
  assert(mail_launches == 1);
  app_view_message('o',"Mail");
  app_view_message(APP_DOCUMENT_FRAME,"mail-settings");
  int peer = open_app(WEB_EDITOR_SUPPORT|WEB_EDITOR_OPEN_SUPPORT);
  expect(peer,WEB_EDITOR_OPEN);
  app_view_poll();
  expect_quiet(peer);
  app_view_open_mail_settings();
  app_view_poll();
  expect(peer,WEB_EDITOR_OPEN);
  assert(mail_launches == 1);
  app_view_close();
  close(peer);

  app_view_open_mail_settings();
  assert(mail_launches == 2);
  app_view_message('o',"Mail");
  app_view_message(APP_DOCUMENT_FRAME,"mail-settings");
  peer = open_app(WEB_EDITOR_SUPPORT);
  expect_quiet(peer);
  app_view_close();
  close(peer);

  app_view_message('o',"Mail");
  app_view_message(APP_DOCUMENT_FRAME,"mail");
  peer = open_app(WEB_EDITOR_SUPPORT|WEB_EDITOR_OPEN_SUPPORT);
  assert(app_view_open_mail() && mailbox_launches == 1);
  expect_quiet(peer);
  app_view_close();
  close(peer);
}

static void check_mailto(void) {
  const char *uri = "mailto:test+tag@example.test?subject=Draft";
  const char *draft = "{\"to\":\"test+tag@example.test\",\"subject\":\"Draft\",\"body\":\"\"}";
  char result[180];
  assert(!app_view_open_mailto("https://example.test"));
  assert(!app_view_open_mailto("mailto:test@example.test\n"));
  app_view_message('o',"Contacts");
  app_view_message(APP_DOCUMENT_FRAME,"contacts");
  int contacts = open_app(WEB_EDITOR_SUPPORT);
  struct WebPacket compose = {WEB_EDITOR_REQUEST,7,0,strlen(uri)};
  deliver(contacts,&compose,sizeof compose);
  deliver(contacts,uri,compose.bytes);
  assert(expect(contacts,WEB_EDITOR_REPLY).bytes==2 && mailed_serial && !app_view_open_mailto(uri));
  app_view_close();
  close(contacts);
  snprintf(result,sizeof result,"mail-draft\t%u\t%s",mailed_serial,draft);
  app_view_message('o',"Mail");
  app_view_message(APP_DOCUMENT_FRAME,result);
  int peer = open_app(WEB_EDITOR_SUPPORT|WEB_EDITOR_OPEN_SUPPORT);
  expect(peer,WEB_EDITOR_OPEN);
  const char fetch[] = "mail-draft";
  struct WebPacket request = {WEB_EDITOR_REQUEST,7,0,sizeof fetch-1};
  deliver(peer,&request,sizeof request);
  deliver(peer,fetch,request.bytes);
  assert(expect(peer,WEB_EDITOR_REPLY).bytes == strlen(draft));
  deliver(peer,&request,sizeof request);
  deliver(peer,fetch,request.bytes);
  assert(expect(peer,WEB_EDITOR_REPLY).bytes == 1);

  assert(app_view_open_mailto(uri));
  locked_screen = true;
  app_view_poll();
  assert(!app_view_open_mailto(uri));
  locked_screen = false;
  snprintf(result,sizeof result,"mail-draft\t%u\t%s",mailed_serial,draft);
  app_view_message('o',"Mail");
  app_view_message(APP_DOCUMENT_FRAME,result);
  app_view_poll();
  expect_quiet(peer);
  app_view_message('b',"<button>OK</button>");
  app_view_poll();
  expect_quiet(peer);
  assert(app_view_open_mailto(uri));
  snprintf(result,sizeof result,"mail-draft\t%u\t%s",mailed_serial,draft);
  app_view_message('o',"Mail");
  app_view_message(APP_DOCUMENT_FRAME,result);
  app_view_poll();
  expect_quiet(peer);
  app_view_message('b',"<button>OK</button>");
  app_view_poll();
  expect(peer,WEB_EDITOR_OPEN);
  deliver(peer,&request,sizeof request);
  deliver(peer,fetch,request.bytes);
  assert(expect(peer,WEB_EDITOR_REPLY).bytes == strlen(draft));
  app_view_close();
  close(peer);
}

static void check_layer_refresh(void) {
  int peer = open_app(0);
  const struct WebPacket packet = {WEB_FRAME_DMA, 4, 4, 16 * sizeof(uint32_t)};
  uint32_t pixels[16] = {0x102030};
  unsigned redraws = invalidations, updates = layer_refreshes;
  deliver(peer, &packet, sizeof packet);
  deliver(peer, pixels, sizeof pixels);
  expect(peer, WEB_ACK);
  assert(invalidations == redraws + 1 && layer_refreshes == updates);
  app_view_draw(4, 4);
  const uint32_t *old = shown;
  assert(indexed_layer && shown[0] == pixels[0]);
  accept_layer_refresh = true;
  pixels[0] ^= 0xffffff;
  deliver(peer, &packet, sizeof packet);
  deliver(peer, pixels, sizeof pixels);
  expect(peer, WEB_ACK);
  assert(shown != old && shown[0] == pixels[0]);
  assert(invalidations == redraws + 1 && layer_refreshes == updates + 1);

  app_view_draw(5, 4);
  expect(peer, WEB_RESIZE);
  assert(indexed_layer);
  pixels[0] ^= 0x010101;
  deliver(peer, &packet, sizeof packet);
  deliver(peer, pixels, sizeof pixels);
  expect(peer, WEB_ACK);
  assert(invalidations == redraws + 1 && layer_refreshes == updates + 2);

  focused = WIN_MEDIA;
  app_view_draw(5, 4);
  assert(!indexed_layer);
  pixels[0] ^= 0x112233;
  deliver(peer, &packet, sizeof packet);
  deliver(peer, pixels, sizeof pixels);
  expect(peer, WEB_ACK);
  assert(invalidations == redraws + 2 && layer_refreshes == updates + 2);
  focused = WIN_CONTENT;
  app_view_draw(5, 4);
  assert(indexed_layer && shown[0] == pixels[0]);
  accept_layer_refresh = false;
  app_view_close();
  assert(!indexed_layer);
  close(peer);
}

static void check_paused_content(void) {
  app_view_message('o',"Game");
  app_view_message(APP_GAME_FRAME,"+");
  int peer = open_app(0);
  const struct WebPacket packet = {WEB_FRAME,4,4,16*sizeof(uint32_t)};
  uint32_t pixels[16] = {1};
  deliver(peer,&packet,sizeof packet);
  deliver(peer,pixels,sizeof pixels);
  expect(peer,WEB_ACK);
  app_view_draw(4,4);
  assert(indexed_layer);
  for (unsigned i=0;i<4;i++) {
    locked_screen = i==0;
    shutting_down = i==1;
    visible = i!=2;
    focused = i==3 ? WIN_MEDIA : WIN_CONTENT;
    unsigned before = invalidations, sent = game_requests;
    if (i!=3) {
      /* 隱藏期間仍可收完在途畫格，但不延續下一輪傳送。 */
      pixels[0]++;
      deliver(peer,&packet,sizeof packet);
      deliver(peer,pixels,sizeof pixels);
      app_view_poll();
      assert(!webview_stats().visible && !indexed_layer && invalidations==before);
      expect_quiet(peer);
    }
    const char request[] = "4294967295|000|2";
    struct WebPacket move = {WEB_GAME_REQUEST,0,0,sizeof request-1}, answer;
    deliver(peer,&move,sizeof move);
    deliver(peer,request,sizeof request-1);
    assert(game_requests==sent);
    assert(recv(peer,&answer,sizeof answer,MSG_DONTWAIT)==sizeof answer);
    char reply[16]={0};
    assert(answer.type==WEB_GAME_REPLY && answer.bytes==13);
    assert(recv(peer,reply,answer.bytes,MSG_DONTWAIT)==13 && !strcmp(reply,"4294967295|-2"));
    expect_quiet(peer);
    locked_screen = shutting_down = false;
    visible = true;
    focused = WIN_CONTENT;
    app_view_poll();
    if (i!=3) expect(peer,WEB_ACK);
    app_view_poll();
    expect_quiet(peer);
    app_view_draw(4,4);
    assert(webview_stats().visible && indexed_layer && shown[0]==pixels[0]);
  }
  app_view_close();
  close(peer);
}

static void check_hidden(void) {
  int peer = open_app(0);
  visible = false;
  const struct WebPacket packet = {WEB_FRAME_DMA | WEB_RLE_FLAG, 4, 4, 8};
  unsigned before = invalidations;
  const uint32_t run[] = {16, 8};
  deliver(peer, &packet, sizeof packet);
  deliver(peer, run, sizeof run);
  expect_quiet(peer);
  assert(invalidations == before && webview_descriptor() >= 0);
  visible = true;
  app_view_draw(4, 4); /* 客體不送新畫格，視窗還原就繪出最後一幀。 */
  assert(shown[15] == 8);
  app_view_poll();
  expect(peer, WEB_ACK);
  app_view_poll();
  expect_quiet(peer);
  visible = false;
  deliver(peer, &packet, sizeof packet);
  deliver(peer, run, sizeof run);
  expect_quiet(peer);
  assert(shutdown(peer, SHUT_WR) == 0);
  app_view_poll();
  assert(webview_failed() && webview_descriptor() < 0 && invalidations == before + 1);
  visible = true;
  before = errors;
  app_view_draw(4, 4);
  assert(errors == before + 1);
  app_view_close();
  close(peer);
}

static void check_prewarmed_preview(void) {
  int pair[2];
  assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
  wc->channel = pair[0];
  unsigned before = invalidations;
  const unsigned features = WEB_DIRECT_LOAD | WEB_RLE_SUPPORT;
  struct WebPacket hello = {WEB_READY, features, 0, 0};
  deliver(pair[1], &hello, sizeof hello);
  struct WebPacket response = expect(pair[1], WEB_FEATURES);
  assert(response.x == features && response.y == 1 && !wc->attached);
  struct WebPacket frame = {WEB_FRAME | WEB_RLE_FLAG, 4, 4, 8};
  uint32_t run[] = {16, 7};
  deliver(pair[1], &frame, sizeof frame);
  deliver(pair[1], run, sizeof run);
  expect(pair[1], WEB_ACK);
  assert(invalidations == before);

  app_view_message('b', "<button>Preview</button>");
  expect(pair[1], WEB_LANG);
  expect(pair[1], WEB_SCRIPT);
  expect(pair[1], WEB_LOAD);
  before = invalidations;
  run[1] = 9;
  deliver(pair[1], &frame, sizeof frame);
  deliver(pair[1], run, sizeof run);
  expect(pair[1], WEB_ACK);
  assert(invalidations == before + 1 && wc->attached);
  app_view_draw(4, 4);
  assert(shown[15] == 9);
  app_view_close();
  close(pair[1]);
}

static uint8_t *append_packet(uint8_t *out, struct WebPacket packet, const void *data) {
  memcpy(out, &packet, sizeof packet);
  if (packet.bytes)
    memcpy(out + sizeof packet, data, packet.bytes);
  return out + sizeof packet + packet.bytes;
}

static void check_stalled_guest(void) {
  enum { MARKUP_BYTES = 32000, CODE_BYTES = 96000 };
  int pair[2], small = 4096;
  assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
  assert(!setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &small, sizeof small));
  wc->channel = pair[0];
  char markup[MARKUP_BYTES + 1], code[CODE_BYTES + 1];
  memset(markup, 'm', MARKUP_BYTES);
  memset(code, 's', CODE_BYTES);
  markup[MARKUP_BYTES] = code[CODE_BYTES] = 0;
  assert(webview_open(markup, code, "zh-TW", 4, 4));
  assert(webview_events() == POLLIN);
  const struct WebPacket hello = {WEB_READY, WEB_DIRECT_LOAD | WEB_RLE_SUPPORT, 0, 0};
  deliver(pair[1], &hello, sizeof hello);
  assert(webview_events() == (POLLIN | POLLOUT) && !webview_failed());
  webview_resize(8, 4);
  webview_tap(7, 1);
  webview_key(36, 0xff0d, true);
  webview_key(36, 0xff0d, false);

  /* 客體停讀桌面指令時，畫格仍可抵達並顯示，ACK 依原序留在佇列。 */
  const struct WebPacket frame = {WEB_FRAME | WEB_RLE_FLAG, 8, 4, 8};
  const uint32_t run[] = {32, 0x123456};
  deliver(pair[1], &frame, sizeof frame);
  deliver(pair[1], run, sizeof run);
  unsigned w, h;
  const uint32_t *pixels = webview_pixels(&w, &h);
  assert(pixels && w == 8 && h == 4 && pixels[31] == run[1]);

  uint8_t expected[MARKUP_BYTES + CODE_BYTES + 256], actual[sizeof expected];
  uint8_t *end = append_packet(expected, (struct WebPacket){WEB_FEATURES, hello.x, 0, 0}, NULL);
  end = append_packet(end, (struct WebPacket){WEB_LANG, 0, 0, 5}, "zh-TW");
  end = append_packet(end, (struct WebPacket){WEB_SCRIPT, 0, 0, CODE_BYTES}, code);
  end = append_packet(end, (struct WebPacket){WEB_LOAD, 4, 4, MARKUP_BYTES}, markup);
  end = append_packet(end, (struct WebPacket){WEB_RESIZE, 8, 4, 0}, NULL);
  end = append_packet(end, (struct WebPacket){WEB_TAP, 7, 1, 0}, NULL);
  end = append_packet(end, (struct WebPacket){WEB_KEY_DOWN, 36, 0xff0d, 0}, NULL);
  end = append_packet(end, (struct WebPacket){WEB_KEY_UP, 36, 0xff0d, 0}, NULL);
  end = append_packet(end, (struct WebPacket){WEB_ACK, 0, 0, 0}, NULL);
  size_t received = 0, size = end - expected;
  for (unsigned i = 0; i < 100 && received < size; i++) {
    ssize_t n = recv(pair[1], actual + received, sizeof actual - received, MSG_DONTWAIT);
    assert(n > 0 || (n < 0 && errno == EAGAIN));
    if (n > 0)
      received += (size_t)n;
    app_view_poll();
  }
  assert(received == size && !memcmp(expected, actual, size));
  assert(webview_events() == POLLIN && !webview_failed());

  /* 佇列上限在客體持續停讀時終止連線，並釋放所有待送資料。 */
  socklen_t size_len = sizeof small;
  assert(!getsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &small, &size_len));
  size_t attempts = (OUTPUT_LIMIT + (size_t)small) / sizeof(struct WebPacket) + 1;
  for (size_t i = 0; i < attempts && !webview_failed(); i++)
    webview_key(36, 0xff0d, i % 2 == 0);
  assert(webview_failed() && webview_descriptor() < 0 && !wc->output);
  webview_close();
  close(pair[1]);
}

static void wait_for_reap(void) {
  for (unsigned i = 0; i < 300 && wc->retiring_count; i++) {
    usleep(10000);
    webview_poll_frame();
  }
  assert(!wc->retiring_count);
}

/* 連續關閉多個失去回應的客體，各自保留清理期，父程序不應等待。 */
static void check_overlapping_cleanup(void) {
  for (unsigned i = 0; i < RETIRE_LIMIT; ++i) {
    pid_t worker = fork();
    assert(worker >= 0);
    if (!worker) {
      if (setsid() < 0) _exit(1);
      for (;;) pause();
    }
    wc->child = worker;
    webview_close();
    assert(wc->retiring_count == i + 1 && wc->retiring[i].pid == worker);
    assert(webview_idle_wait(timestamp,30000) == RETIRE_GRACE_MS - i);
    ++timestamp;
  }
  assert(!launch() && wc->failed && wc->child < 0);
  timestamp += RETIRE_GRACE_MS - RETIRE_LIMIT;
  webview_poll_frame();
  assert(wc->retiring[0].deadline == UINT64_MAX && wc->retiring[1].deadline > timestamp);
  assert(webview_idle_wait(timestamp,30000) == 1);
  timestamp += RETIRE_LIMIT;
  wait_for_reap();
  assert(webview_idle_wait(timestamp,30000) == 30000);
  webview_close();
}

static void check_worker_cleanup(void) {
  for (unsigned unresponsive = 0; unresponsive < 2; unresponsive++) {
    int pair[2], events[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair) && !pipe(events));
    pid_t worker = fork();
    assert(worker >= 0);
    if (!worker) {
      close(pair[0]);
      close(events[0]);
      assert(setsid() >= 0);
      assert(write(events[1], "r", 1) == 1);
      if (unresponsive) for (;;) pause();
      char byte;
      assert(read(pair[1], &byte, 1) == 0);
      // 模擬收到 EOF 後還需清空繪圖資源與移除暫存目錄的啟動器。
      usleep(25000);
      assert(write(events[1], "c", 1) == 1);
      _exit(0);
    }
    close(pair[1]);
    close(events[1]);
    struct pollfd notice = {events[0], POLLIN, 0};
    char event;
    assert(poll(&notice, 1, 3000) > 0 && read(events[0], &event, 1) == 1 && event == 'r');
    wc->channel = pair[0];
    wc->child = worker;
    webview_close();
    assert(wc->child < 0 && wc->channel < 0 && wc->retiring_count == 1 && wc->retiring[0].pid == worker);
    if (unresponsive) {
      timestamp += 749;
      webview_poll_frame();
      assert(wc->retiring_count == 1 && wc->retiring[0].pid == worker && !kill(worker, 0));
      timestamp++;
      webview_poll_frame();
    } else {
      assert(poll(&notice, 1, 3000) > 0 && read(events[0], &event, 1) == 1 && event == 'c');
    }
    wait_for_reap();
    assert(read(events[0], &event, 1) == 0);
    close(events[0]);
  }
}

int main(void) {
  int peer = open_app(0);
  app_view_draw(4, 4);
  app_view_tap(2, 2, 4, 4);
  expect_quiet(peer);
  assert(waiting_indicators == 1);

  const uint32_t raw[16] = {1, 2, 3, 4};
  const char request[] = "1|000|2";
  struct WebPacket move = {WEB_GAME_REQUEST,0,0,sizeof request-1};
  deliver(peer,&move,sizeof move);
  deliver(peer,request,sizeof request-1);
  assert(game_requests == 0);
  struct WebPacket frame = {WEB_FRAME, 4, 4, sizeof raw};
  deliver(peer, &frame, sizeof frame);
  deliver(peer, raw, sizeof raw);
  expect(peer, WEB_ACK);
  app_view_hover(3,37,true);
  expect_quiet(peer);
  app_view_draw(4, 4);
  assert(images == 1 && !errors);
  const uint32_t *original = shown;

  /* 即使新畫格尚未抵達或桌面還沒重畫，點擊應對應新的客體尺寸。 */
  app_view_draw(8, 4);
  struct WebPacket resize = expect(peer, WEB_RESIZE);
  assert(resize.x == 8 && resize.y == 4 && images == 2 && shown == original);
  app_view_tap(7, 1, 8, 4);
  struct WebPacket tap = expect(peer, WEB_TAP);
  assert(tap.x == 7 && tap.y == 1);
  /* 舊服務不能把未支援的右鍵誤當左鍵。 */
  assert(!app_view_secondary_tap(7,1,8,4));
  expect_quiet(peer);
  app_view_tap(2047, 1535, 2048, 1536);
  resize = expect(peer, WEB_RESIZE);
  tap = expect(peer, WEB_TAP);
  assert(resize.x == 1024 && resize.y == 768 && tap.x == 1023 && tap.y == 767);
  assert(app_view_key(KEY_ENTER,true,false));
  expect(peer, WEB_KEY_DOWN);
  assert(app_view_key(KEY_PASTE,true,true));
  expect_quiet(peer);

  /* 收到一部分下一幀後斷線。保留指標但停用舊內容，錯誤頁可按 Escape 關閉。 */
  deliver(peer, &frame, sizeof frame);
  deliver(peer, raw, 3);
  assert(shutdown(peer, SHUT_WR) == 0);
  app_view_poll();
  unsigned fw, fh;
  assert(webview_failed() && webview_pixels(&fw, &fh) == original && fw == 4 && fh == 4);
  app_view_draw(4, 4);
  assert(errors == 1 && images == 2);
  app_view_tap(1, 1, 4, 4);
  assert(app_view_key(KEY_LEFT_SHIFT,true,false) && !av->shift);
  assert(app_view_key(KEY_ENTER,true,false) && !closed);
  assert(app_view_key(KEY_ESCAPE,true,false) && closed == 1);
  assert(!webview_pixels(&fw, &fh) && !webview_failed());
  close(peer);

  app_view_message('o',"Game");
  app_view_message(APP_GAME_FRAME,"+");
  peer = open_app(WEB_KEY_CONTROL_SUPPORT | WEB_SECONDARY_TAP_SUPPORT);
  assert(!app_view_secondary_tap(1,2,4,4));
  expect_quiet(peer);
  deliver(peer,&move,sizeof move);
  deliver(peer,request,3);
  assert(game_requests == 0);
  deliver(peer,request+3,sizeof request-4);
  assert(game_requests == 1);
  app_view_message(APP_GAME_FRAME,"1|2");
  struct WebPacket answer = expect(peer,WEB_GAME_REPLY);
  assert(answer.bytes == 3);
  assert(app_view_key(KEY_PASTE,true,true));
  struct WebPacket paste = expect(peer,WEB_KEY_DOWN);
  assert(paste.x == ((KEY_PASTE + 8) | WEB_KEY_CONTROL) && paste.y == 'v');
  assert(app_view_key(KEY_PASTE,false,true));
  expect(peer,WEB_KEY_UP);
  app_view_draw(4, 4);
  assert(waiting_indicators == 2);
  deliver(peer, &frame, sizeof frame);
  deliver(peer, raw, sizeof raw);
  expect(peer, WEB_ACK);
  app_view_draw(4, 4);
  assert(images == 3 && errors == 1);
  assert(!app_view_secondary_tap(-1,2,4,4));
  assert(!app_view_secondary_tap(4,2,4,4));
  assert(app_view_secondary_tap(2047,1535,2048,1536));
  resize = expect(peer,WEB_RESIZE);
  tap = expect(peer,WEB_SECONDARY_TAP);
  assert(resize.x == 1024 && resize.y == 768 && tap.x == 1023 && tap.y == 767 && !tap.bytes);
  expect_quiet(peer);
  app_view_close();
  close(peer);
  check_paused_content();
  check_hidden();
  check_prewarmed_preview();
  check_stalled_guest();
  check_worker_cleanup();
  check_overlapping_cleanup();
  check_3d_startup();
  check_layer_refresh();
  check_editor();
  check_stalled_editor();
  for (unsigned hd=0;hd<=1;hd++) {
    int pair[2];
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
    wc->channel=pair[0];
    content.w=1924; content.h=1240;
    app_view_message('b',"<p>HD</p>");
    struct WebPacket hello={WEB_READY,hd ? WEB_NATIVE_SIZE_SUPPORT : 0,0,0};
    deliver(pair[1],&hello,sizeof hello);
    expect(pair[1],WEB_LANG);
    expect(pair[1],WEB_SCRIPT);
    struct WebPacket load=expect(pair[1],WEB_LOAD);
    assert(hd ? (load.x==1920 && load.y==1200) : load.x*load.y<=WEB_LEGACY_PIXELS);
    app_view_prepare_web(1408,739);
    struct WebPacket resize=expect(pair[1],WEB_RESIZE);
    assert(hd ? (resize.x==1408 && resize.y==739) : resize.x*resize.y<=WEB_LEGACY_PIXELS);
    app_view_close();
    close(pair[1]);
  }
  check_image_editor();
  check_spreadsheet_editor();
  check_office_editor();
  check_office_suite();
  check_table_editor();
  check_frame_access();
  check_log_access();
  check_app_permissions();
  check_mail_settings();
  check_mailto();
  puts("WebView 輸入、背景畫格、重開、預熱、引擎回收、圖層更新與 3D 視窗繪圖復原通過。");
  return 0;
}
