#define _GNU_SOURCE
#include "conversation-draft.h"
#include "../kernel/ui.h"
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

void conversation_draft_load(const char *id, char *text, size_t capacity) {
    if (!capacity) return;
    text[0] = 0;
    char name[NAME_BYTES];
    if (!draft_name(id, name)) return;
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

bool conversation_draft_save(const char *id, const char *text) {
    char name[NAME_BYTES];
    if (!draft_name(id, name)) return false;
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
