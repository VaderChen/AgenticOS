/* 驗證 ARM64 事件通知、描述符生命週期與跨程序資料庫鎖。 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/syscall.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

static volatile sig_atomic_t received;
static void record_signal(int n) { received = n; }

/* 子程序等到確認才繼續，避免關閉描述符或退出掩蓋漏掉的喚醒。 */
static int mixed_wait(void) {
    int packet[2], ack[2], idle[2];
    int e = epoll_create1(0), counter = eventfd(0, EFD_NONBLOCK);
    CHECK(e >= 0 && counter >= 0 && !pipe(ack) && !pipe(idle));
    CHECK(!socketpair(AF_UNIX, SOCK_SEQPACKET, 0, packet));
    struct epoll_event ev = {.events = EPOLLIN, .data.u64 = 1};
    CHECK(!epoll_ctl(e, EPOLL_CTL_ADD, idle[0], &ev));
    ev.data.u64 = 2;
    CHECK(!epoll_ctl(e, EPOLL_CTL_ADD, counter, &ev));
    pid_t child = fork();
    CHECK(child >= 0);
    char byte;
    if (!child) {
        usleep(10000);
        CHECK(!eventfd_write(counter, 3));
        CHECK(read(ack[0], &byte, 1) == 1 && byte == 'a');
        usleep(10000);
        CHECK(send(packet[1], "x", 1, 0) == 1);
        CHECK(read(ack[0], &byte, 1) == 1 && byte == 'b');
        _exit(0);
    }
    eventfd_t value;
    CHECK(epoll_wait(e, &ev, 1, 1000) == 1 && ev.data.u64 == 2);
    CHECK(!eventfd_read(counter, &value) && value == 3);
    CHECK(write(ack[1], "a", 1) == 1);
    struct pollfd watch[] = {{idle[0], POLLIN, 0}, {packet[0], POLLIN, 0}};
    CHECK(poll(watch, 2, 1000) == 1 && !watch[0].revents && watch[1].revents == POLLIN);
    CHECK(recv(packet[0], &byte, 1, 0) == 1 && byte == 'x');
    CHECK(write(ack[1], "b", 1) == 1);
    int status;
    CHECK(waitpid(child, &status, 0) == child && !status);
    CHECK(!close(counter) && !close(e) && !close(packet[0]) && !close(packet[1]));
    CHECK(!close(ack[0]) && !close(ack[1]) && !close(idle[0]) && !close(idle[1]));
    return 0;
}

