#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <libgen.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* 此工具只處理從位移零開始、具有獨立日誌的離線檔案系統映像。 */
static int clean_filesystem(int fd)
{
    unsigned char sb[256];
    if (pread(fd, sb, sizeof sb, 1024) != sizeof sb) return 0;
    return sb[56] == 0x53 && sb[57] == 0xef && sb[58] == 1 && sb[59] == 0 &&
           !(sb[96] & (4 | 8)) && (!(sb[92] & 4) || sb[224] || sb[225] || sb[226] || sb[227]);
}

static int run_checked(const char *tool, const char *options, const char *src, const char *dst,
                       int diagnostic, const sigset_t *events, const sigset_t *original)
{
    pid_t child = fork();
    if (child < 0) return -1;
    if (child == 0) {
        if (diagnostic >= 0 && dup2(diagnostic, STDERR_FILENO) < 0) _exit(127);
        if (sigprocmask(SIG_SETMASK, original, NULL) == 0)
            execl(tool, tool, options, src, dst, (char *)NULL);
        perror(tool);
        _exit(127);
    }
    int status;
    for (;;) {
        pid_t done = waitpid(child, &status, WNOHANG);
        if (done == child) return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
        if (done == -1 && errno != EINTR) return -1;
        int event = sigwaitinfo(events, NULL);
        if (event == SIGCHLD || (event < 0 && errno == EINTR)) continue;
        kill(child, SIGKILL);
        while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {}
        fputs("複製已中斷或有其他程序要求寫入。\n", stderr);
        return -1;
    }
}

/* e2image 遇到部分資料區塊無法讀取會印出診斷，程序本身仍可能成功結束。 */
static int image_diagnostics_ok(int fd)
{
    char message[2048];
    ssize_t n = pread(fd, message, sizeof message - 1, 0);
    if (n <= 0) return 0;
    message[n] = '\0';
    fputs(message, stderr);
    struct stat log;
    return fstat(fd, &log) == 0 && log.st_size == n && strncmp(message, "e2image ", 8) == 0 &&
           strchr(message, '\n') == message + n - 1;
}

static int still_offline(int fd, const struct stat *before, const char *path)
{
    struct stat now;
    sigset_t pending;
    if (sigpending(&pending) < 0 || sigismember(&pending, SIGIO) || sigismember(&pending, SIGINT) ||
        sigismember(&pending, SIGTERM) || sigismember(&pending, SIGHUP)) return 0;
    return fcntl(fd, F_GETLEASE) == F_RDLCK && lstat(path, &now) == 0 &&
           now.st_dev == before->st_dev && now.st_ino == before->st_ino &&
           now.st_size == before->st_size && now.st_ctim.tv_sec == before->st_ctim.tv_sec &&
           now.st_ctim.tv_nsec == before->st_ctim.tv_nsec;
}

