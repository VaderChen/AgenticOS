#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <poll.h>
#include <sound/asound.h>
#include <sys/ioctl.h>
#include <unistd.h>

static short notice;
static int volume = 40;
static unsigned reads, writes;
static int mixer_poll(struct pollfd *fds, nfds_t n, int timeout) {
  assert(n == 1 && timeout == 0);
  fds[0].revents = notice;
  return notice != 0;
}
static ssize_t mixer_read(int fd, void *buf, size_t size) {
  (void)fd; (void)buf;
  assert(notice == POLLIN && size >= sizeof(struct snd_ctl_event));
  notice = 0;
  return sizeof(struct snd_ctl_event);
}
static int mixer_ioctl(int fd, unsigned long op, void *arg) {
  (void)fd;
  struct snd_ctl_elem_value *v = arg;
  if (op == SNDRV_CTL_IOCTL_ELEM_READ) {
    ++reads;
    v->value.integer.value[0] = volume;
  } else {
    assert(op == SNDRV_CTL_IOCTL_ELEM_WRITE);
    ++writes;
    volume = v->value.integer.value[0];
  }
  return 0;
}
#define poll mixer_poll
#define read mixer_read
#define ioctl mixer_ioctl
#include "../linux/audio/audio-control.c"
#undef ioctl
#undef read
#undef poll

int main(void) {
  int pipefd[2];
  assert(!pipe(pipefd)); mixer = pipefd[0];
  subscribed = true; count = 1;
  controls[0].info.type = SNDRV_CTL_ELEM_TYPE_INTEGER;
  controls[0].info.count = 1; controls[0].high = 100;
  assert(linux_volume_sample(0) == 40 && reads == 1);
  assert(linux_volume_sample(1000) == 40 && reads == 1);
  volume = 55; notice = POLLIN;
  assert(linux_volume_sample(2000) == 55 && reads == 2);
  volume = 67;
  assert(linux_volume_sample(7000) == 67 && reads == 3);
  assert(linux_volume_set(25) && linux_volume_sample(7010) == 25);
  unsigned previous = writes;
  assert(linux_volume_set_muted(true) && linux_volume_status() == 0 && writes == previous+1);
  assert(linux_volume_set_muted(true) && writes == previous+1);
  assert(linux_volume_set_muted(false) && linux_volume_status() == 25 && writes == previous+2);
  assert(linux_volume_set_muted(false) && writes == previous+2);
  subscribed = false; volume = 81;
  assert(linux_volume_sample(7020) == 81);
  subscribed = true; notice = POLLHUP;
  assert(linux_volume_sample(7030) == -1 && mixer == -1);
  assert(linux_volume_status() == -1);
  close(pipefd[1]);
  puts("混音器事件、靜默變化、音量操作與拔除測試通過");
}
