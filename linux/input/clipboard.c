#define _GNU_SOURCE
#include "clipboard.h"
#include "../browser/image-wire.h"
#include <stdio.h>
#include "../../kernel/messages.h"
#include "../display/host-display.h"
#include "../ui/surface.h"
#include "../../kernel/kernel.h"
#include <errno.h>
#include <fcntl.h>
#include <iconv.h>
#include <linux/vboxguest.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* VirtualBox 共用剪貼簿 HGCM 協定。 */
enum {
  HOST_READ = 2, HOST_FORMATS = 3, FORMAT_TEXT = 1, FORMAT_BITMAP = 2,
  REPORT_FORMATS = 2, READ_DATA = 3, WRITE_DATA = 4, PEEK = 8, GET = 10,
};
typedef struct vmmdev_hgcm_function_parameter64 Param;
static char *local;
static bool shareable_text;
// 私有格式只隨目前剪貼簿存在。宿主、歷史紀錄和其他編輯器只取得純文字。
static char *formatted;
static void clear_formatted(void) {
  if (!formatted) return;
  explicit_bzero(formatted,strlen(formatted));
  free(formatted);
  formatted = NULL;
}
struct ClipboardFiles clipboard_files;
static char *image;
static size_t image_bytes;
static void *bitmap;
static size_t bitmap_bytes;
static int guest = -1;
static uint32_t client;
static unsigned host_formats, guest_formats;
static bool recalled;
static char *history[CLIPBOARD_HISTORY_LIMIT];
static size_t history_count, history_pinned;
static uint64_t history_revision;
static bool history_enabled;
static enum ClipboardPause pause_mode;
static uint64_t pause_start;

static const unsigned pause_minutes[CLIP_PAUSE_COUNT] = {
  [CLIP_PAUSE_5]=5, [CLIP_PAUSE_15]=15, [CLIP_PAUSE_60]=60
};
bool clipboard_history_pause(enum ClipboardPause mode) {
  if (!history_enabled || (unsigned)mode>=CLIP_PAUSE_COUNT) return false;
  if (mode==pause_mode && !pause_minutes[mode]) return true;
  pause_mode=mode;
  pause_start=pause_minutes[mode] ? linux_retention_ms() : 0;
  // 狀態改變不代表清單換版，避免清掉搜尋或尚未合併的勾選。
  desktop_message_publish(DESKTOP_CONTENT_CHANGED,DESKTOP_CLIPBOARD_ENTRIES|DESKTOP_CLIPBOARD_SUMMARY);
  return true;
}
struct ClipboardPauseState clipboard_history_pause_state(void) {
  unsigned seconds=pause_minutes[pause_mode]*60;
  if (seconds) {
    uint64_t now=linux_retention_ms();
    uint64_t elapsed=now>=pause_start ? (now-pause_start)/1000 : 0;
    if (elapsed>=seconds) {
      clipboard_history_pause(CLIP_RUNNING);
      seconds=0;
    } else seconds-=(unsigned)elapsed;
  }
  return (struct ClipboardPauseState){pause_mode,seconds};
}

bool clipboard_history_enabled(void) { return history_enabled; }
uint64_t clipboard_history_revision(void) { return history_revision; }
size_t clipboard_history_count(void) { return history_count; }
size_t clipboard_history_pinned_count(void) { return history_pinned; }
const char *clipboard_history_text(size_t index) { return index < history_count ? history[index] : NULL; }

static void history_changed(bool summary_changed) {
  ++history_revision;
  desktop_message_publish(DESKTOP_CONTENT_CHANGED,DESKTOP_CLIPBOARD_ENTRIES |
                          (summary_changed ? DESKTOP_CLIPBOARD_SUMMARY : 0));
}

