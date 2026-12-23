// 僅使用助手的工作階段目錄。相同路徑不可開啟主機檔案。
#define _GNU_SOURCE
#include <stdint.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <stdlib.h>
#include <locale.h>
#include <wchar.h>
#include <jni.h>
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/auxv.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <android/set_abort_message.h>

_Static_assert(offsetof(struct flock,l_start)==8 && offsetof(struct flock,l_len)==16,"NDK flock");
_Static_assert(offsetof(struct stat,st_size)==48,"stat size offset");
_Static_assert(offsetof(struct dirent,d_name)==19,"dirent layout");
#if defined(__aarch64__)
_Static_assert(sizeof(struct stat)==128,"ARM64 stat");
#else
_Static_assert(sizeof(struct stat)==144,"x64 stat");
#endif
extern ssize_t __pread64_chk(int,void*,size_t,off64_t,size_t);
extern ssize_t __pwrite_chk(int,const void*,size_t,off_t,size_t);
extern size_t __fread_chk(void*,size_t,size_t,FILE*,size_t);
extern size_t __fwrite_chk(const void*,size_t,size_t,FILE*,size_t);

JNIEXPORT jint JNICALL Java_org_example_Direct_pixel(JNIEnv *env, jclass type, jint a, jint b) {
    (void)env; (void)type;
    if (getauxval(AT_PAGESZ)!=(size_t)getpagesize() || syscall(SYS_getpid)!=getpid()) return 1;
    if (syscall(-1)!=-1 || errno!=ENOSYS) return 2;
    unsigned char entropy[32];
    if (syscall(SYS_getrandom,entropy,sizeof entropy,0)!=32 ||
        syscall(SYS_getrandom,entropy,1,0x1000)!=-1 || errno!=EINVAL) return 101;
    perror("syscall");
    if (errno!=EINVAL) return 102;
    int ends[2]; unsigned char msg[3]; struct stat fifo_stat;
    if(pipe(ends) || fcntl(ends[0],F_SETFL,O_NONBLOCK) || !(fcntl(ends[0],F_GETFL)&O_NONBLOCK) ||
       fstat(ends[0],&fifo_stat) || !S_ISFIFO(fifo_stat.st_mode) ||
       read(ends[0],msg,1)!=-1 || errno!=EAGAIN || write(ends[1],"abc",3)!=3 ||
       read(ends[0],msg,2)!=2 || close(ends[1]) || read(ends[0],msg+2,1)!=1 ||
       memcmp(msg,"abc",3) || read(ends[0],msg,1)!=0 || close(ends[0])) return 103;
    if(pipe2(ends,O_CLOEXEC|O_NONBLOCK) || fcntl(ends[1],F_GETFD)!=FD_CLOEXEC ||
       close(ends[0]) || write(ends[1],"x",1)!=-1 || errno!=EPIPE || close(ends[1])) return 104;
    if (open("/etc/passwd",O_RDONLY)!=-1 || errno!=ENOENT || fopen("../../etc/passwd","rb")) return 3;
    if (mkdir("stage",0700)) return 4;
    const char *path="/data/user/0/org.example/files/stage/run";
    FILE *f=fopen(path,"w+b");
    if (!f || fputc(a,f)!=a || fwrite(&b,sizeof(b),1,f)!=1 || fflush(f) || ftell(f)!=5) return 5;
    struct stat info;
    if (stat(path,&info) || !S_ISREG(info.st_mode) || info.st_size!=5) return 6;
    DIR *dir=opendir("stage");
    if (!dir) return 7;
    struct dirent *item;
    unsigned found=0;
    while ((item=readdir(dir))) if (!strcmp(item->d_name,"run") && item->d_type==DT_REG && info.st_ino==item->d_ino) found++;
    if (found!=1 || closedir(dir) || remove("stage")!=-1 || errno!=ENOTEMPTY) return 8;
    unsigned char first=0;
    unsigned second=0;
    if (remove(path) || fseek(f,0,SEEK_SET) || fread(&first,1,1,f)!=1 || fread(&second,4,1,f)!=1) return 9;
    if (fclose(f) || stat(path,&info)!=-1 || errno!=ENOENT || rmdir("stage")) return 10;
    int fd=open("result",O_CREAT|O_RDWR|O_TRUNC,0600);
    if (fd<3 || write(fd,&a,sizeof(a))!=4 || fstat(fd,&info) || info.st_size!=4) return 11;
    int other=0;
    if (lseek(fd,0,SEEK_SET) || read(fd,&other,4)!=4 || other!=a || close(fd) || unlink("result")) return 12;
    if (fputs("native-file-ok",stderr)<0 || fflush(stderr)) return 13;
    fd=open("lines",O_CREAT|O_RDWR|O_TRUNC,0600);
    if (fd<3 || __pwrite_chk(fd,"one\ntwo",7,0,7)!=7 || pwrite64(fd,"T",1,4)!=1) return 14;
    if (lseek(fd,0,SEEK_CUR)!=0 || lstat("lines",&info) || info.st_size!=7) return 15;
    char line[12];
    if (__pread64_chk(fd,line,3,4,sizeof(line))!=3 || memcmp(line,"Two",3)) return 16;
    FILE *in=fdopen(fd,"r+b");
    if (!in || fileno(in)!=fd || ftello(in)!=0 || !fgets(line,sizeof(line),in) || strcmp(line,"one\n")) return 17;
    if (ftello(in)!=4 || fgetc(in)!='T' || !fgets(line,3,in) || strcmp(line,"wo") || feof(in)) return 18;
    if (fgetc(in)!=EOF || ftell(in)!=7 || !feof(in) || fseeko(in,0,SEEK_END)) return 19;
    if (__fwrite_chk("!",1,1,in,1)!=1) return 20;
    rewind(in);
    if (feof(in) || __fread_chk(line,2,4,in,sizeof(line))!=4 || memcmp(line,"one\nTwo!",8)) return 21;
    if (fclose(in) || remove("lines")) return 22;
    locale_t utf = newlocale(LC_ALL_MASK, "C.UTF-8", NULL);
    if (!utf || !uselocale(utf) || MB_CUR_MAX!=4 || getenv("HOME")) return 23;
    wchar_t ch;
    if (mbtowc(&ch, "字", 3)!=3 || ch!=0x5b57) return 24;
    uselocale(LC_GLOBAL_LOCALE);
    freelocale(utf);
    char thread[16];
    if (prctl(PR_SET_NAME,"hello",0,0,0) || prctl(PR_GET_NAME,thread,0,0,0) || strcmp(thread,"hello")) return 25;
    fd=openat(AT_FDCWD,"map",O_RDWR|O_CREAT|O_TRUNC,0600);
    size_t page=sysconf(_SC_PAGESIZE);
    int mapped=42;
    if (fd<3 || ftruncate(fd,page) || write(fd,&mapped,4)!=4 || fsync(fd) || access("map",R_OK)) return 26;
    // 同一程序的 POSIX 記錄鎖涵蓋所有描述符，查詢時不會跟自己衝突。
    struct flock region={.l_type=F_RDLCK,.l_whence=SEEK_SET,.l_start=0x40000002,.l_len=510};
    int second_fd=open("map",O_RDONLY);
    if(second_fd<3 || fcntl(fd,F_SETLK,&region)) return 30;
    region.l_type=F_WRLCK;
    if(fcntl(second_fd,F_SETLK,&region)!=-1 || errno!=EBADF || fcntl(fd,F_SETLKW,&region)) return 31;
    if(fcntl(second_fd,F_GETLK,&region) || region.l_type!=F_UNLCK || fcntl(fd,F_SETLK,&region)) return 32;
    region.l_type=F_RDLCK;
    region.l_start=3;
    region.l_len=-4;
    if(fcntl(fd,F_SETLK,&region)!=-1 || errno!=EINVAL || close(second_fd)) return 33;
    int dirfd_test=open(".",O_DIRECTORY|O_RDONLY|O_CLOEXEC);
    struct stat directory_info;
    unsigned char random_data[8];
    if(dirfd_test<3 || fstat(dirfd_test,&directory_info) || !S_ISDIR(directory_info.st_mode)
        || fsync(dirfd_test) || read(dirfd_test,random_data,1)!=-1 || errno!=EISDIR || close(dirfd_test))
        return 34;
    int random_fd=open("/dev/urandom",O_RDONLY|O_CLOEXEC);
    if(random_fd<3 || fstat(random_fd,&directory_info) || !S_ISCHR(directory_info.st_mode)
        || read(random_fd,random_data,sizeof(random_data))!=sizeof(random_data) || close(random_fd)
        || open("/dev/urandom",O_RDWR)!=-1 || errno!=EACCES || syscall(SYS_gettid)!=gettid())
        return 35;
    char pattern[]="sampleXXXXXX", pattern2[]="sampleXXXXXX.db", bad[]="badXXX", dirs[]="subXXXXXX";
    int tempfd=mkstemp(pattern);
    if(tempfd<3 || !strcmp(pattern,"sampleXXXXXX") || write(tempfd,"ok",2)!=2 || unlink(pattern) || close(tempfd))
        return 36;
    tempfd=mkostemps(pattern2,3,O_CLOEXEC);
    if(tempfd<3 || strcmp(pattern2+12,".db") || fcntl(tempfd,F_GETFD)!=FD_CLOEXEC || close(tempfd) || unlink(pattern2)
        || mkstemp(bad)!=-1 || errno!=EINVAL || strcmp(bad,"badXXX")) return 37;
    if(mkdtemp(dirs)!=dirs || rmdir(dirs)) return 38;
    int *buf=mmap(NULL,page,PROT_READ,MAP_PRIVATE,fd,0);
    if (buf==MAP_FAILED || *buf!=42 || mprotect(buf,page,PROT_READ|PROT_WRITE)) return 27;
    *buf=7;
    if (pread(fd,&mapped,4,0)!=4 || mapped!=42 || mprotect(buf,page,PROT_EXEC)!=-1 || munmap(buf,page)) return 28;
    if (close(fd) || unlink("map") || openat(AT_FDCWD,"/etc/passwd",O_RDONLY)!=-1 || errno!=ENOENT) return 29;
    android_set_abort_message("smoke");
    return 0xff000000u | ((unsigned)first<<16) | (second<<8) | (first+second);
}
