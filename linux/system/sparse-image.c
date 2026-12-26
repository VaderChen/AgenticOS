#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <linux/fs.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

/* 客體只讀映像。先量測可回收區塊，再於同目錄建立副本，最後一次切換。 */
enum { BLOCK = 4096, BUFFER = 256 * 1024 };
static unsigned char buffer[BUFFER];
static unsigned char check[BUFFER];
static const unsigned char zeros[BLOCK];
static volatile sig_atomic_t interrupted;

static void cancel(int sig)
{
    (void)sig;
    interrupted = 1;
}

static int transfer(int fd, unsigned char *p, size_t n, off_t offset, int write_data)
{
    while (n) {
        if (interrupted) { errno = EINTR; return -1; }
        ssize_t done = write_data ? pwrite(fd, p, n, offset) : pread(fd, p, n, offset);
        if (done < 0 && errno == EINTR) continue;
        if (done <= 0) { if (done == 0) errno = EIO; return -1; }
        n -= (size_t)done;
        p += done;
        offset += done;
    }
    return 0;
}

static int walk_image(int src, int dst, const struct stat *st, blkcnt_t *data_sectors,
                      int *allocated_zero)
{
    /* 已有洞的映像若所有全零區塊都在洞內，可省去建立暫存檔。 */
    off_t next_data = 0;
    int check_holes = dst < 0 && st->st_blocks < (st->st_size / BLOCK) * (BLOCK / 512);
    *allocated_zero = 0;
    *data_sectors = 0;
    for (off_t pos = 0; pos < st->st_size;) {
        size_t n = st->st_size - pos > BUFFER ? BUFFER : (size_t)(st->st_size - pos);
        if (transfer(src, buffer, n, pos, 0) < 0) return -1;
        size_t run = 0;
        for (size_t off = 0; off < n; off += BLOCK) {
            size_t len = n - off > BLOCK ? BLOCK : n - off;
            if (memcmp(buffer + off, zeros, len) != 0) {
                *data_sectors += BLOCK / 512;
                continue;
            }
            if (dst >= 0 && run < off && transfer(dst, buffer + run, off - run, pos + run, 1) < 0)
                return -1;
            run = off + len;
            if (check_holes && !*allocated_zero && pos + (off_t)off + (off_t)len > next_data) {
                next_data = lseek(src, pos + (off_t)off, SEEK_DATA);
                if (next_data < 0 && errno == ENXIO) next_data = st->st_size;
                /* 舊檔案系統不支援 SEEK_DATA 時改用實際占用量判斷。 */
                if (next_data < 0) check_holes = 0;
                else if (next_data < pos + (off_t)off + (off_t)len) *allocated_zero = 1;
            }
        }
        if (dst >= 0 && run < n && transfer(dst, buffer + run, n - run, pos + run, 1) < 0) return -1;
        pos += (off_t)n;
    }
    if (!check_holes) *allocated_zero = 1;
    return 0;
}

static int sync_attrs(int src, int dst, int remove_extra)
{
    ssize_t n = flistxattr(src, NULL, 0);
    if (n <= 0) return (int)n;
    char *names = malloc((size_t)n);
    if (!names) return -1;
    n = flistxattr(src, names, (size_t)n);
    int ok = n >= 0;
    for (ssize_t off = 0; ok && off < n;) {
        char *name = names + off;
        off += (ssize_t)strlen(name) + 1;
        if (remove_extra) {
            if (fgetxattr(dst, name, NULL, 0) < 0)
                ok = errno == ENODATA && fremovexattr(src, name) == 0;
            continue;
        }
        ssize_t size = fgetxattr(src, name, NULL, 0);
        if (size < 0) { ok = 0; break; }
        void *value = malloc(size ? (size_t)size : 1);
        if (!value) { ok = 0; break; }
        ok = fgetxattr(src, name, value, (size_t)size) == size &&
             fsetxattr(dst, name, value, (size_t)size, 0) == 0;
        free(value);
    }
    free(names);
    return ok ? 0 : -1;
}

static int same_time(struct timespec a, struct timespec b)
{
    return a.tv_sec == b.tv_sec && a.tv_nsec == b.tv_nsec;
}

