#pragma once
#include "../linux/graphics/client.h"
#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <time.h>

static inline uint64_t graphics_test_now(void) {
  struct timespec time;
  assert(!clock_gettime(CLOCK_MONOTONIC, &time));
  return (uint64_t)time.tv_sec * 1000 + (uint64_t)time.tv_nsec / 1000000;
}

static inline void graphics_test_start(unsigned sw, unsigned sh, unsigned dw, unsigned dh) {
  assert(graphics_start(sw, sh, dw, dh, graphics_test_now()));
  for (int fd; (fd = graphics_start_fd()) >= 0;) {
    struct pollfd event = {fd, POLLIN, 0};
    int ready = poll(&event, 1, (int)graphics_start_wait(graphics_test_now(), 5000));
    if (ready < 0 && errno == EINTR) continue;
    assert(ready >= 0);
    graphics_start_poll(graphics_test_now(), event.revents);
  }
  assert(graphics_device());
}
