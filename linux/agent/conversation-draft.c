#define _GNU_SOURCE
#include "conversation-draft.h"
#include "../../kernel/ui.h"
#include <dirent.h>
#include <sys/random.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define DRAFT_DIR_ENV "AGENTICOS_CONVERSATION_DRAFT_DIR"
enum { MAX_ID_BYTES = 23, NAME_BYTES = 2 * MAX_ID_BYTES + 1 };

bool conversation_draft_enabled(void) {
    const char *path = getenv(DRAFT_DIR_ENV);
    return path && *path;
}

static bool draft_name(const char *id, char name[NAME_BYTES]) {
    static const char digits[] = "0123456789abcdef";
    size_t length = strnlen(id, MAX_ID_BYTES + 1);
    if (!length || length > MAX_ID_BYTES) return false;
    for (size_t i = 0; i < length; ++i) {
        unsigned char byte = id[i];
        name[2 * i] = digits[byte >> 4];
        name[2 * i + 1] = digits[byte & 15];
    }
    name[2 * length] = 0;
    return true;
}

static int draft_directory(bool create) {
    const char *path = getenv(DRAFT_DIR_ENV);
    if (!path || !*path) { errno = ENOENT; return -1; }
    if (create && mkdir(path, 0700) && errno != EEXIST) return -1;
    int dir = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0) return -1;
    struct stat st;
    if (!fstat(dir, &st) && st.st_uid == geteuid() && !(st.st_mode & 077)) return dir;
    close(dir);
    errno = EACCES;
    return -1;
}

static void load_record(const char *name, char *text, size_t capacity) {
    if (!capacity) return;
    text[0] = 0;
    int dir = draft_directory(false);
    if (dir < 0) return;
    int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    // 桌面服務持有獨占鎖。上次中斷留下的暫存不屬於已提交的草稿。
    unlinkat(dir, ".pending", 0);
    close(dir);
    if (fd < 0) return;
    struct stat st;
    size_t size = 0;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == geteuid() && !(st.st_mode & 077) &&
        st.st_size > 0 && st.st_size < DESKTOP_EDIT_BYTES && (size_t)st.st_size < capacity) {
        while (size < (size_t)st.st_size) {
            ssize_t count = read(fd, text + size, (size_t)st.st_size - size);
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) break;
            size += (size_t)count;
        }
        if (size != (size_t)st.st_size || memchr(text, 0, size)) size = 0;
    }
    text[size] = 0;
    close(fd);
}