static int same_source(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_size == b->st_size &&
           a->st_nlink == b->st_nlink && same_time(a->st_ctim, b->st_ctim) &&
           same_time(a->st_mtim, b->st_mtim);
}

static int verify_bytes(int src, int dst, off_t size)
{
    for (off_t pos = 0; pos < size;) {
        size_t n = size - pos > BUFFER ? BUFFER : (size_t)(size - pos);
        if (transfer(src, buffer, n, pos, 0) < 0 || transfer(dst, check, n, pos, 0) < 0) return -1;
        if (memcmp(buffer, check, n) != 0) { errno = EIO; return -1; }
        pos += (off_t)n;
    }
    return 0;
}

/* 匿名暫存檔在驗證後才取得名稱。舊核心若未支援 O_TMPFILE 則使用 mkstemp。 */
static int name_temp(int dst, char *path)
{
    int placeholder = mkstemp(path);
    if (placeholder < 0) return -1;
    close(placeholder);
    if (unlink(path) < 0) return -1;
    if (linkat(dst, "", AT_FDCWD, path, AT_EMPTY_PATH) == 0) return 0;
    char fd_path[64];
    snprintf(fd_path, sizeof(fd_path), "/proc/self/fd/%d", dst);
    return linkat(AT_FDCWD, fd_path, AT_FDCWD, path, AT_SYMLINK_FOLLOW);
}

static int preserve(int src, int dst, const struct stat *st)
{
    struct stat tmp;
    long source_flags = 0, dest_flags = 0;
    if (ioctl(src, FS_IOC_GETFLAGS, &source_flags) < 0 ||
        ioctl(dst, FS_IOC_GETFLAGS, &dest_flags) < 0) return -1;
    if (source_flags != dest_flags) { errno = EOPNOTSUPP; return -1; }
    if (fstat(dst, &tmp) < 0) return -1;
    if ((tmp.st_uid != st->st_uid || tmp.st_gid != st->st_gid) &&
        fchown(dst, st->st_uid, st->st_gid) < 0) return -1;
    if (fchmod(dst, st->st_mode & 07777) < 0 || sync_attrs(dst, src, 1) < 0 ||
        sync_attrs(src, dst, 0) < 0) return -1;
    struct timespec dates[] = {st->st_atim, st->st_mtim};
    if (futimens(dst, dates) < 0 || fsync(dst) < 0 || fstat(dst, &tmp) < 0) return -1;
    if (tmp.st_size != st->st_size || tmp.st_mode != st->st_mode || tmp.st_uid != st->st_uid ||
        tmp.st_gid != st->st_gid || !same_time(tmp.st_mtim, st->st_mtim) ||
        !same_time(tmp.st_atim, st->st_atim)) { errno = EINVAL; return -1; }
    return 0;
}

