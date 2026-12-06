/* 以兩個一般帳號驗證下載隔離、完整檔案發布與重複匯入。 */
#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

enum { BROWSER_UID = 65534, DESKTOP_UID = 65533 };
static char work[] = "/tmp/agenticos-downloads-test.XXXXXX";
static const char *tool;
static char downloads[256], guest[256], home[256];

static void make_directory(const char *path,uid_t owner) {
  assert(!mkdir(path,0700) && !chown(path,owner,owner));
}
static void make_file(const char *directory,const char *name,const char *text,uid_t owner) {
  char path[512];
  snprintf(path,sizeof path,"%s/%s",directory,name);
  int fd = open(path,O_CREAT|O_EXCL|O_WRONLY,0600);
  assert(fd >= 0);
  size_t length = strlen(text);
  assert(write(fd,text,length) == (ssize_t)length && !fchown(fd,owner,owner) && !close(fd));
}
static void expect_file(const char *directory,const char *name,const char *text) {
  char path[512], bytes[120];
  snprintf(path,sizeof path,"%s/%s",directory,name);
  int fd = open(path,O_RDONLY|O_NOFOLLOW);
  assert(fd >= 0);
  struct stat info;
  assert(!fstat(fd,&info) && S_ISREG(info.st_mode) && info.st_uid == DESKTOP_UID && !(info.st_mode&077));
  size_t length = strlen(text);
  assert(read(fd,bytes,sizeof bytes) == (ssize_t)length && !memcmp(bytes,text,length) && !close(fd));
}
static void expect_missing(const char *directory,const char *name) {
  char path[512];
  struct stat info;
  snprintf(path,sizeof path,"%s/%s",directory,name);
  assert(lstat(path,&info) && errno == ENOENT);
}
static pid_t start_server(int channels[2]) {
  pid_t pid = fork();
  assert(pid >= 0);
  if (!pid) {
    close(channels[0]);
    assert(dup2(channels[1],0) == 0 && dup2(channels[1],1) == 1);
    close(channels[1]);
    assert(!setgid(BROWSER_UID) && !setuid(BROWSER_UID));
    execl(tool,tool,"serve",guest,(char *)NULL);
    _exit(127);
  }
  return pid;
}
static void run_import(int channel) {
  int summary[2];
  assert(!pipe(summary));
  pid_t pid = fork();
  assert(pid >= 0);
  if (!pid) {
    close(summary[0]);
    assert(dup2(channel,0) == 0 && dup2(summary[1],1) == 1);
    close(channel);
    close(summary[1]);
    assert(!setenv("HOME",home,1));
    assert(!setgid(DESKTOP_UID) && !setuid(DESKTOP_UID));
    execl(tool,tool,"import",(char *)NULL);
    _exit(127);
  }
  close(summary[1]);
  int result;
  assert(waitpid(pid,&result,0) == pid && WIFEXITED(result) && WEXITSTATUS(result) == 0);
  char announced[320], expected[320];
  int length = snprintf(expected,sizeof expected,"%s\n",downloads);
  assert(read(summary[0],announced,sizeof announced) == length && !memcmp(announced,expected,(size_t)length));
  close(summary[0]);
}

int main(int argc,char **argv) {
  assert(argc == 2 && !geteuid());
  tool = argv[1];
  assert(mkdtemp(work) && !chmod(work,0755));
  snprintf(guest,sizeof guest,"%s/browser",work);
  snprintf(home,sizeof home,"%s/desktop",work);
  snprintf(downloads,sizeof downloads,"%s/desktop/Downloads/Chrome",work);
  make_directory(guest,BROWSER_UID);
  make_directory(home,DESKTOP_UID);
  char folder[256];
  snprintf(folder,sizeof folder,"%s/desktop/Downloads",work);
  make_directory(folder,DESKTOP_UID);
  make_directory(downloads,DESKTOP_UID);
  make_file(guest,"report.txt","Chrome 下載內容",BROWSER_UID);
  make_file(guest,"測試_日本語_한국어.txt","四語檔名與零終止邊界",BROWSER_UID);
  make_file(guest,"empty.txt","",BROWSER_UID);
  make_file(guest,"unfinished.crdownload","仍在下載",BROWSER_UID);
  make_file(guest,".temporary","暫存資料",BROWSER_UID);
  char link_path[320], target[320];
  snprintf(link_path,sizeof link_path,"%s/link.txt",guest);
  snprintf(target,sizeof target,"%s/desktop/Downloads/Chrome/report.txt",work);
  assert(!symlink(target,link_path));
  snprintf(link_path,sizeof link_path,"%s/stream",guest);
  assert(!mkfifo(link_path,0600) && !chown(link_path,BROWSER_UID,BROWSER_UID));
  make_file(downloads,"report.txt","桌面現有資料",DESKTOP_UID);

  int channel[2];
  assert(!socketpair(AF_UNIX,SOCK_STREAM,0,channel));
  pid_t server = start_server(channel);
  close(channel[1]);
  expect_missing(downloads,"report (2).txt");
  run_import(channel[0]);
  run_import(channel[0]);
  expect_file(downloads,"report.txt","桌面現有資料");
  expect_file(downloads,"report (2).txt","Chrome 下載內容");
  expect_file(downloads,"測試_日本語_한국어.txt","四語檔名與零終止邊界");
  expect_file(downloads,"empty.txt","");
  expect_missing(downloads,"report (3).txt");
  expect_missing(downloads,"unfinished.crdownload");
  expect_missing(downloads,".temporary");
  expect_missing(downloads,"link.txt");
  expect_missing(downloads,"stream");
  close(channel[0]);
  int result;
  assert(waitpid(server,&result,0) == server && WIFEXITED(result) && WEXITSTATUS(result) == 0);
  puts("兩個一般帳號的下載匯入通過，涵蓋完成檔案、四語檔名、同名保留、去重及隔離。");
}
