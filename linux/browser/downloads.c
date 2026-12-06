/* Chrome 與桌面各用自己的帳號。客體只在桌面要求時傳送已完成的下載。 */
#define _GNU_SOURCE
#include <dirent.h>
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/xattr.h>
#include <unistd.h>

static const char signature[] = "AOSD1";
static const char identity_attr[] = "user.agenticos.chrome-download";
/* 固定長度的整數使用 little endian。name_length 為零時結束本批。 */
struct Download {
  uint64_t size, seconds, nanos, inode;
  uint32_t name_length, reserved;
};
_Static_assert(sizeof(struct Download) == 40,"下載訊息的欄位必須維持固定長度");

static bool read_full(int fd,void *output,size_t size) {
  char *out = output;
  while (size) {
    ssize_t bytes = read(fd,out,size);
    if (bytes < 0 && errno == EINTR) continue;
    if (bytes <= 0) return false;
    out += bytes;
    size -= (size_t)bytes;
  }
  return true;
}
static bool write_full(int fd,const void *input,size_t size) {
  const char *in = input;
  while (size) {
    ssize_t bytes = write(fd,in,size);
    if (bytes < 0 && errno == EINTR) continue;
    if (bytes <= 0) return false;
    in += bytes;
    size -= (size_t)bytes;
  }
  return true;
}
static bool complete_name(const char *name,size_t size) {
  if (!size || size > NAME_MAX || name[0] == '.') return false;
  static const char partial[] = ".crdownload";
  if (size >= sizeof partial-1 &&
      !memcmp(name+size-(sizeof partial-1),partial,sizeof partial-1)) return false;
  for (size_t i=0; i<size; ++i)
    if ((unsigned char)name[i] < 32 || name[i] == 127 || name[i] == '/' || name[i] == '\\')
      return false;
  return true;
}
static bool copy_bytes(int source,int sink,uint64_t remaining,bool *saved) {
  char block[64*1024];
  while (remaining) {
    size_t chunk = remaining < sizeof block ? (size_t)remaining : sizeof block;
    if (!read_full(source,block,chunk)) return false;
    if (*saved && !write_full(sink,block,chunk)) *saved = false;
    remaining -= chunk;
  }
  return true;
}
static bool offer_download(int directory,const char *name,size_t length) {
  int fd = openat(directory,name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd < 0) return true;
  struct stat before;
  bool ok = true;
  if (!fstat(fd,&before) && S_ISREG(before.st_mode) && before.st_size >= 0) {
    struct Download offer = {
      htole64((uint64_t)before.st_size),htole64((uint64_t)before.st_mtim.tv_sec),
      htole64((uint64_t)before.st_mtim.tv_nsec),htole64((uint64_t)before.st_ino),
      htole32((uint32_t)length),0,
    };
    char response;
    ok = write_full(1,&offer,sizeof offer) && write_full(1,name,length) && read_full(0,&response,1);
    if (ok && response == '1') {
      bool saved = true;
      struct stat after;
      ok = copy_bytes(fd,1,(uint64_t)before.st_size,&saved) && saved;
      char valid = !fstat(fd,&after) && after.st_size == before.st_size &&
                   after.st_mtim.tv_sec == before.st_mtim.tv_sec &&
                   after.st_mtim.tv_nsec == before.st_mtim.tv_nsec ? '1' : '0';
      ok = ok && write_full(1,&valid,1);
    } else if (ok && response != '0') ok = false;
  }
  close(fd);
  return ok;
}
static bool offer_downloads(const char *path) {
  int fd = open(path,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  if (fd < 0 && errno != ENOENT) return false;
  DIR *list = fd < 0 ? NULL : fdopendir(fd);
  if (fd >= 0 && !list) { close(fd); return false; }
  bool ok = write_full(1,signature,sizeof signature-1);
  if (list) {
    struct dirent *entry;
    while (ok && (entry = readdir(list))) {
      const char *name = entry->d_name;
      size_t length = strlen(name);
      if (complete_name(name,length)) ok = offer_download(fd,name,length);
    }
    closedir(list);
  }
  struct Download end = {0};
  return ok && write_full(1,&end,sizeof end);
}

static int open_child_directory(int parent,const char *name) {
  if (mkdirat(parent,name,0700) && errno != EEXIST) return -1;
  return openat(parent,name,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
}
static int import_directory(const char *home) {
  int root = open(home,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
  if (root < 0) return -1;
  int downloads = open_child_directory(root,"Downloads");
  close(root);
  if (downloads < 0) return -1;
  int chrome = open_child_directory(downloads,"Chrome");
  close(downloads);
  return chrome;
}
static bool previously_imported(int directory,const char *name,const struct Download *offer) {
  int fd = openat(directory,name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd < 0) return false;
  struct stat st;
  struct Download former;
  bool same = !fstat(fd,&st) && S_ISREG(st.st_mode) && (uint64_t)st.st_size == le64toh(offer->size) &&
              htole64((uint64_t)st.st_mtim.tv_sec) == offer->seconds &&
              htole64((uint64_t)st.st_mtim.tv_nsec) == offer->nanos &&
              fgetxattr(fd,identity_attr,&former,sizeof former) == sizeof former &&
              !memcmp(offer,&former,sizeof former);
  close(fd);
  return same;
}
static void numbered_name(char result[NAME_MAX+1],const char *name,unsigned index) {
  if (!index) { strcpy(result,name); return; }
  const char *extension = strrchr(name,'.');
  if (!extension || strlen(extension) > 48) extension = name+strlen(name);
  char suffix[16];
  int extra = snprintf(suffix,sizeof suffix," (%u)",index+1);
  int stem = (int)(extension-name), room = NAME_MAX-extra-(int)strlen(extension);
  if (stem > room) {
    stem = room;
    while (((unsigned char)name[stem]&0xc0) == 0x80) --stem;
  }
  snprintf(result,NAME_MAX+1,"%.*s%s%s",stem,name,suffix,extension);
}
/* 先找已匯入的版本，或挑出可用的檔名。禁止覆寫現有檔案。 */
static int destination(int directory,const char *name,const struct Download *offer,char result[NAME_MAX+1]) {
  for (unsigned index=0; index<1000; ++index) {
    numbered_name(result,name,index);
    struct stat st;
    if (fstatat(directory,result,&st,AT_SYMLINK_NOFOLLOW)) return errno == ENOENT ? 1 : -1;
    if (S_ISREG(st.st_mode) && previously_imported(directory,result,offer)) return 0;
  }
  return -1;
}
static bool space_available(int directory,uint64_t size) {
  struct statvfs storage;
  return !fstatvfs(directory,&storage) && storage.f_frsize &&
         size/storage.f_frsize+(size%storage.f_frsize!=0) <= storage.f_bavail;
}
static bool import_download(int directory,const char *name,const struct Download *offer,bool *complete) {
  char output[NAME_MAX+1], temporary[64];
  int choice = destination(directory,name,offer,output);
  uint64_t size = le64toh(offer->size);
  int fd = -1;
  if (choice == 1 && space_available(directory,size)) {
    snprintf(temporary,sizeof temporary,".agenticos-chrome-%ld",(long)getpid());
    fd = openat(directory,temporary,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
  }
  if (fd < 0) {
    if (choice) *complete = false;
    return write_full(0,"0",1);
  }
  bool saved = true;
  char valid;
  bool exchange = write_full(0,"1",1) && copy_bytes(0,fd,size,&saved) && read_full(0,&valid,1);
  if (exchange && saved && valid == '1') {
    struct timespec stamp[2] = {{.tv_nsec=UTIME_OMIT},
      {.tv_sec=(time_t)le64toh(offer->seconds),.tv_nsec=(long)le64toh(offer->nanos)}};
    if (!futimens(fd,stamp)) (void)fsetxattr(fd,identity_attr,offer,sizeof *offer,0);
    saved = !fsync(fd) && !linkat(directory,temporary,directory,output,0);
  } else saved = false;
  close(fd);
  unlinkat(directory,temporary,0);
  if (!saved) *complete = false;
  return exchange;
}
static int import_downloads(const char *home) {
  struct timeval timeout = {.tv_sec=40};
  if (setsockopt(0,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof timeout) ||
      setsockopt(0,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof timeout)) return 2;
  int directory = import_directory(home);
  if (directory < 0) return 1;
  char magic[sizeof signature-1];
  bool ok = write_full(0,"D",1) && read_full(0,magic,sizeof magic) && !memcmp(magic,signature,sizeof magic);
  bool complete = true;
  while (ok) {
    struct Download offer;
    if (!(ok = read_full(0,&offer,sizeof offer))) break;
    size_t length = le32toh(offer.name_length);
    if (!length) break;
    char name[NAME_MAX+1];
    ok = length <= NAME_MAX && !offer.reserved && le64toh(offer.nanos) < 1000000000 &&
         read_full(0,name,length) && complete_name(name,length);
    if (!ok) break;
    name[length] = 0;
    ok = import_download(directory,name,&offer,&complete);
  }
  if (ok && complete && fsync(directory)) complete = false;
  close(directory);
  if (ok && complete) printf("%s/Downloads/Chrome\n",home);
  return !ok ? 2 : !complete ? 1 : 0;
}
int main(int argc,char **argv) {
  signal(SIGPIPE,SIG_IGN);
  if (argc == 3 && !strcmp(argv[1],"serve")) {
    char request;
    while (read_full(0,&request,1))
      if (request != 'D' || !offer_downloads(argv[2])) return 2;
    return 0;
  }
  const char *home = getenv("HOME");
  if (argc == 2 && !strcmp(argv[1],"import") && home && *home == '/' && getuid())
    return import_downloads(home);
  return 1;
}
