#pragma once
#include "protocol.h"
#include <errno.h>
#include <sys/uio.h>
#include <unistd.h>

enum WebIo { WEB_IO_WAIT, WEB_IO_DONE, WEB_IO_ERROR };

/* 串流可在標頭或內容的任何位元組暫停。呼叫端只在資料可用時繼續。 */
static inline enum WebIo web_read_part(int fd, void *target, size_t size, size_t *used) {
  ssize_t n;
  do {
    n = read(fd, (uint8_t *)target + *used, size - *used);
  } while (n < 0 && errno == EINTR);
  if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
    return WEB_IO_WAIT;
  if (n <= 0)
    return WEB_IO_ERROR;
  *used += (size_t)n;
  return *used == size ? WEB_IO_DONE : WEB_IO_WAIT;
}

struct WebOutput {
  uint8_t header[sizeof(struct WebPacket) + WEB_RLE_DELTA_HEADER * sizeof(uint32_t)];
  size_t header_used, header_bytes;
  const uint8_t *body;
  size_t remaining;
};

/* 同一入口支援原生 socket 與客體的 virtio-serial 字元裝置。 */
static inline enum WebIo web_write_part(int fd, struct WebOutput *out) {
  size_t header = out->header_bytes - out->header_used;
  struct iovec parts[2];
  int count = 0;
  if (header)
    parts[count++] = (struct iovec){out->header + out->header_used, header};
  if (out->remaining)
    parts[count++] = (struct iovec){(void *)out->body, out->remaining};
  if (!count)
    return WEB_IO_DONE;
  ssize_t n;
  do {
    n = writev(fd, parts, count);
  } while (n < 0 && errno == EINTR);
  if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
    return WEB_IO_WAIT;
  if (n <= 0)
    return WEB_IO_ERROR;
  size_t used = (size_t)n;
  if (used <= header) {
    out->header_used += used;
  } else {
    out->header_used += header;
    out->body += used - header;
    out->remaining -= used - header;
  }
  return out->header_used == out->header_bytes && !out->remaining ? WEB_IO_DONE : WEB_IO_WAIT;
}