static void compact(const char *path, int src, const struct stat *st)
{
    int dirfd = -1, dst = -1, has_temp = 0, allocated_zero;
    char *temp = NULL, *parent = NULL;
    blkcnt_t data;
    struct stat current;
    if (st->st_nlink != 1 || st->st_blocks == 0) return;
    if (flock(src, LOCK_EX | LOCK_NB) < 0 || walk_image(src, -1, st, &data, &allocated_zero) < 0)
        goto failure;
    if (!allocated_zero || data >= st->st_blocks) return;
    parent = strdup(path);
    if (!parent) goto failure;
    dirfd = open(dirname(parent), O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    if (dirfd < 0) goto failure;
    if (asprintf(&temp, "%s.sparse.XXXXXX", path) < 0) goto failure;
    dst = openat(dirfd, ".", O_TMPFILE | O_RDWR, 0600);
    if (dst < 0) {
        dst = mkstemp(temp);
        if (dst < 0) goto failure;
        has_temp = 1;
    }
    if (walk_image(src, dst, st, &data, &allocated_zero) < 0 || ftruncate(dst, st->st_size) < 0 ||
        fsync(dst) < 0 || fstat(dst, &current) < 0) goto failure;
    if (current.st_blocks >= st->st_blocks) goto cleanup;
    if (verify_bytes(src, dst, st->st_size) < 0 || preserve(src, dst, st) < 0) goto failure;
    if (fstat(dst, &current) < 0) goto failure;
    if (current.st_blocks >= st->st_blocks) goto cleanup;
    if (!has_temp) {
        if (name_temp(dst, temp) < 0) goto failure;
        has_temp = 1;
    }
    if (close(dst) < 0) { dst = -1; goto failure; }
    dst = -1;
    if (lstat(path, &current) < 0) goto failure;
    if (interrupted || !same_source(st, &current)) {
        fputs("來源已變動或工作中斷，保留既有映像。\n", stderr);
        goto cleanup;
    }
    if (rename(temp, path) < 0) goto failure;
    has_temp = 0;
    if (fsync(dirfd) < 0) perror("同步映像目錄");
    goto cleanup;
failure:
    fprintf(stderr, "保留映像 %s（%s）。\n", path, strerror(errno));
cleanup:
    if (dst >= 0) close(dst);
    if (has_temp) unlink(temp);
    if (dirfd >= 0) close(dirfd);
    free(temp);
    free(parent);
}

/* 列表順序不固定。先比對總長度，再逐名核對，可同時發現額外或遺漏的屬性。 */
static int matching_attrs(int a, int b)
{
    ssize_t size = flistxattr(a, NULL, 0);
    if (size < 0 || flistxattr(b, NULL, 0) != size) return 0;
    if (!size) return 1;
    char *names = malloc((size_t)size);
    if (!names) return 0;
    int equal = flistxattr(a, names, (size_t)size) == size;
    for (ssize_t off = 0; equal && off < size;) {
        char *name = names + off;
        off += (ssize_t)strlen(name) + 1;
        ssize_t n = fgetxattr(a, name, buffer, sizeof buffer);
        equal = n >= 0 && fgetxattr(b, name, check, sizeof check) == n &&
                memcmp(buffer, check, (size_t)n) == 0;
    }
    free(names);
    return equal;
}

/* 僅檢查可否共用 inode。無法完整比對時，呼叫端會保留兩份模型。 */
static int same_model(int a, int b)
{
    struct stat left, right, current;
    long left_flags = 0, right_flags = 0;
    return fstat(a, &left) == 0 && fstat(b, &right) == 0 &&
           S_ISREG(left.st_mode) && left.st_mode == right.st_mode &&
           left.st_dev == right.st_dev && left.st_uid == right.st_uid &&
           left.st_gid == right.st_gid && left.st_size == right.st_size &&
           same_time(left.st_mtim, right.st_mtim) &&
           ioctl(a, FS_IOC_GETFLAGS, &left_flags) == 0 &&
           ioctl(b, FS_IOC_GETFLAGS, &right_flags) == 0 && left_flags == right_flags &&
           matching_attrs(a, b) && verify_bytes(a, b, left.st_size) == 0 &&
           fstat(a, &current) == 0 && same_source(&left, &current) &&
           fstat(b, &current) == 0 && same_source(&right, &current);
}

int main(int argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "--same-model")) {
        int flags = O_RDONLY | O_NOFOLLOW | O_NOATIME | O_NONBLOCK | O_CLOEXEC;
        int a = open(argv[2], flags), b = open(argv[3], flags);
        int equal = a >= 0 && b >= 0 && same_model(a, b);
        if (a >= 0) close(a);
        if (b >= 0) close(b);
        return equal ? 0 : 1;
    }
    if (argc != 2) { fputs("請指定唯讀客體的系統映像。\n", stderr); return 2; }
    struct sigaction action = {.sa_handler = cancel};
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGHUP, &action, NULL);
    int src = open(argv[1], O_RDONLY | O_NOFOLLOW | O_NOATIME | O_NONBLOCK | O_CLOEXEC);
    struct stat st;
    if (src < 0 || fstat(src, &st) < 0) { perror(argv[1]); return 1; }
    if (!S_ISREG(st.st_mode)) { fputs("需要一般映像檔。\n", stderr); return 1; }
    compact(argv[1], src, &st);
    close(src);
    return interrupted ? 1 : 0;
}