bool clipboard_history_set_pinned(size_t index,bool pinned) {
  if (index >= history_count || pinned == (index < history_pinned)) return false;
  char *text = history[index];
  if (pinned) {
    memmove(history+history_pinned+1,history+history_pinned,
            (index-history_pinned)*sizeof history[0]);
    history[history_pinned++] = text;
  } else {
    --history_pinned;
    memmove(history+index,history+index+1,(history_pinned-index)*sizeof history[0]);
    history[history_pinned] = text;
  }
  history_changed(false);
  return true;
}
static void discard_history(char *text) {
  explicit_bzero(text, strlen(text)+1);
  free(text);
}
void clipboard_history_remove(size_t index) {
  if (index >= history_count) return;
  discard_history(history[index]);
  if (index < history_pinned) --history_pinned;
  --history_count;
  memmove(history+index,history+index+1,(history_count-index)*sizeof history[0]);
  history[history_count] = NULL;
  history_changed(true);
}
void clipboard_history_clear_unpinned(void) {
  if (history_count == history_pinned) return;
  for (size_t i = history_pinned; i < history_count; ++i) {
    discard_history(history[i]);
    history[i] = NULL;
  }
  history_count = history_pinned;
  history_changed(true);
}
void clipboard_history_clear(void) {
  history_pinned = 0;
  clipboard_history_clear_unpinned();
}
void clipboard_history_enable(bool enabled) {
  if (enabled == history_enabled) return;
  history_enabled = enabled;
  if (!enabled) {
    pause_mode=CLIP_RUNNING;
    pause_start=0;
    clipboard_history_clear();
  }
  history_changed(true);
}
static void remember(const char *text) {
  if (!history_enabled || !*text || history_pinned == CLIPBOARD_HISTORY_LIMIT ||
      clipboard_history_pause_state().mode!=CLIP_RUNNING) return;
  size_t index = 0;
  while (index < history_count && strcmp(history[index],text)) ++index;
  if (index <= history_pinned && index < history_count) return;
  char *entry = index < history_count ? history[index] : strdup(text);
  if (!entry) return;
  size_t previous_count = history_count;
  if (index == history_count) {
    if (history_count < CLIPBOARD_HISTORY_LIMIT) ++history_count;
    else {
      --index;
      discard_history(history[index]);
    }
  }
  memmove(history+history_pinned+1,history+history_pinned,(index-history_pinned)*sizeof history[0]);
  history[history_pinned] = entry;
  history_changed(history_count != previous_count);
}

