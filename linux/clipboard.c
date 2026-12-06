#define _GNU_SOURCE
#include "clipboard.h"
#include <fcntl.h>
#include <iconv.h>
#include <linux/vboxguest.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* VirtualBox 共用剪貼簿 HGCM 協定。只交換純文字。 */
enum {
  HOST_READ = 2, HOST_FORMATS = 3, FORMAT_TEXT = 1,
  REPORT_FORMATS = 2, READ_TEXT = 3, WRITE_TEXT = 4, PEEK = 8, GET = 10
};
typedef struct vmmdev_hgcm_function_parameter64 Param;
static char *local;
struct ClipboardFiles clipboard_files;
static char *image;
static size_t image_bytes;
static int guest = -1;
static uint32_t client;
static bool host_text, guest_offer, recalled;
static char *history[CLIPBOARD_HISTORY_LIMIT];
static size_t history_count;
static uint64_t history_revision;
static bool history_enabled;

bool clipboard_history_enabled(void) { return history_enabled; }
uint64_t clipboard_history_revision(void) { return history_revision; }
size_t clipboard_history_count(void) { return history_count; }
const char *clipboard_history_text(size_t index) { return index < history_count ? history[index] : NULL; }

static void discard_history(char *text) {
  explicit_bzero(text, strlen(text)+1);
  free(text);
}
void clipboard_history_remove(size_t index) {
  if (index >= history_count) return;
  discard_history(history[index]);
  --history_count;
  memmove(history+index,history+index+1,(history_count-index)*sizeof history[0]);
  history[history_count] = NULL;
  ++history_revision;
}
void clipboard_history_clear(void) {
  if (!history_count) return;
  for (size_t i = 0; i < history_count; ++i) discard_history(history[i]);
  memset(history,0,sizeof history);
  history_count = 0;
  ++history_revision;
}
void clipboard_history_enable(bool enabled) {
  if (enabled == history_enabled) return;
  history_enabled = enabled;
  if (!enabled) clipboard_history_clear();
  ++history_revision;
}
static void remember(const char *text) {
  if (!history_enabled || !*text) return;
  size_t index = 0;
  while (index < history_count && strcmp(history[index],text)) ++index;
  if (index == 0 && history_count) return;
  char *entry = index < history_count ? history[index] : strdup(text);
  if (!entry) return;
  if (index == history_count) {
    if (history_count < CLIPBOARD_HISTORY_LIMIT) ++history_count;
    else {
      --index;
      discard_history(history[index]);
    }
  }
  memmove(history+1,history,index*sizeof history[0]);
  history[0] = entry;
  ++history_revision;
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
static void serve_text(unsigned format) {
  if (format != FORMAT_TEXT || !guest_offer || !local) {
    Param args[] = {number(format), buffer(NULL, 0, false)};
    call(WRITE_TEXT, args, 2);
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
  call(WRITE_TEXT, args, 2);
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
      host_text = guest_offer = false;
      break;
    }
    Param data[] = {number(message), number(0)};
    if (call(GET, data, 2) < 0) break;
    if (message == HOST_FORMATS) {
      host_text = (data[1].u.value32 & FORMAT_TEXT) != 0;
      recalled = false;
    }
    if (message == HOST_READ) serve_text(data[1].u.value32);
  }
}
void clipboard_poll(void) {
  if (guest_offer || (guest >= 0 && (image || *clipboard_files.path))) poll_guest();
}
void clipboard_clear_files(void) {
  uint64_t revision = clipboard_files.revision+1;
  for (int i = 0; i < clipboard_files.group.count; ++i)
    discard_history(clipboard_files.group.names[i]);
  free(clipboard_files.group.names);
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
}
static void clear_text(void) {
  if (guest >= 0 && guest_offer) {
    Param empty = number(0);
    call(REPORT_FORMATS,&empty,1);
  }
  if (local) {
    explicit_bzero(local,CLIPBOARD_CAPACITY);
    free(local);
    local = NULL;
  }
  host_text = guest_offer = recalled = false;
}
void clipboard_begin_files(void) {
  clear_text();
  clear_image();
  clipboard_clear_files();
}
bool clipboard_take_image(char *encoded,size_t bytes) {
  if (!encoded || bytes < 16 || bytes > 4*1024*1024-2048 || bytes%4 ||
      strncmp(encoded,"iVBORw0KGgo",11) || strlen(encoded) != bytes) return false;
  size_t body = strspn(encoded,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/");
  if (bytes-body > 2 || strspn(encoded+body,"=") != bytes-body) return false;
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
bool clipboard_has_text(void) {
  if (image || *clipboard_files.path) return host_text;
  /* 主機是否有文字由 VirtualBox 當下的分享模式及剪貼簿決定。 */
  return local || host_text || guest >= 0 ||
         access("/dev/vboxuser", F_OK) == 0;
}
void clipboard_copy(const char *text) {
  if (!text || !*text) return;
  if (!local) local = malloc(CLIPBOARD_CAPACITY);
  if (!local) return;
  clear_image();
  clipboard_clear_files();
  explicit_bzero(local, CLIPBOARD_CAPACITY);
  clipboard_append(local, CLIPBOARD_CAPACITY, text);
  recalled = false;
  remember(local);
  if (!*local || !connect_guest()) return;
  poll_guest();
  if (guest < 0) return;
  host_text = false;
  Param format = number(FORMAT_TEXT);
  guest_offer = call(REPORT_FORMATS, &format, 1) >= 0;
}
bool clipboard_history_restore(size_t index) {
  const char *text = clipboard_history_text(index);
  if (!text) return false;
  clipboard_copy(text);
  recalled = local != NULL;
  return recalled;
}
static bool paste_host(char text[CLIPBOARD_CAPACITY]) {
  char wide[CLIPBOARD_CAPACITY * 2];
  Param args[] = {number(FORMAT_TEXT), buffer(wide, sizeof wide, true), number(0)};
  if (call(READ_TEXT, args, 3) < 0) return false;
  size_t bytes = args[2].u.value32;
  if (bytes < 2 || bytes > sizeof wide || bytes % 2) return false;
  size_t n = convert(text, CLIPBOARD_CAPACITY - 1, wide, bytes, "UTF-8", "UTF-16LE");
  explicit_bzero(wide, bytes);
  text[n] = 0;
  return n && *text;
}
bool clipboard_paste(char text[CLIPBOARD_CAPACITY]) {
  bool media = image || *clipboard_files.path;
  bool first = guest < 0;
  if (connect_guest()) {
    poll_guest();
    bool new_text = media ? host_text : first || host_text || !guest_offer || !local;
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
