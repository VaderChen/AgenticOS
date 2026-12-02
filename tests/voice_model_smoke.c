#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <unistd.h>

static void expect(const char *tool, int equal)
{
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) { execl(tool, tool, "--same-model", "a", "b", (char *)NULL); _exit(127); }
    int status;
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status));
    assert(WEXITSTATUS(status) == (equal ? 0 : 1));
}

/* 離線共用模型前，套件內容和會影響存取行為的檔案屬性須一致。 */
int main(int argc, char **argv)
{
    assert(argc == 2);
    char *tool = realpath(argv[1], NULL);
    char dir[] = "/tmp/agenticos-model-XXXXXX";
    assert(tool && mkdtemp(dir) && chdir(dir) == 0);
    umask(022);
    int a = open("a", O_CREAT|O_EXCL|O_RDWR, 0640);
    int b = open("b", O_CREAT|O_EXCL|O_RDWR, 0640);
    struct timespec dates[] = {{1600000000, 10}, {1600000000, 20}};
    assert(a >= 0 && b >= 0 && write(a, "A", 1) == 1 && write(b, "A", 1) == 1);
    assert(futimens(a, dates) == 0 && futimens(b, dates) == 0);
    expect(tool, 1);
    assert(fsetxattr(a, "user.voice", "A", 1, 0) == 0);
    expect(tool, 0);
    assert(fsetxattr(b, "user.other", "A", 1, 0) == 0);
    expect(tool, 0);
    assert(fremovexattr(b, "user.other") == 0 && fsetxattr(b, "user.voice", "B", 1, 0) == 0);
    expect(tool, 0);
    assert(fsetxattr(b, "user.voice", "A", 1, 0) == 0);
    expect(tool, 1);
    dates[1].tv_nsec++;
    assert(futimens(b, dates) == 0);
    expect(tool, 0);
    assert(futimens(a, dates) == 0 && fchmod(b, 0600) == 0);
    expect(tool, 0);
    assert(fchmod(b, 0640) == 0 && pwrite(b, "B", 1, 0) == 1 && futimens(b, dates) == 0);
    expect(tool, 0);
    assert(close(a) == 0 && close(b) == 0 && unlink("a") == 0 && unlink("b") == 0);
    assert(chdir("/") == 0 && rmdir(dir) == 0);
    free(tool);
    return 0;
}