static Param number(uint32_t value) {
  return (Param){.type = VMMDEV_HGCM_PARM_TYPE_32BIT, .u.value32 = value};
}
static Param buffer(void *address, size_t length, bool output) {
  return (Param){
    .type = output ? VMMDEV_HGCM_PARM_TYPE_LINADDR_OUT : VMMDEV_HGCM_PARM_TYPE_LINADDR_IN,
    .u.pointer = {.size = length, .u.linear_addr = (uintptr_t)address}
  };
}
static int call(unsigned fn, Param *params, unsigned count) {
  struct {
    struct vbg_ioctl_hgcm_call call;
    Param params[3];
  } request = {0};
  size_t size = sizeof request.call + count * sizeof *params;
  request.call = (struct vbg_ioctl_hgcm_call){
    .hdr = {.size_in = size, .size_out = size, .version = VBG_IOCTL_HDR_VERSION},
    .client_id = client, .function = fn, .timeout_ms = 300, .parm_count = count
  };
  memcpy(request.params, params, count * sizeof *params);
  if (ioctl(guest, VBG_IOCTL_HGCM_CALL_64(size), &request) < 0) return -1;
  memcpy(params, request.params, count * sizeof *params);
  return request.call.hdr.rc;
}
static bool connect_guest(void) {
  if (guest >= 0) return true;
  guest = open("/dev/vboxuser", O_RDWR | O_CLOEXEC);
  if (guest < 0) return false;
  struct vbg_ioctl_hgcm_connect request = {
    .hdr = {.size_in = sizeof request, .size_out = sizeof request.hdr + sizeof client,
            .version = VBG_IOCTL_HDR_VERSION},
    .u.in.loc = {.type = VMMDEV_HGCM_LOC_LOCALHOST_EXISTING,
                 .u.localhost.service_name = "VBoxSharedClipboard"}
  };
  if (ioctl(guest, VBG_IOCTL_HGCM_CONNECT, &request) >= 0 && request.hdr.rc >= 0) {
    client = request.u.out.client_id;
    return true;
  }
  close(guest);
  guest = -1;
  return false;
}
bool clipboard_guest_available(void) {
  return guest >= 0 || access("/dev/vboxuser",F_OK) == 0;
}
static size_t convert(char *dest, size_t capacity, const void *src, size_t length,
                      const char *to, const char *from) {
  iconv_t cd = iconv_open(to, from);
  if (cd == (iconv_t)-1) return 0;
  char *out = dest, *in = (char *)src;
  size_t left = capacity;
  size_t result = iconv(cd, &in, &length, &out, &left);
  iconv_close(cd);
  return result == (size_t)-1 ? 0 : capacity - left;
}
static void serve_data(unsigned format) {
  if (format == FORMAT_BITMAP && (guest_formats & FORMAT_BITMAP) && bitmap) {
    Param args[] = {number(format), buffer(bitmap, bitmap_bytes, false)};
    call(WRITE_DATA,args,2);
    return;
  }
  if (format != FORMAT_TEXT || !(guest_formats & FORMAT_TEXT) || !local) {
    Param args[] = {number(format), buffer(NULL, 0, false)};
    call(WRITE_DATA, args, 2);
    return;
  }
  char lines[CLIPBOARD_CAPACITY * 2];
  size_t used = 0;
  for (const char *p = local; *p; ++p) {
    if (*p == '\n' && (p == local || p[-1] != '\r')) lines[used++] = '\r';
    lines[used++] = *p;
  }
  lines[used++] = 0;
  char wide[CLIPBOARD_CAPACITY * 4];
  size_t bytes = convert(wide, sizeof wide, lines, used, "UTF-16LE", "UTF-8");
  Param args[] = {number(format), buffer(bytes ? wide : NULL, bytes, false)};
  call(WRITE_DATA, args, 2);
  explicit_bzero(lines, used);
  explicit_bzero(wide, bytes);
}
static void poll_guest(void) {
  if (guest < 0) return;
  for (unsigned i = 0; i < 8; ++i) {
    Param pending[] = {number(0), number(0)};
    if (call(PEEK, pending, 2) < 0) break;
    unsigned message = pending[0].u.value32, count = pending[1].u.value32;
    if (count != 2) {
      close(guest);
      guest = -1;
      host_formats = guest_formats = 0;
      break;
    }
    Param data[] = {number(message), number(0)};
    if (call(GET, data, 2) < 0) break;
    if (message == HOST_FORMATS) {
      clear_formatted();
      host_formats = data[1].u.value32 & (FORMAT_TEXT | FORMAT_BITMAP);
      recalled = false;
    }
    if (message == HOST_READ) serve_data(data[1].u.value32);
  }
}
void clipboard_poll(void) {
  if (pause_minutes[pause_mode]) clipboard_history_pause_state();
  if (guest_formats || (guest >= 0 && (image || *clipboard_files.path))) poll_guest();
}
void clipboard_clear_files(void) {
  clear_formatted();
  uint64_t revision = clipboard_files.revision+1;
  for (int i = 0; i < clipboard_files.group.count; ++i)
    discard_history(clipboard_files.group.names[i]);
  free(clipboard_files.group.names);
  if (clipboard_files.attachment) {
    explicit_bzero(clipboard_files.attachment,clipboard_files.attachment_size);
    free(clipboard_files.attachment);
  }
  explicit_bzero(&clipboard_files,sizeof clipboard_files);
  clipboard_files.revision = revision;
}
static void clear_image(void) {
  if (image) {
    explicit_bzero(image,image_bytes);
    free(image);
  }
  image = NULL;
  image_bytes = 0;
  if (bitmap) {
    explicit_bzero(bitmap,bitmap_bytes);
    free(bitmap);
  }
  bitmap = NULL;
  bitmap_bytes = 0;
}
static void withdraw(void) {
  if (guest >= 0 && guest_formats && !host_formats) {
    Param empty = number(0);
    call(REPORT_FORMATS,&empty,1);
  }
  host_formats = guest_formats = 0;
}
static void clear_text(void) {
  shareable_text = false;
  withdraw();
  if (local) {
    explicit_bzero(local,CLIPBOARD_CAPACITY);
    free(local);
    local = NULL;
  }
  recalled = false;
}
void clipboard_begin_files(void) {
  clear_text();
  clear_image();
  clipboard_clear_files();
}
bool clipboard_take_image(char *encoded,size_t bytes) {
  if (!encoded || bytes < 16 || bytes > CLIPBOARD_IMAGE_LIMIT || bytes%4 ||
      strncmp(encoded,"iVBORw0KGgo",11) || strlen(encoded) != bytes) return false;
  size_t body = strspn(encoded,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/");
  if (bytes-body > 2 || strspn(encoded+body,"=") != bytes-body) return false;
  if (clipboard_guest_available() && connect_guest()) poll_guest();
  clear_text();
  clear_image();
  clipboard_clear_files();
  image = encoded;
  image_bytes = bytes;
  return true;
}
const char *clipboard_image(size_t *bytes) {
  if (bytes) *bytes = image_bytes;
  return image;
}
bool clipboard_single_file(char *path,size_t capacity) {
  const struct ClipboardFiles *files=&clipboard_files;
  if (!*files->path || files->group.count>1) return false;
  const char *name=files->group.count ? files->group.names[0] : "";
  int n=snprintf(path,capacity,"%s%s%s",files->path,
                 *name && strcmp(files->path,"/") ? "/" : "",name);
  return n>0 && (size_t)n<capacity;
}
/* clipboard_take_image 已驗證字母表、長度與尾端填補。每組四字元解成三個位元組。
 * 只有末組可能不足三個位元組。同步讀取期間不輪詢其他剪貼簿來源。 */
static void decode_png_groups(uint8_t *dst,const char *encoded,size_t length) {
  static const uint8_t digit[256]={
    ['A']=0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,
    ['a']=26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,
    ['0']=52,53,54,55,56,57,58,59,60,61, ['+']=62, ['/']=63
  };
  const unsigned char *src=(const unsigned char *)encoded;
  while (length>=3) {
    unsigned bits=(digit[src[0]]<<18)|(digit[src[1]]<<12)|(digit[src[2]]<<6)|digit[src[3]];
    dst[0]=bits>>16;
    dst[1]=bits>>8;
    dst[2]=bits;
    dst+=3;
    src+=4;
    length-=3;
  }
  if (length) dst[0]=(digit[src[0]]<<2)|(digit[src[1]]>>4);
  if (length==2) dst[1]=(digit[src[1]]<<4)|(digit[src[2]]>>2);
}

size_t clipboard_png_size(void) {
  if (!image || image_bytes<60) return 0;
  size_t padding=image[image_bytes-1]=='=' ? 1+(image[image_bytes-2]=='=') : 0;
  size_t length=image_bytes/4*3-padding;
  /* 先查首尾，避免把截斷的原圖存成可送出的草稿。完整解碼由圖片引擎負責。 */
  uint8_t header[24],tail[15];
  decode_png_groups(header,image,sizeof header);
  if (!image_wire_png_header(header,length)) return 0;
  decode_png_groups(tail,image+image_bytes-20,sizeof tail-padding);
  static const uint8_t end[]={0,0,0,0,'I','E','N','D',0xae,0x42,0x60,0x82};
  return memcmp(tail+sizeof tail-padding-sizeof end,end,sizeof end) ? 0 : length;
}

uint8_t *clipboard_read_png(size_t *length) {
  *length=clipboard_png_size();
  if (!*length) return NULL;
  uint8_t *data=malloc(*length);
  if (data) decode_png_groups(data,image,*length);
  return data;
}

bool clipboard_write_png(int fd) {
  size_t length=clipboard_png_size();
  if (!length) return false;
  uint8_t chunk[24*1024];
  bool ok=true;
  for (size_t pos=0;pos<length && ok;pos+=sizeof chunk) {
    size_t n=length-pos<sizeof chunk ? length-pos : sizeof chunk;
    decode_png_groups(chunk,image+pos/3*4,n);
    for (size_t offset=0;offset<n;) {
      ssize_t written=write(fd,chunk+offset,n-offset);
      if (written<0 && errno==EINTR) continue;
      if (written<=0) { ok=false; break; }
      offset+=(size_t)written;
    }
  }
  explicit_bzero(chunk,length<sizeof chunk ? length : sizeof chunk);
  return ok;
}
bool clipboard_host_has_image(void) {
  if (!clipboard_guest_available() || !connect_guest()) return false;
  poll_guest();
  return (host_formats & FORMAT_BITMAP) != 0;
}
void *clipboard_read_host_image(size_t *bytes) {
  *bytes = 0;
  if (!clipboard_host_has_image()) return NULL;
  char header[40];
  Param args[] = {number(FORMAT_BITMAP), buffer(header,sizeof header,true), number(0)};
  if (call(READ_DATA,args,3) < 0) return NULL;
  size_t length = args[2].u.value32;
  if (length <= sizeof header || length > CLIPBOARD_BITMAP_LIMIT) return NULL;
  void *data = malloc(length);
  if (!data) return NULL;
  args[1] = buffer(data,length,true);
  args[2] = number(0);
  if (call(READ_DATA,args,3) < 0 || args[2].u.value32 != length) {
    explicit_bzero(data,length);
    free(data);
    return NULL;
  }
  *bytes = length;
  return data;
}
bool clipboard_offer_bitmap(void *data,size_t bytes,uint64_t revision) {
  if (!data || bytes < 40 || bytes > CLIPBOARD_BITMAP_LIMIT || bitmap || !image ||
      revision != clipboard_files.revision || !connect_guest()) return false;
  poll_guest();
  if (guest < 0 || host_formats) return false;
  Param format = number(FORMAT_BITMAP);
  if (call(REPORT_FORMATS,&format,1) < 0) return false;
  guest_formats = FORMAT_BITMAP;
  bitmap = data;
  bitmap_bytes = bytes;
  return true;
}
bool clipboard_has_text(void) {
  if (image || *clipboard_files.path) return (host_formats & FORMAT_TEXT) != 0;
  /* 主機是否有文字由 VirtualBox 當下的分享模式及剪貼簿決定。 */
  return local || (host_formats & FORMAT_TEXT) || clipboard_guest_available();
}
static bool clipboard_write(const char *text,bool history) {
  if (!text || !*text) return false;
  if (!local) local = malloc(CLIPBOARD_CAPACITY);
  if (!local) return false;
  clear_image();
  clipboard_clear_files();
  explicit_bzero(local, CLIPBOARD_CAPACITY);
  clipboard_append(local, CLIPBOARD_CAPACITY, text);
  recalled = false;
  shareable_text = history;
  if (history) remember(local);
  if (!*local) return false;
  if (linux_host_fullscreen_supported()) {
    send_frame((char)HOST_CLIPBOARD_FRAME,local);
    return true;
  }
  if (!connect_guest()) return true;
  poll_guest();
  if (guest < 0) return true;
  host_formats = 0;
  Param format = number(FORMAT_TEXT);
  guest_formats = call(REPORT_FORMATS, &format, 1) >= 0 ? FORMAT_TEXT : 0;
  return true;
}
bool clipboard_copy(const char *text) { return clipboard_write(text,true); }
bool clipboard_copy_private(const char *text) { return clipboard_write(text,false); }
bool clipboard_copy_formatted(enum ClipboardFormat format,const char *packet) {
  if (format != CLIP_GRID && format != CLIP_OFFICE) return false;
  // 首行為編輯器的 JSON，換行後為可分享的純文字。
  const char *end = packet ? strchr(packet,'\n') : NULL;
  if (!end || end-packet < 2 || end-packet > 512*1024 || packet[0]!='{' ||
      end[-1]!='}' || !end[1] || strlen(end+1)>=CLIPBOARD_CAPACITY) return false;
  size_t n = (size_t)(end-packet);
  char *data = malloc(n+3);
  if (!data) return false;
  data[0] = (char)format;
  data[1] = '\n';
  memcpy(data+2,packet,n);
  data[n+2] = 0;
  if (!clipboard_copy(end+1)) {
    explicit_bzero(data,n+2);
    free(data);
    return false;
  }
  formatted = data;
  return true;
}
const char *clipboard_formatted(enum ClipboardFormat format,uint64_t revision) {
  return revision && revision == clipboard_files.revision && formatted && formatted[0] == (char)format ? formatted : NULL;
}
bool clipboard_history_restore(size_t index) {
  const char *text = clipboard_history_text(index);
  if (!text) return false;
  recalled = clipboard_copy(text);
  return recalled;
}
static const struct { const char *id,*text; } separators[CLIP_SEPARATOR_COUNT]={
  [CLIP_LINE]={"line","\n"}, [CLIP_PARAGRAPH]={"paragraph","\n\n"}, [CLIP_TAB]={"tab","\t"},
  [CLIP_SPACE]={"space"," "}, [CLIP_COMMA]={"comma",", "}, [CLIP_NONE]={"none",""}
};
const char *clipboard_separator(enum ClipboardSeparator separator) {
  return (unsigned)separator<CLIP_SEPARATOR_COUNT ? separators[separator].text : NULL;
}
const char *clipboard_separator_id(enum ClipboardSeparator separator) {
  return (unsigned)separator<CLIP_SEPARATOR_COUNT ? separators[separator].id : NULL;
}
/* 先核對整批長度和版本，避免複製半筆文字或使用已重排的索引。 */
bool clipboard_history_snapshot(const size_t *indices,size_t count,uint64_t revision,
                                enum ClipboardSeparator separator,char out[CLIPBOARD_CAPACITY]) {
  const char *glue=clipboard_separator(separator);
  if (!glue || !out || !history_enabled) return false;
  if (!indices || !count || count>history_count || revision!=history_revision) return false;
  size_t bytes=(count-1)*strlen(glue);
  for (size_t i=0;i<count;++i) {
    const char *text=clipboard_history_text(indices[i]);
    if (!text || (bytes+=strlen(text))>=CLIPBOARD_CAPACITY) return false;
  }
  char *end=out;
  for (size_t i=0;i<count;++i) {
    if (i) end=stpcpy(end,glue);
    end=stpcpy(end,history[indices[i]]);
  }
  return true;
}
bool clipboard_history_join(const size_t *indices,size_t count,uint64_t revision,enum ClipboardSeparator separator) {
  if (!clipboard_separator(separator) || !history_enabled) return false;
  if (indices && count==1 && revision==history_revision) return clipboard_history_restore(indices[0]);
  char joined[CLIPBOARD_CAPACITY];
  if (!clipboard_history_snapshot(indices,count,revision,separator,joined)) return false;
  bool ok=clipboard_copy(joined);
  explicit_bzero(joined,strlen(joined));
  if (ok) recalled=true;
  return ok;
}
static bool paste_host(char text[CLIPBOARD_CAPACITY]) {
  char wide[CLIPBOARD_CAPACITY * 2];
  Param args[] = {number(FORMAT_TEXT), buffer(wide, sizeof wide, true), number(0)};
  if (call(READ_DATA, args, 3) < 0) return false;
  size_t bytes = args[2].u.value32;
  if (bytes < 2 || bytes > sizeof wide || bytes % 2) return false;
  size_t n = convert(text, CLIPBOARD_CAPACITY - 1, wide, bytes, "UTF-8", "UTF-16LE");
  explicit_bzero(wide, bytes);
  text[n] = 0;
  return n && *text;
}
bool clipboard_paste(char text[CLIPBOARD_CAPACITY]) {
  return clipboard_paste_versioned(text,NULL);
}
bool clipboard_paste_versioned(char text[CLIPBOARD_CAPACITY],uint64_t *revision) {
  // 共用剪貼簿回傳的文字沒有本機來源，即使內容相同也不沿用本機複製座標。
  if (revision) *revision = 0;
  bool media = image || *clipboard_files.path;
  bool first = guest < 0;
  if (connect_guest()) {
    poll_guest();
    bool host_text = (host_formats & FORMAT_TEXT) != 0;
    bool new_text = media ? host_text : first || host_text || !guest_formats || !local;
    if (guest >= 0 && !recalled && new_text && paste_host(text)) {
      if (media) {
        clear_image();
        clipboard_clear_files();
      }
      return true;
    }
  }
  if (!local || !*local) return false;
  memcpy(text, local, strlen(local) + 1);
  if (revision) *revision = clipboard_files.revision;
  return true;
}
void clipboard_clear(void) {
  clear_text();
  if (guest >= 0) close(guest);
  guest = -1;
  clear_image();
  clipboard_clear_files();
  clipboard_history_clear();
}
void clipboard_append(char *dst, size_t capacity, const char *text) {
  size_t used = strlen(dst);
  while (*text) {
    unsigned char c = *text;
    size_t n = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
    if ((c < 32 && c != '\n' && c != '\t') || c == 127) {
      if (c == '\r' && text[1] != '\n') {
        if (used + 1 >= capacity) break;
        dst[used++] = '\n';
      }
      ++text;
      continue;
    }
    if ((n > 1 && c < 0xc2) || c > 0xf4) {
      ++text;
      continue;
    }
    size_t i = 1;
    while (i < n && ((unsigned char)text[i] & 0xc0) == 0x80) ++i;
    if (i != n) {
      text += i;
      continue;
    }
    unsigned char second = n > 1 ? (unsigned char)text[1] : 0;
    if ((c == 0xe0 && second < 0xa0) || (c == 0xed && second >= 0xa0) ||
        (c == 0xf0 && second < 0x90) || (c == 0xf4 && second >= 0x90)) {
      text += n;
      continue;
    }
    if (used + n >= capacity) break;
    memcpy(dst + used, text, n);
    used += n;
    text += n;
  }
  dst[used] = 0;
}

// V2 請求識別碼後接三位序號、五位 UTF-8 位元組數及類型。結尾序號等於資料段數。
enum { SHARE_TICKET = 39, SHARE_HEADER = SHARE_TICKET + 9 };
static void share_part(char *packet,unsigned sequence,char tag,size_t bytes) {
  char fields[9];
  if (snprintf(fields,sizeof fields,"%03u%05zu",sequence,bytes)!=8) return;
  memcpy(packet+SHARE_TICKET,fields,8);
  packet[SHARE_HEADER-1]=tag;
  packet[SHARE_HEADER+bytes]=0;
  send_frame((char)HOST_SHARE_FRAME,packet);
}

const char *clipboard_share_text(void) {
  return shareable_text && local && *local ? local : NULL;
}
void clipboard_share_snapshot(const char *ticket) {
  if (!ticket || strlen(ticket)!=SHARE_TICKET || strncmp(ticket,"V2:",3) ||
      strspn(ticket+3,"0123456789ABCDEF-")!=36) return;
  char packet[CLIPBOARD_CAPACITY];
  memcpy(packet,ticket,SHARE_TICKET);
  unsigned sequence=0;
  const size_t chunk = 16320;
  const struct ClipboardFiles *files = &clipboard_files;
  bool ok = false;
  if (image || (shareable_text && local && *local)) {
    const char *data = image ? image : local;
    size_t length = image ? image_bytes : strlen(local);
    while (length) {
      size_t n = length < chunk ? length : chunk;
      while (n && n < length && ((unsigned char)data[n] & 0xc0)==0x80) --n;
      if (!n) break;
      memcpy(packet+SHARE_HEADER,data,n);
      share_part(packet,sequence++,image ? 'P' : 'T',n);
      data+=n;
      length-=n;
    }
    ok = !length;
  } else if (*files->path && files->group.count>=0 && files->group.count<=256) {
    int count=files->group.count ? files->group.count : 1;
    ok=true;
    for (int i=0;i<count;++i) {
      const char *name=files->group.count ? files->group.names[i] : "";
      int n=snprintf(packet+SHARE_HEADER,CLIPBOARD_PATH_CAPACITY,"%s%s%s",files->path,
                     *name && strcmp(files->path,"/") ? "/" : "",name);
      if (n<=0 || n>=CLIPBOARD_PATH_CAPACITY) { ok=false; break; }
      share_part(packet,sequence++,'F',(size_t)n);
    }
  }
  share_part(packet,sequence,ok ? 'E' : 'X',0);
  explicit_bzero(packet,sizeof packet);
}
