#pragma once
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define DMA_FOURCC(a,b,c,d) ((uint32_t)(a) | (uint32_t)(b)<<8 | (uint32_t)(c)<<16 | (uint32_t)(d)<<24)
enum {
  DMA_XRGB8888 = DMA_FOURCC('X','R','2','4'), DMA_ARGB8888 = DMA_FOURCC('A','R','2','4'),
  DMA_XBGR8888 = DMA_FOURCC('X','B','2','4'), DMA_ABGR8888 = DMA_FOURCC('A','B','2','4')
};
struct DmaFrame {
  uint64_t modifier;
  uint32_t width, height, format, stride, offset, render_minor;
};
_Static_assert(sizeof(struct DmaFrame) == 32, "DMA-BUF frame ABI");

static inline int dma_rgb_format(uint32_t format) {
  return format == DMA_XRGB8888 || format == DMA_ARGB8888 ||
         format == DMA_XBGR8888 || format == DMA_ABGR8888;
}

static inline int dma_frame_valid(const struct DmaFrame *f) {
  return f->width && f->width <= 2048 && f->height && f->height <= 2048 &&
         f->width*f->height <= 1920*1200 && dma_rgb_format(f->format) &&
         f->stride >= f->width*4 && f->stride <= 1024*1024 &&
         f->modifier != 0x00ffffffffffffffULL && f->render_minor < 256;
}

static inline ssize_t dma_send_fd(int socket, struct iovec *parts, size_t count, int fd, int flags) {
  union { struct cmsghdr align; unsigned char data[CMSG_SPACE(sizeof(int))]; } c = {0};
  struct msghdr msg = {.msg_iov=parts,.msg_iovlen=count,.msg_control=c.data,.msg_controllen=sizeof c.data};
  struct cmsghdr *header = CMSG_FIRSTHDR(&msg);
  header->cmsg_level = SOL_SOCKET;
  header->cmsg_type = SCM_RIGHTS;
  header->cmsg_len = CMSG_LEN(sizeof fd);
  memcpy(CMSG_DATA(header), &fd, sizeof fd);
  ssize_t n;
  do { n = sendmsg(socket, &msg, MSG_NOSIGNAL | flags); } while (n < 0 && errno == EINTR);
  return n;
}

/* 只保留一個描述元。無效或截斷的控制訊息會關閉收到的所有描述元。 */
static inline ssize_t dma_recv_fd(int socket, void *data, size_t bytes, int flags, int *fd) {
  union { struct cmsghdr align; unsigned char data[CMSG_SPACE(4*sizeof(int))]; } c;
  struct iovec part = {data,bytes};
  struct msghdr msg = {.msg_iov=&part,.msg_iovlen=1,.msg_control=c.data,.msg_controllen=sizeof c.data};
  ssize_t n = recvmsg(socket, &msg, MSG_CMSG_CLOEXEC | flags);
  if (n <= 0) return n;
  int received = -1;
  int invalid = msg.msg_flags & (MSG_CTRUNC | MSG_TRUNC);
  for (size_t at = 0; at + sizeof(struct cmsghdr) <= msg.msg_controllen;) {
    const struct cmsghdr *h = (const struct cmsghdr *)(c.data+at);
    if (h->cmsg_len < CMSG_LEN(0) || h->cmsg_len > msg.msg_controllen-at) { invalid = 1; break; }
    at += CMSG_ALIGN(h->cmsg_len);
    if (h->cmsg_level != SOL_SOCKET || h->cmsg_type != SCM_RIGHTS) continue;
    size_t length = (h->cmsg_len - CMSG_LEN(0))/sizeof(int);
    for (size_t i = 0; i < length; ++i) {
      int next;
      memcpy(&next, CMSG_DATA(h)+i*sizeof next, sizeof next);
      if (received < 0) received = next;
      else { close(next); invalid = 1; }
    }
  }
  if (received >= 0) {
    if (*fd >= 0) invalid = 1;
    if (invalid) close(received);
    else *fd = received;
  }
  if (!invalid) return n;
  errno = EPROTO;
  return -1;
}
