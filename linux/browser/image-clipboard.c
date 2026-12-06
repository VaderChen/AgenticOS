#define _GNU_SOURCE
#include "image-clipboard.h"
#include "image-wire.h"
#include "../clipboard.h"
#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

enum { IO_QUANTUM = 128*1024, IMAGE_WAIT_MS = 5000, SELECTION_LEASE_MS = 6000 };
_Static_assert(IMAGE_MAX_BYTES == CLIPBOARD_IMAGE_LIMIT/4*3,"Chrome PNG limit must match the system clipboard");
static const char base64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static struct {
  int fd;
  bool ready, ignore;
  uint8_t operation;
  uint64_t revision, deadline, offered_until;
  uint8_t request[IMAGE_HEADER_BYTES], reply[IMAGE_HEADER_BYTES];
  uint8_t *data;
  size_t length, sent, received, read_header;
} channel = {.fd=-1};

static int digit(unsigned char ch) {
  if (ch >= 'A' && ch <= 'Z') return ch-'A';
  if (ch >= 'a' && ch <= 'z') return ch-'a'+26;
  if (ch >= '0' && ch <= '9') return ch-'0'+52;
  return ch == '+' ? 62 : ch == '/' ? 63 : -1;
}
static uint8_t *decode_png(const char *encoded,size_t bytes,size_t *length) {
  if (bytes < 4 || bytes > CLIPBOARD_IMAGE_LIMIT || bytes%4) return NULL;
  size_t padding = encoded[bytes-1] == '=' ? 1+(encoded[bytes-2] == '=') : 0;
  *length = bytes/4*3-padding;
  uint8_t *data = malloc(*length), *p = data;
  if (!data) return NULL;
  for (size_t n = 0; n < bytes; n += 4) {
    int a = digit(encoded[n]), b = digit(encoded[n+1]);
    bool last = n+4 == bytes;
    int c = last && padding == 2 ? 0 : digit(encoded[n+2]);
    int d = last && padding ? 0 : digit(encoded[n+3]);
    if ((a|b|c|d) < 0) break;
    *p++ = (a << 2) | (b >> 4);
    if (!last || padding < 2) *p++ = (b << 4) | (c >> 2);
    if (!last || !padding) *p++ = (c << 6) | d;
  }
  if (p == data+*length && image_wire_png(data,*length)) return data;
  explicit_bzero(data,*length);
  free(data);
  return NULL;
}
static bool store_png(const uint8_t *data,size_t length) {
  if (!image_wire_png(data,length)) return false;
  size_t bytes = (length+2)/3*4;
  char *encoded = malloc(bytes+1);
  if (!encoded) return false;
  char *out = encoded;
  for (size_t n = 0; n < length; n += 3) {
    unsigned a = data[n], b = n+1 < length ? data[n+1] : 0, c = n+2 < length ? data[n+2] : 0;
    *out++ = base64[a >> 2];
    *out++ = base64[(a & 3) << 4 | b >> 4];
    *out++ = n+1 < length ? base64[(b & 15) << 2 | c >> 6] : '=';
    *out++ = n+2 < length ? base64[c & 63] : '=';
  }
  *out = 0;
  if (clipboard_take_image(encoded,bytes)) return true;
  explicit_bzero(encoded,bytes);
  free(encoded);
  return false;
}

static void erase_data(void) {
  if (channel.data) {
    explicit_bzero(channel.data,channel.length);
    free(channel.data);
  }
  channel.data = NULL;
  channel.length = 0;
}
static void finish_operation(void) {
  erase_data();
  channel.operation = 0;
  channel.sent = channel.received = channel.read_header = 0;
  channel.ignore = false;
}
void browser_image_close(void) {
  if (channel.fd >= 0) close(channel.fd);
  finish_operation();
  channel.fd = -1;
  channel.ready = false;
  channel.offered_until = 0;
}
void browser_image_attach(int fd) {
  browser_image_close();
  channel.fd = fd;
}
int browser_image_fd(void) { return channel.fd; }
short browser_image_events(void) {
  bool sending = channel.operation && channel.sent < IMAGE_HEADER_BYTES+channel.length &&
                 (channel.operation == IMAGE_PUT || channel.sent < IMAGE_HEADER_BYTES);
  return POLLIN | (sending ? POLLOUT : 0);
}
bool browser_image_available(void) { return channel.ready; }
bool browser_image_importing(void) { return channel.operation == IMAGE_GET; }
bool browser_image_pasting(void) { return channel.operation == IMAGE_PUT; }