int main(void) {
    int result = mixed_wait();
    if (result) return result;
    int e = epoll_create1(EPOLL_CLOEXEC), counter = eventfd(0, EFD_NONBLOCK);
    CHECK(e >= 0 && counter >= 0 && fcntl(e, F_GETFD) == FD_CLOEXEC);
    struct epoll_event ev = {.events = EPOLLIN | EPOLLONESHOT, .data.u64 = 0xaabbccdd12345678ULL};
    struct epoll_event out[2];
    CHECK(!epoll_ctl(e, EPOLL_CTL_ADD, counter, &ev));
    CHECK(epoll_ctl(e, EPOLL_CTL_ADD, counter, &ev) < 0 && errno == EEXIST);
    CHECK(!epoll_wait(e, out, 2, 2));
    int copy = dup(counter);
    CHECK(copy >= 0 && !close(counter));
    int reused = eventfd(0, 0);
    CHECK(reused == counter);
    CHECK(!epoll_ctl(e, EPOLL_CTL_ADD, reused, &ev));
    CHECK(!epoll_ctl(e, EPOLL_CTL_DEL, reused, NULL));
    CHECK(!eventfd_write(copy, 1));
    CHECK(epoll_wait(e, out, 2, 0) == 1 && out[0].data.u64 == ev.data.u64);
    CHECK(!epoll_wait(e, out, 1, 0) && !close(copy));
    fd_set reads, writes;
    struct timespec zero = {0};
    FD_ZERO(&reads);
    FD_SET(reused, &reads);
    writes = reads;
    CHECK(!eventfd_write(reused, 1));
    CHECK(syscall(SYS_pselect6, reused+1, &reads, &writes, NULL, &zero, NULL) == 2);
    CHECK(FD_ISSET(reused, &reads) && FD_ISSET(reused, &writes));
    eventfd_t value;
    CHECK(!eventfd_read(reused, &value) && value == 1);
    CHECK(!syscall(SYS_pselect6, reused+1, &reads, NULL, NULL, &zero, NULL));
    CHECK(!FD_ISSET(reused, &reads));
    /* 同一個 timespec 橫跨兩個客體頁，改變其中一頁的權限後不得沿用舊結果。 */
    long page = sysconf(_SC_PAGESIZE);
    CHECK(page > 0);
    char *mapping = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(mapping != MAP_FAILED);
    struct timespec *split = (struct timespec *)(mapping + page - sizeof(long));
    *split = zero;
    CHECK(!syscall(SYS_pselect6, 0, NULL, NULL, NULL, split, NULL));
    CHECK(!mprotect(mapping + page, page, PROT_NONE));
    CHECK(syscall(SYS_pselect6, 0, NULL, NULL, NULL, split, NULL) < 0 && errno == EFAULT);
    CHECK(!mprotect(mapping + page, page, PROT_READ | PROT_WRITE));
    CHECK(!syscall(SYS_pselect6, 0, NULL, NULL, NULL, split, NULL));
    CHECK(!munmap(mapping, 2 * page));
    /* 暫時解除封鎖的信號應打斷等待，從處理函式返回後再恢復原遮罩。 */
    struct sigaction action = {.sa_handler = record_signal};
    CHECK(!sigaction(SIGUSR1, &action, NULL));
    sigset_t blocked, previous, current;
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGUSR1);
    CHECK(!sigprocmask(SIG_BLOCK, &blocked, &previous));
    CHECK(!kill(getpid(), SIGUSR1) && !received);
    struct timespec limit = {1, 0};
    struct { sigset_t *mask; size_t size; } arg = {&previous, 8};
    CHECK(syscall(SYS_pselect6, 0, NULL, NULL, NULL, &limit, &arg) < 0 && errno == EINTR);
    CHECK(received == SIGUSR1 && !sigprocmask(SIG_SETMASK, &previous, &current));
    CHECK(sigismember(&current, SIGUSR1) == 1);
    int edge[2];
    CHECK(!pipe2(edge, O_NONBLOCK));
    ev.events = EPOLLET;
    CHECK(!epoll_ctl(e, EPOLL_CTL_ADD, edge[0], &ev));
    ev.events |= EPOLLIN;
    CHECK(!epoll_ctl(e, EPOLL_CTL_MOD, edge[0], &ev));
    int reader = dup(edge[0]);
    CHECK(reader >= 0 && !close(edge[0]));
    FD_SET(edge[0], &reads);
    CHECK(syscall(SYS_pselect6, edge[0]+1, &reads, NULL, NULL, &zero, NULL) < 0 && errno == EBADF);
    for (int i = 0; i < 2; i++) {
        char byte;
        CHECK(write(edge[1], "x", 1) == 1);
        CHECK(epoll_wait(e, out, 1, 100) == 1 && (out[0].events & EPOLLIN));
        CHECK(!epoll_wait(e, out, 1, 0));
        CHECK(read(reader, &byte, 1) == 1 && byte == 'x');
    }
    CHECK(!close(edge[1]));
    CHECK(epoll_wait(e, out, 1, 100) == 1 && (out[0].events & EPOLLHUP));
    CHECK(!close(reader));
    int pair[2], pipefd[2];
    CHECK(!socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair) && !pipe(pipefd));
    ev.events = EPOLLIN | EPOLLRDHUP;
    CHECK(!epoll_ctl(e, EPOLL_CTL_ADD, pair[0], &ev));
    CHECK(!close(pair[1]) && epoll_wait(e, out, 1, 0) == 1 && (out[0].events & EPOLLRDHUP));
    CHECK(!close(pair[0]));
    ev.events = EPOLLIN;
    CHECK(!epoll_ctl(e, EPOLL_CTL_ADD, pipefd[0], &ev));
    ev.data.u64 = 2;
    CHECK(!epoll_ctl(e, EPOLL_CTL_MOD, pipefd[0], &ev));
    int file = open("/tmp/lock", O_CREAT | O_RDWR, 0600);
    struct flock lock = {.l_type = F_WRLCK, .l_start = 2, .l_len = 16};
    CHECK(file >= 0 && !fcntl(file, F_SETLK, &lock));
    lock.l_type = F_UNLCK; lock.l_start = 4; lock.l_len = 4;
    CHECK(!fcntl(file, F_SETLK, &lock));
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (!pid) {
        lock.l_type = F_WRLCK;
        CHECK(!fcntl(file, F_SETLK, &lock));
        lock.l_start = 8;
        CHECK(fcntl(file, F_SETLK, &lock) < 0 && errno == EAGAIN);
        CHECK(!fcntl(file, F_GETLK, &lock) && lock.l_pid == getppid());
        CHECK(write(pipefd[1], "a", 1) == 1);
        _exit(0);
    }
    FD_ZERO(&reads);
    FD_SET(pipefd[0], &reads);
    struct timespec deadline = {1, 0};
    CHECK(syscall(SYS_pselect6, pipefd[0]+1, &reads, NULL, NULL, &deadline, NULL) == 1);
    CHECK(FD_ISSET(pipefd[0], &reads) && deadline.tv_sec == 0);
    CHECK(epoll_wait(e, out, 2, 1000) == 1 && out[0].data.u64 == 2);
    int status;
    CHECK(waitpid(pid, &status, 0) == pid && !status);
    CHECK(!eventfd_write(reused, 1));
    ev.data.u64 = 3;
    CHECK(!epoll_ctl(e, EPOLL_CTL_ADD, reused, &ev));
    CHECK(epoll_wait(e, out, 1, 0) == 1 && out[0].data.u64 == 2);
    CHECK(epoll_wait(e, out, 1, 0) == 1 && out[0].data.u64 == 3);
    CHECK(!close(file) && !unlink("/tmp/lock"));
    const char proof[] = "AOS_ARM64_EPOLL_PASS\n";
    CHECK(write(2, proof, sizeof proof - 1) == sizeof proof - 1);
    return 0;
}
