/* Chrome 與桌面各用自己的帳號。傳輸只在桌面發出請求時進行。 */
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
static bool file_name(const char *name,size_t size) {
  if (!size || size > NAME_MAX || (size == 1 && name[0] == '.') ||
      (size == 2 && !memcmp(name,"..",2))) return false;
  for (size_t i=0; i<size; ++i)
    if ((unsigned char)name[i] < 32 || name[i] == 127 || name[i] == '/' || name[i] == '\\')
      return false;
  return true;
}
static bool download_name(const char *name,size_t size) {
  static const char partial[] = ".crdownload";
  return file_name(name,size) && name[0] != '.' &&
         (size < sizeof partial-1 || memcmp(name+size-(sizeof partial-1),partial,sizeof partial-1));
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
static int open_regular(int directory,const char *name,struct stat *info) {
  int fd = openat(directory,name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd >= 0 && (fstat(fd,info) || !S_ISREG(info->st_mode) || info->st_size < 0)) {
    close(fd);
    return -1;
  }
  return fd;
}
static bool offer_file(int fd,const struct stat *before,const char *name,size_t length,int wire) {
  struct Download offer = {
    htole64((uint64_t)before->st_size),htole64((uint64_t)before->st_mtim.tv_sec),
    htole64((uint64_t)before->st_mtim.tv_nsec),htole64((uint64_t)before->st_ino),
    htole32((uint32_t)length),0,
  };
  char response;
  if (!write_full(wire,&offer,sizeof offer) || !write_full(wire,name,length) || !read_full(0,&response,1))
    return false;
  if (response != '1') return response == '0';
  bool saved = true;
  if (!copy_bytes(fd,wire,(uint64_t)before->st_size,&saved) || !saved) return false;
  struct stat after;
  char valid = !fstat(fd,&after) && after.st_size == before->st_size &&
               after.st_mtim.tv_sec == before->st_mtim.tv_sec &&
               after.st_mtim.tv_nsec == before->st_mtim.tv_nsec ? '1' : '0';
  return write_full(wire,&valid,1);
}
static bool finish_offers(int wire) {
  struct Download end = {0};
  return write_full(wire,&end,sizeof end);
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
      struct stat info;
      int source = download_name(name,length) ? open_regular(fd,name,&info) : -1;
      if (source < 0) continue;
      ok = offer_file(source,&info,name,length,1);
      close(source);
    }
    closedir(list);
  }
  return ok && finish_offers(1);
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
static bool receive_file(int directory,const char *name,const struct Download *offer,int wire,bool *complete) {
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
    return write_full(wire,"0",1);
  }
  bool saved = true;
  char valid;
  bool exchange = write_full(wire,"1",1) && copy_bytes(0,fd,size,&saved) && read_full(0,&valid,1);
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
static int receive_files(int directory,int wire,bool downloading) {
  bool complete = true;
  for (;;) {
    struct Download offer;
    if (!read_full(0,&offer,sizeof offer)) return 2;
    size_t length = le32toh(offer.name_length);
    if (!length) break;
    char name[NAME_MAX+1];
    if (length > NAME_MAX || offer.reserved || le64toh(offer.nanos) >= 1000000000 ||
        !read_full(0,name,length) || !(downloading ? download_name(name,length) : file_name(name,length)))
      return 2;
    name[length] = 0;
    if (!receive_file(directory,name,&offer,wire,&complete)) return 2;
  }
  return fsync(directory) || !complete ? 1 : 0;
}
static int import_downloads(const char *home) {
  int directory = import_directory(home);
  if (directory < 0) return 1;
  char magic[sizeof signature-1];
  bool connected = write_full(0,"D",1) && read_full(0,magic,sizeof magic) && !memcmp(magic,signature,sizeof magic);
  int result = connected ? receive_files(directory,0,true) : 2;
  close(directory);
  if (!result) printf("%s/Downloads/Chrome\n",home);
  return result;
}

static bool accept_uploads(const char *path) {
  if (!path || (mkdir(path,0700) && errno != EEXIST)) return write_full(1,"0",1);
  int directory = open(path,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  if (directory < 0) return write_full(1,"0",1);
  int result = write_full(1,"1",1) ? receive_files(directory,1,false) : 2;
  close(directory);
  return result < 2 && write_full(1,result ? "0" : "1",1);
}
static int stage_files(const char *path,char **names) {
  int directory = open(path,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
  if (directory < 0) return 1;
  char response;
  if (!write_full(0,"U",1) || !read_full(0,&response,1)) {
    close(directory);
    return 2;
  }
  if (response != '1') {
    close(directory);
    return response == '0' ? 1 : 2;
  }
  bool complete = true, connected = true;
  for (; *names && connected; ++names) {
    size_t length = strlen(*names);
    struct stat info;
    int source = file_name(*names,length) ? open_regular(directory,*names,&info) : -1;
    if (source < 0) { complete = false; continue; }
    connected = offer_file(source,&info,*names,length,0);
    close(source);
  }
  close(directory);
  if (!connected || !finish_offers(0) || !read_full(0,&response,1)) return 2;
  if (response == '1') return complete ? 0 : 1;
  return response == '0' ? 1 : 2;
}
int main(int argc,char **argv) {
  signal(SIGPIPE,SIG_IGN);
  if ((argc == 3 || argc == 4) && !strcmp(argv[1],"serve")) {
    char request;
    while (read_full(0,&request,1))
      if (!(request == 'D' ? offer_downloads(argv[2]) :
            request == 'U' && accept_uploads(argc == 4 ? argv[3] : NULL))) return 2;
    return 0;
  }
  if (argc < 2 || !getuid()) return 1;
  struct timeval timeout = {.tv_sec=40};
  if (setsockopt(0,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof timeout) ||
      setsockopt(0,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof timeout)) return 2;
  if (argc == 2 && !strcmp(argv[1],"import")) {
    const char *home = getenv("HOME");
    if (home && *home == '/') return import_downloads(home);
  }
  if (argc >= 4 && !strcmp(argv[1],"stage") && *argv[2] == '/') return stage_files(argv[2],argv+3);
  return 1;
}
