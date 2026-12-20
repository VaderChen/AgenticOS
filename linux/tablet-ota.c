// 由平板 init 管理的本機 OTA 介面。沿用原有版本目錄、驗章、計畫識別碼及安裝鎖。
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#define STATE "/run/agenticos-ota"
#define CONFIG "/etc/agenticos/ota-user"
#define UPDATE "/usr/local/sbin/agenticos-package-update"
static const struct sockaddr_un address = { .sun_family=AF_UNIX, .sun_path=STATE "/control.sock" };

static int valid(const char *s) {
    return !strcmp(s, "status") || !strcmp(s, "check") ||
        (!strncmp(s, "apply ", 6) && strlen(s+6)==64 &&
         strspn(s+6, "0123456789abcdef")==64);
}

// 授權檔由管理員提供，帳號與 UID 必須同時符合，沿用帳號原本的主群組。
static int owner(uid_t *uid, gid_t *gid) {
    struct stat st;
    char name[64], extra;
    unsigned number;
    FILE *f=fopen(CONFIG,"re");
    if (!f) return 0;
    int ok=!fstat(fileno(f),&st) && S_ISREG(st.st_mode) && !st.st_uid &&
        !(st.st_mode & 077) && fscanf(f,"%63s %u %c",name,&number,&extra)==2;
    fclose(f);
    if (!ok || number<1000) return 0;
    struct passwd *p=getpwnam(name);
    if (!p || p->pw_uid!=number || !p->pw_gid) return 0;
    *uid=p->pw_uid;
    *gid=p->pw_gid;
    return 1;
}

static void print_file(FILE *out, const char *file, const char *const labels[], unsigned n) {
    FILE *f=fopen(file,"re");
    if (!f) return;
    char *line=NULL;
    size_t cap=0;
    for (unsigned i=0; i<n && getline(&line,&cap,f)>=0; i++) {
        line[strcspn(line,"\r\n")]=0;
        if (*line) fprintf(out,"%s=%s\n",labels[i],line);
    }
    free(line);
    fclose(f);
}

static void reply(int fd, int failed, const char *msg, int running) {
    static const char *const version[]={"installed"};
    static const char *const fields[]={"state","percent","release","plan","bytes","packages","message"};
    char text[8192];
    FILE *out=fmemopen(text,sizeof text,"w");
    if (!out) return;
    fprintf(out,"%s %s\nrunning=%d\n",failed?"ERR":"OK",msg,running);
    print_file(out,"/etc/agenticos/version",version,1);
    print_file(out,STATE "/status",fields,7);
    fclose(out);
    send(fd,text,strnlen(text,sizeof text),MSG_NOSIGNAL);
}

static int confirmed(const char *plan) {
    FILE *f=fopen(STATE "/status","re");
    if (!f) return 0;
    char line[256]={0};
    int match=fgets(line,sizeof line,f) && !strcmp(line,"available\n");
    for (int i=0; i<3 && match; i++) match=fgets(line,sizeof line,f)!=NULL;
    fclose(f);
    line[strcspn(line,"\r\n")]=0;
    return match && !strcmp(line,plan);
}

static void serve_one(int fd, uid_t uid, pid_t *job, int *last) {
    struct ucred cred;
    socklen_t size=sizeof cred;
    uid_t allowed;
    gid_t group;
    if (getsockopt(fd,SOL_SOCKET,SO_PEERCRED,&cred,&size) || size!=sizeof cred ||
        cred.uid!=uid || !owner(&allowed,&group) || allowed!=uid) return;
    struct timeval tv={.tv_sec=2};
    if (setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof tv)) return;
    char s[72]={0};
    ssize_t n=recv(fd,s,sizeof s-1,MSG_TRUNC);
    if (n<=0 || n>70 || (size_t)n!=strlen(s) || !valid(s)) return;
    int status;
    if (*job && waitpid(*job,&status,WNOHANG)==*job) {
        *job=0;
        *last=!WIFEXITED(status) || WEXITSTATUS(status);
    }
    if (!strcmp(s,"status")) {
        reply(fd,*last,*last?"上次更新未完成":"更新狀態",*job!=0);
        return;
    }
    if (*job) {reply(fd,1,"已有更新作業",1);return;}
    int apply=!strncmp(s,"apply ",6);
    if (apply && !confirmed(s+6)) {reply(fd,1,"請先檢查更新並核對計畫",0);return;}
    pid_t child=fork();
    if (child<0) {reply(fd,1,"無法啟動更新",0);return;}
    if (!child) {
        int log=open(STATE "/control.log",O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0600);
        if (log<0 || dup2(log,1)<0 || dup2(log,2)<0) _exit(126);
        if (log>2) close(log);
        if (apply) execl(UPDATE,UPDATE,"apply",s+6,(char *)NULL);
        else execl(UPDATE,UPDATE,"check",(char *)NULL);
        _exit(127);
    }
    *job=child;
    *last=0;
    reply(fd,0,apply?"已啟動安裝":"已啟動檢查",1);
}

static int serve(void) {
    uid_t uid;
    gid_t gid;
    struct stat st;
    if (getuid()!=0 || !owner(&uid,&gid) || chdir("/")) return 1;
    clearenv();
    setenv("PATH","/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",1);
    setenv("HOME","/root",1);
    umask(077);
    if (mkdir(STATE,0755) && errno!=EEXIST) return 1;
    if (lstat(STATE,&st) || !S_ISDIR(st.st_mode) || st.st_uid || (st.st_mode&022)) return 1;
    if (chmod(STATE,0755)) return 1;
    int lock=open(STATE "/control.lock",O_CREAT|O_WRONLY|O_CLOEXEC|O_NOFOLLOW,0600);
    if (lock<0 || flock(lock,LOCK_EX|LOCK_NB)) return 1;
    int sock=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0);
    if (sock<0) return 1;
    unlink(address.sun_path);
    if (bind(sock,(const struct sockaddr *)&address,sizeof address) ||
        chown(address.sun_path,0,gid) || chmod(address.sun_path,0660) || listen(sock,4)) return 1;
    pid_t job=0;
    int last=0;
    for (;;) {
        int fd=accept4(sock,NULL,NULL,SOCK_CLOEXEC);
        if (fd<0) {if (errno==EINTR) continue;return 1;}
        serve_one(fd,uid,&job,&last);
        close(fd);
    }
}

int main(int argc,char **argv) {
    if (argc==2 && !strcmp(argv[1],"--serve")) return serve();
    char cmd[72];
    int len=snprintf(cmd,sizeof cmd,"%s%s%s",argc>1?argv[1]:"status",argc==3?" ":"",argc==3?argv[2]:"");
    if (argc>3 || len<0 || len>70 || !valid(cmd) ||
        ((argc==3)!=(!strncmp(cmd,"apply ",6)))) {
        fputs("用法  agenticos-ota status | check | apply <計畫識別碼>\n",stderr);
        return 2;
    }
    int fd=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0);
    if (fd<0 || connect(fd,(const struct sockaddr *)&address,sizeof address) ||
        send(fd,cmd,len,MSG_NOSIGNAL)!=len) {
        perror("無法連線至平板更新服務");return 1;
    }
    char text[8192];
    ssize_t got=recv(fd,text,sizeof text-1,0);
    if (got<=0) {fputs("未獲平板更新服務授權或回覆\n",stderr);return 1;}
    text[got]=0;
    fputs(text,stdout);
    return strncmp(text,"OK ",3)!=0;
}
