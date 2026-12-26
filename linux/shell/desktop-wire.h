#pragma once
#include "../../kernel/kernel.h"
#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* 常態只用內嵌緩衝。額外空間容納一份最大匯入封包及排隊中的互動訊息。 */
enum { WIRE_INLINE = 20000, WIRE_CHUNK = 32768, WIRE_BURST = 128 * 1024,
       WIRE_HEAP_LIMIT = APP_MANIFEST_LIMIT + 2 * 1024 * 1024 };
struct WireBlock {
  struct WireBlock *next;
  uint8_t *bytes;
  size_t capacity, start, end;
};
struct DesktopWire {
  struct WireBlock local, *head, *tail;
  size_t allocated;
  uint8_t bytes[WIRE_INLINE];
};

/* 先保留完整訊框所需的空間，失敗時不留下半個標頭。 */
static inline bool wire_enqueue(struct DesktopWire *q, const uint8_t *header, size_t h,
                                const char *body, size_t n) {
  size_t size = h+n;
  struct WireBlock *b = q->tail;
  if (!b || size > b->capacity-b->end) {
    if (!b && size <= sizeof q->bytes) {
      b = &q->local;
      *b = (struct WireBlock){.bytes=q->bytes,.capacity=sizeof q->bytes};
    } else {
      size_t capacity = size < WIRE_CHUNK ? WIRE_CHUNK : size;
      if (capacity > WIRE_HEAP_LIMIT-q->allocated) { errno=ENOBUFS; return false; }
      b = malloc(sizeof *b+capacity);
      if (!b) return false;
      *b = (struct WireBlock){.bytes=(uint8_t *)(b+1),.capacity=capacity};
      q->allocated += capacity;
    }
    if (q->tail) q->tail->next = b;
    else q->head = b;
    q->tail = b;
  }
  memcpy(b->bytes+b->end,header,h);
  memcpy(b->bytes+b->end+h,body,n);
  b->end += size;
  return true;
}

/* fd 必須為非阻塞。每輪同時限制位元組數和寫入次數，讓輸入及翻頁事件有機會執行。 */
static inline bool wire_flush(struct DesktopWire *q, int fd) {
  size_t budget = WIRE_BURST;
  for (unsigned i=0; q->head && budget && i<8; ++i) {
    struct WireBlock *b = q->head;
    size_t size = b->end-b->start;
    ssize_t n = write(fd,b->bytes+b->start,size < budget ? size : budget);
    if (n < 0 && errno == EINTR) continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return true;
    if (n <= 0) return false;
    b->start += (size_t)n;
    budget -= (size_t)n;
    if (b->start != b->end) continue;
    q->head = b->next;
    if (!q->head) q->tail = NULL;
    if (b != &q->local) {
      q->allocated -= b->capacity;
      free(b);
    }
  }
  return true;
}
static inline struct pollfd wire_waiter(const struct DesktopWire *q, int fd) {
  return (struct pollfd){q->head ? fd : -1,POLLOUT,0};
}