static void begin(uint8_t opcode,uint64_t now) {
  image_wire_header(channel.request,opcode,(uint32_t)channel.length);
  channel.operation = opcode;
  channel.ignore = false;
  channel.deadline = now+IMAGE_WAIT_MS;
  channel.revision = clipboard_files.revision;
}
bool browser_image_import(uint64_t now) {
  if (!channel.ready || channel.operation) return false;
  begin(IMAGE_GET,now);
  return true;
}
bool browser_image_paste(uint64_t now) {
  if (!channel.ready || channel.operation) return false;
  size_t bytes;
  const char *encoded = clipboard_image(&bytes);
  if (!encoded) return false;
  size_t png_size;
  channel.data = decode_png(encoded,bytes,&png_size);
  if (!channel.data) return false;
  channel.length = png_size;
  begin(IMAGE_PUT,now);
  return true;
}
static void clear_offer(uint64_t now) {
  bool offered = now < channel.offered_until;
  channel.offered_until = 0;
  if (!offered) return;
  uint8_t request[IMAGE_HEADER_BYTES];
  image_wire_header(request,IMAGE_CLEAR,0);
  ssize_t count;
  do count = send(channel.fd,request,sizeof request,MSG_DONTWAIT | MSG_NOSIGNAL);
  while (count < 0 && errno == EINTR);
  if (count != sizeof request) browser_image_close();
}
void browser_image_invalidate(uint64_t now) {
  channel.ignore = true;
  /* 有內文待送時保留訊框順序，在確認回來後立刻撤回。 */
  if (channel.operation != IMAGE_PUT && (!channel.sent || channel.sent >= IMAGE_HEADER_BYTES))
    clear_offer(now);
}
void browser_image_revoke(uint64_t now) {
  if (channel.operation == IMAGE_PUT) {
    if (channel.sent) {
      browser_image_close();
      return;
    }
    finish_operation();
  }
  browser_image_invalidate(now);
}
static enum BrowserImageResult failure(void) {
  enum BrowserImageResult result = BROWSER_IMAGE_READY;
  if (!channel.ignore && channel.operation)
    result = channel.operation == IMAGE_GET ? BROWSER_IMAGE_IMPORT_FAILED : BROWSER_IMAGE_PASTE_FAILED;
  browser_image_close();
  return result;
}

/* 每次只處理一段資料，讓繪圖和實體輸入在大型圖片傳輸期間照常運作。 */
static int block_io(bool writing,uint8_t *data,size_t length,size_t *offset) {
  if (*offset == length) return 1;
  size_t count = length-*offset;
  if (count > IO_QUANTUM) count = IO_QUANTUM;
  ssize_t moved;
  do {
    if (writing) moved = send(channel.fd,data+*offset,count,MSG_DONTWAIT | MSG_NOSIGNAL);
    else moved = recv(channel.fd,data+*offset,count,MSG_DONTWAIT);
  } while (moved < 0 && errno == EINTR);
  if (moved < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
  if (moved <= 0) return -1;
  *offset += (size_t)moved;
  return *offset == length;
}
static int write_request(void) {
  if (channel.sent < IMAGE_HEADER_BYTES) {
    int state = block_io(true,channel.request,IMAGE_HEADER_BYTES,&channel.sent);
    if (state <= 0) return state;
  }
  if (channel.operation != IMAGE_PUT) return 1;
  size_t offset = channel.sent-IMAGE_HEADER_BYTES;
  int state = block_io(true,channel.data,channel.length,&offset);
  channel.sent = offset+IMAGE_HEADER_BYTES;
  return state;
}
enum BrowserImageResult browser_image_poll(uint64_t now,bool foreground) {
  if (channel.fd < 0) return BROWSER_IMAGE_UNCHANGED;
  if (!foreground || ((channel.operation || channel.offered_until) &&
                      clipboard_files.revision != channel.revision)) browser_image_invalidate(now);
  if (channel.fd < 0) return BROWSER_IMAGE_READY;
  if (channel.operation && now >= channel.deadline) return failure();
  if (channel.operation) {
    int state = write_request();
    if (state < 0) return failure();
    if (!state) return BROWSER_IMAGE_UNCHANGED;
  }
  if (channel.read_header < IMAGE_HEADER_BYTES) {
    int state = block_io(false,channel.reply,IMAGE_HEADER_BYTES,&channel.read_header);
    if (state < 0) return failure();
    if (!state) return BROWSER_IMAGE_UNCHANGED;
  }
  uint8_t opcode = channel.reply[0];
  size_t length = image_wire_u32(channel.reply+1);
  if (!channel.ready && opcode == IMAGE_READY && !length) {
    channel.ready = true;
    finish_operation();
    return BROWSER_IMAGE_READY;
  }
  bool accept = foreground && !channel.ignore && clipboard_files.revision == channel.revision;
  enum BrowserImageResult result = BROWSER_IMAGE_UNCHANGED;
  if (opcode == IMAGE_EMPTY && !length && channel.operation) {
    if (accept)
      result = channel.operation == IMAGE_GET ? BROWSER_IMAGE_IMPORT_FAILED : BROWSER_IMAGE_PASTE_FAILED;
  } else if (opcode == IMAGE_ACK && !length && channel.operation == IMAGE_PUT) {
    channel.offered_until = now+SELECTION_LEASE_MS;
    if (accept) result = BROWSER_IMAGE_PASTE_READY;
    else clear_offer(now);
  } else if (opcode == IMAGE_DATA && length && length <= IMAGE_MAX_BYTES && channel.operation == IMAGE_GET) {
    if (!channel.data) {
      channel.data = malloc(length);
      if (!channel.data) return failure();
      channel.length = length;
    }
    int state = block_io(false,channel.data,length,&channel.received);
    if (state < 0) return failure();
    if (!state) return BROWSER_IMAGE_UNCHANGED;
    if (accept)
      result = store_png(channel.data,length) ? BROWSER_IMAGE_IMPORTED : BROWSER_IMAGE_IMPORT_FAILED;
  } else return failure();
  finish_operation();
  /* 即使使用者取消，仍須重繪工具列以清除圓環。 */
  return result == BROWSER_IMAGE_UNCHANGED ? BROWSER_IMAGE_READY : result;
}
