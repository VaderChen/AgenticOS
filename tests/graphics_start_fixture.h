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
  while (graphics_starting()) {
    struct pollfd event = {graphics_event_fd(), POLLIN, 0};
    int ready = poll(&event, 1, (int)graphics_event_wait(graphics_test_now(), 5000, true));
    if (ready < 0 && errno == EINTR) continue;
    assert(ready >= 0);
    graphics_event_poll(graphics_test_now(), event.revents, true);
  }
  assert(graphics_device());
}
