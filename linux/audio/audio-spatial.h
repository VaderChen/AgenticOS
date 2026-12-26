#ifndef AGENTICOS_AUDIO_SPATIAL_H
#define AGENTICOS_AUDIO_SPATIAL_H

#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* 回傳固定字串，可安全作為啟動參數及音訊濾波器名稱。 */
static inline char *audio_spatial_profile(void) {
  int fd = open("/etc/alsa/conf.d/99-agenticos-spatial.conf",O_RDONLY|O_CLOEXEC|O_NONBLOCK|O_NOFOLLOW);
  if (fd < 0) return NULL;
  struct stat st;
  static const char marker[] = "# AgenticOS HRTF ";
  char mode[sizeof marker + 9];
  ssize_t n = fstat(fd,&st) == 0 && S_ISREG(st.st_mode) && st.st_uid == 0 && !(st.st_mode&022) ?
    read(fd,mode,sizeof mode) : -1;
  close(fd);
  const size_t prefix = sizeof marker-1;
  if (n <= (ssize_t)prefix || memcmp(mode,marker,prefix)) return NULL;
  if (n >= (ssize_t)(prefix+9) && !memcmp(mode+prefix,"standard\n",9)) return "standard";
  if (n >= (ssize_t)(prefix+6) && !memcmp(mode+prefix,"large\n",6)) return "large";
  return NULL;
}

#endif
