/* 驗證 Agent 停讀時，桌面仍能處理其他事件並保留完整訊框。 */
#define _GNU_SOURCE
#undef NDEBUG
#include "../linux/shell/desktop-wire.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <time.h>

static struct DesktopWire queue;
static void enqueue(const uint8_t *header,unsigned h,const char *body,unsigned n) {
    assert(wire_enqueue(&queue,header,h,body,n));
}
const Hardware hal = {.write_frame=enqueue};
size_t length(const char *s) { return strlen(s); }
void on_frame(char type,const char *text) { (void)type; (void)text; assert(0); }
static uint64_t micros(void) {
    struct timespec ts;
    assert(!clock_gettime(CLOCK_MONOTONIC,&ts));
    return (uint64_t)ts.tv_sec*1000000+ts.tv_nsec/1000;
}
static void check_batch(int fd,int peer,bool hold) {
    const unsigned sizes[]={0,16384,16384,65534,65535,2097152,13,0,8000};
    size_t bytes=0;
    uint8_t *expected=malloc(3*1024*1024);
    assert(expected);
    for (unsigned i=0;i<sizeof sizes/sizeof *sizes;i++) {
        unsigned n=sizes[i];
        uint8_t type=n>16384?APP_IMPORT_FRAME:'X';
        char *body=malloc(n+1);
        assert(body);
        for (unsigned j=0;j<n;j++) body[j]=(char)('!'+(i+j)%90);
        body[n]=0;
        send_frame(type,body);
        uint8_t prefix[]={0xa5,0x5a,type,n>=65535?255:n&255,n>=65535?255:n>>8};
        memcpy(expected+bytes,prefix,5);
        bytes+=5;
        if (n>=65535) for (unsigned k=0;k<4;k++) expected[bytes++]=n>>(k*8);
        memcpy(expected+bytes,body,n);
        bytes+=n;
        free(body);
        if (!i) assert(!queue.allocated);
    }
    assert(queue.allocated && queue.allocated<=WIRE_HEAP_LIMIT);
    assert(wire_flush(&queue,fd) && queue.head);
    if (hold) {
        int timer=timerfd_create(CLOCK_MONOTONIC,TFD_CLOEXEC);
        struct itimerspec interval={{0,10000000},{0,10000000}};
        assert(timer>=0 && !timerfd_settime(timer,0,&interval,NULL));
        uint64_t begin=micros(), worst=0;
        unsigned ticks=0;
        while (micros()-begin < 2150000) {
            struct pollfd events[]={wire_waiter(&queue,fd),{timer,POLLIN,0}};
            assert(poll(events,2,500)==1 && !events[0].revents && events[1].revents==POLLIN);
            uint64_t elapsed;
            assert(read(timer,&elapsed,sizeof elapsed)==sizeof elapsed);
            ticks++;
            uint64_t start=micros();
            assert(wire_flush(&queue,fd) && queue.head);
            uint64_t took=micros()-start;
            if (took>worst) worst=took;
        }
        close(timer);
        printf("停讀 %llu 毫秒，計時事件 %u 次，最慢非阻塞重試 %llu 微秒\n",
               (unsigned long long)((micros()-begin)/1000),ticks,(unsigned long long)worst);
        assert(ticks>100 && worst<100000);
    }
    size_t got=0;
    while (got<bytes) {
        struct pollfd events[]={wire_waiter(&queue,fd),{peer,POLLIN,0}};
        assert(poll(events,2,1000)>0);
        if (events[0].revents) assert(wire_flush(&queue,fd));
        if (events[1].revents) {
            uint8_t chunk[8192];
            ssize_t n=read(peer,chunk,sizeof chunk);
            assert(n>0 && got+(size_t)n<=bytes && !memcmp(chunk,expected+got,n));
            got+=n;
        }
    }
    assert(!queue.head && !queue.tail && !queue.allocated && wire_waiter(&queue,fd).fd==-1);
    free(expected);
}
static void check_limit(void) {
    int sink=open("/dev/null",O_WRONLY|O_NONBLOCK);
    assert(sink>=0);
    char *body=malloc(APP_MANIFEST_LIMIT+1);
    assert(body);
    memset(body,'x',APP_MANIFEST_LIMIT);
    body[APP_MANIFEST_LIMIT]=0;
    send_frame(APP_IMPORT_FRAME,body);
    assert(queue.head && queue.allocated==APP_MANIFEST_LIMIT+9);
    size_t used=queue.allocated;
    uint8_t header[9]={0xa5,0x5a,APP_IMPORT_FRAME,255,255,0,0,0,4};
    assert(!memcmp(queue.head->bytes,header,sizeof header));
    assert(!wire_enqueue(&queue,header,sizeof header,body,APP_MANIFEST_LIMIT) && errno==ENOBUFS);
    assert(queue.allocated==used && queue.tail==queue.head && queue.head->end==used);
    free(body);
    send_frame('Z',"");
    assert(wire_flush(&queue,sink) && queue.head->start==WIRE_BURST);
    while (queue.head) assert(wire_flush(&queue,sink));
    assert(!queue.allocated && !queue.tail);
    close(sink);
    puts("最大匯入訊框、積壓上限與每輪寫入預算通過");
}
int main(void) {
    int pair[2], size=4096;
    assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK,0,pair));
    assert(!setsockopt(pair[0],SOL_SOCKET,SO_SNDBUF,&size,sizeof size));
    check_batch(pair[0],pair[1],true);
    check_batch(pair[0],pair[1],false);
    check_limit();
    close(pair[0]);
    close(pair[1]);
    puts("短訊框、延伸長度、部分寫入、順序、佇列重用與記憶體回收通過");
}