static bool save_record(const char *name, const char *text) {
    size_t length = strnlen(text, DESKTOP_EDIT_BYTES);
    if (length >= DESKTOP_EDIT_BYTES) return false;
    int dir = draft_directory(length != 0);
    if (dir < 0) return length == 0 && errno == ENOENT;
    bool saved;
    if (!length) {
        saved = unlinkat(dir, name, 0) ? errno == ENOENT : !fsync(dir);
    } else {
        unlinkat(dir, ".pending", 0);
        int fd = openat(dir, ".pending", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        saved = false;
        if (fd >= 0) {
            size_t offset = 0;
            while (offset < length) {
                ssize_t count = write(fd, text + offset, length - offset);
                if (count < 0 && errno == EINTR) continue;
                if (count <= 0) break;
                offset += (size_t)count;
            }
            bool complete = offset == length && !fsync(fd);
            if (!close(fd) && complete && !renameat(dir, ".pending", dir, name)) saved = !fsync(dir);
            else unlinkat(dir, ".pending", 0);
        }
    }
    close(dir);
    return saved;
}

void conversation_draft_load(const char *id, char *text, size_t capacity) {
    char name[NAME_BYTES];
    if (draft_name(id, name)) load_record(name, text, capacity);
    else if (capacity) text[0] = 0;
}
bool conversation_draft_save(const char *id, const char *text) {
    char name[NAME_BYTES];
    return draft_name(id, name) && save_record(name, text);
}
void conversation_image_options_load(char *text, size_t capacity) {
    load_record(".image-options", text, capacity);
}
bool conversation_image_options_save(const char *text) {
    return save_record(".image-options", text);
}

// 各張貼圖都有獨立檔名，後續貼上不會覆寫先前送交模型的原圖。
static int image_directory(const char *id,bool create,char name[NAME_BYTES+8]) {
    memcpy(name,"images-",7);
    if (!draft_name(id,name+7)) return -1;
    int dir=draft_directory(create);
    if (dir<0) return -1;
    if (create && mkdirat(dir,name,0700) && errno!=EEXIST) { close(dir); return -1; }
    int fd=openat(dir,name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    close(dir);
    if (fd<0) return -1;
    struct stat st;
    if (!fstat(fd,&st) && st.st_uid==geteuid() && !(st.st_mode&077)) return fd;
    close(fd);
    return -1;
}
static bool save_attachment(const char *id,const char *label,const void *data,size_t length,
                            bool (*writer)(int),char *path,size_t capacity) {
    if (label && (!*label || strlen(label)>230 || strpbrk(label,"/\\\r\n\t"))) return false;
    const char *root=getenv(DRAFT_DIR_ENV);
    uint64_t token;
    if (!root || *root!='/' || (!writer && !length) || getrandom(&token,sizeof token,0)!=sizeof token) return false;
    char folder[NAME_BYTES+8],name[256];
    int dir=image_directory(id,true,folder);
    if (dir<0) return false;
    snprintf(name,sizeof name,"%016llx%s%s",(unsigned long long)token,label ? "-" : ".png",label ? label : "");
    int n=snprintf(path,capacity,"%s/%s/%s",root,folder,name);
    if (n<0 || (size_t)n>=capacity) { close(dir); return false; }
    int fd=openat(dir,name,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    if (fd<0) { close(dir); return false; }
    size_t offset=0;
    while (offset<length) {
        ssize_t written=write(fd,(const char *)data+offset,length-offset);
        if (written<0 && errno==EINTR) continue;
        if (written<=0) break;
        offset+=(size_t)written;
    }
    bool ok=writer ? writer(fd) : offset==length;
    if (close(fd)) ok=false;
    if (!ok) unlinkat(dir,name,0);
    close(dir);
    return ok;
}
bool conversation_image_save(const char *id,bool (*writer)(int),char *path,size_t capacity) {
    return save_attachment(id,NULL,NULL,0,writer,path,capacity);
}
// 僅允許目前對話目錄下由桌面儲存的私有檔案。一般檔案由桌面帳號自行開啟。
int conversation_image_open(const char *id,const char *path) {
    const char *root=getenv(DRAFT_DIR_ENV);
    if (!root || *root!='/' || strncmp(path,root,strlen(root))) return -1;
    char folder[NAME_BYTES+8];
    int dir=image_directory(id,false,folder);
    if (dir<0) return -1;
    const char *tail=path+strlen(root);
    int fd=-1;
    if (*tail=='/' && !strncmp(tail+1,folder,strlen(folder)) && tail[1+strlen(folder)]=='/') {
        const char *name=tail+2+strlen(folder);
        if (!strchr(name,'/') && strspn(name,"0123456789abcdef")==16 &&
            (!strcmp(name+16,".png") || name[16]=='-'))
            fd=openat(dir,name,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    }
    close(dir);
    if (fd<0) return -1;
    struct stat st;
    if (!fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_uid==geteuid() &&
        !(st.st_mode&077) && st.st_nlink==1 && st.st_size>0) return fd;
    close(fd);
    return -1;
}
bool conversation_attachment_save(const char *id,const char *label,const void *data,size_t length,char *path,size_t capacity) {
    return save_attachment(id,label,data,length,NULL,path,capacity);
}
void conversation_images_remove(const char *id) {
    char folder[NAME_BYTES+8];
    int fd=image_directory(id,false,folder);
    if (fd<0) return;
    DIR *images=fdopendir(fd);
    if (!images) { close(fd); return; }
    for (struct dirent *entry;(entry=readdir(images));) {
        const char *name=entry->d_name;
        if (strspn(name,"0123456789abcdef")==16 && (!strcmp(name+16,".png") || name[16]=='-'))
            unlinkat(fd,name,0);
    }
    closedir(images);
    int root=draft_directory(false);
    if (root>=0) { unlinkat(root,folder,AT_REMOVEDIR); close(root); }
}