static const char *installed_tool(const char *local, const char *system, const char *alternate)
{
    if (access(local, X_OK) == 0) return local;
    if (access(system, X_OK) == 0) return system;
    return access(alternate, X_OK) == 0 ? alternate : NULL;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        puts("agenticos-ext4-copy SOURCE.ext4 NEW.ext4\n"
             "請先卸載並關閉來源，再以映像擁有者執行。檢查來源與新副本完整性，保留原映像。\n"
             "Copy an offline ext filesystem to a new sparse file after validation. An existing destination is refused.");
        return 0;
    }
    if (argc != 3) {
        fputs("用法：agenticos-ext4-copy 已關閉的來源映像 新副本\n", stderr);
        return 2;
    }
    const char *check = installed_tool("/usr/local/bin/e2fsck", "/sbin/e2fsck", "/usr/sbin/e2fsck");
    const char *image = installed_tool("/usr/local/bin/e2image", "/usr/sbin/e2image", "/sbin/e2image");
    if (!check || !image) {
        fputs("需要安裝含 e2fsck 與 e2image 的系統工具套件。\n", stderr);
        return 1;
    }

    sigset_t events, original;
    sigemptyset(&events);
    sigaddset(&events, SIGIO);
    sigaddset(&events, SIGCHLD);
    sigaddset(&events, SIGTERM);
    sigaddset(&events, SIGINT);
    sigaddset(&events, SIGHUP);
    if (sigprocmask(SIG_BLOCK, &events, &original) < 0) { perror("sigprocmask"); return 1; }
    /* 即使呼叫端忽略 SIGCHLD 或 SIGIO，仍由本程序接收子程序與租約通知。 */
    struct sigaction notification = {.sa_handler = SIG_DFL};
    sigemptyset(&notification.sa_mask);
    if (sigaction(SIGCHLD, &notification, NULL) || sigaction(SIGIO, &notification, NULL)) {
        perror("sigaction");
        return 1;
    }

    int src = open(argv[1], O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    struct stat before;
    if (src < 0 || fstat(src, &before) < 0) { perror(argv[1]); return 1; }
    if (!S_ISREG(before.st_mode)) { fputs("來源必須是一般映像檔。\n", stderr); return 1; }
    /* 唯讀開啟來源。先確認任何讀者、寫者或 loop 裝置均未開啟，再降級租約讓檢查工具讀取。 */
    if (fcntl(src, F_SETOWN, getpid()) < 0 || fcntl(src, F_SETLEASE, F_WRLCK) < 0 ||
        fcntl(src, F_SETLEASE, F_RDLCK) < 0) {
        perror("無法獨占來源，請先關閉映像或檢查檔案系統租約");
        return 1;
    }
    if (!clean_filesystem(src)) {
        fputs("需要已正常卸載、日誌位於映像內的完整 ext 檔案系統。\n", stderr);
        return 1;
    }
    const char *outname = strrchr(argv[2], '/');
    outname = outname ? outname + 1 : argv[2];
    if (!*outname || !strcmp(outname, ".") || !strcmp(outname, "..")) return 2;
    char *outpath = strdup(argv[2]);
    if (!outpath) return 1;
    int dir = open(dirname(outpath), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    free(outpath);
    if (dir < 0) { perror(argv[2]); return 1; }
    struct stat published;
    if (fstatat(dir, outname, &published, AT_SYMLINK_NOFOLLOW) == 0) {
        fputs("目的檔已存在。\n", stderr);
        return 1;
    }
    if (errno != ENOENT) { perror(argv[2]); return 1; }

    char srcpath[64], dstpath[96], staging[96];
    snprintf(srcpath, sizeof srcpath, "/proc/self/fd/%d", src);
    if (run_checked(check, "-fn", srcpath, NULL, -1, &events, &original) < 0) return 1;
    /* e2image 對不存在的目的檔也會跳過已配置但全零的區塊。 */
    snprintf(staging, sizeof staging, "/proc/self/fd/%d/.agenticos-ext4-copy.XXXXXX", dir);
    if (!mkdtemp(staging)) { perror("建立暫存目錄"); return 1; }
    int stage = open(staging, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    int dst = -1, diagnostic = -1, result = 1;
    struct stat after;
    if (stage < 0) { perror(staging); goto cleanup; }
    diagnostic = openat(stage, "log", O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (diagnostic < 0) { perror("建立診斷檔"); goto cleanup; }
    snprintf(dstpath, sizeof dstpath, "/proc/self/fd/%d/image", stage);
    if (!still_offline(src, &before, argv[1])) goto cleanup;
    int copied = run_checked(image, "-ra", srcpath, dstpath, diagnostic, &events, &original);
    if (!image_diagnostics_ok(diagnostic) || copied < 0) goto cleanup;
    dst = openat(stage, "image", O_RDONLY | O_NOFOLLOW);
    if (dst < 0) { perror("開啟副本"); goto cleanup; }
    snprintf(dstpath, sizeof dstpath, "/proc/self/fd/%d", dst);
    if (run_checked(check, "-fn", dstpath, NULL, -1, &events, &original) < 0 ||
        !still_offline(src, &before, argv[1])) {
        fputs("來源狀態或副本檢查失敗。\n", stderr);
        goto cleanup;
    }
    if (fsync(dst) < 0 || fstat(dst, &after) < 0) { perror("同步副本"); goto cleanup; }
    if (before.st_size != after.st_size) { fputs("來源與檔案系統的長度不符。\n", stderr); goto cleanup; }
    if (!still_offline(src, &before, argv[1])) goto cleanup;
    /* 包含複製期間才加入並持續開啟的唯讀使用者或 loop 掛載。 */
    if (fcntl(src, F_SETLEASE, F_WRLCK) < 0) { perror("來源已重新開啟"); goto cleanup; }
    /* 以已驗證的 inode 發布，即使目的名稱同時被建立也會回報 EEXIST。 */
    if (linkat(AT_FDCWD, dstpath, dir, outname, AT_SYMLINK_FOLLOW) < 0) {
        perror("建立新副本"); goto cleanup;
    }
    printf("來源配置 %" PRIuMAX " bytes，副本配置 %" PRIuMAX " bytes，邏輯長度 %" PRIuMAX " bytes。\n",
           (uintmax_t)before.st_blocks * 512, (uintmax_t)after.st_blocks * 512, (uintmax_t)after.st_size);
    result = 0;
cleanup:
    if (diagnostic >= 0) close(diagnostic);
    if (dst >= 0) close(dst);
    if (stage >= 0) {
        if (unlinkat(stage, "image", 0) < 0 && errno != ENOENT) perror("清除暫存映像");
        if (unlinkat(stage, "log", 0) < 0 && errno != ENOENT) perror("清除診斷檔");
        close(stage);
    }
    if (rmdir(staging) < 0) perror("清除暫存目錄");
    if (fsync(dir) < 0 && !result) { perror("副本已建立，目錄同步失敗"); result = 1; }
    close(dir);
    close(src);
    return result;
}
