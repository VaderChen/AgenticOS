/* 使用獨立的父子程序核對類別、常駐頁數、快取及程序退出。 */
#undef NDEBUG
#include "../linux/monitor/gpu-clients.c"
#include <assert.h>
#include <sys/prctl.h>
#include <sys/wait.h>

static struct GpuRoots roots;
void browser_gpu_root(struct GpuRoots *r) { r->browser=roots.browser; }
void webview_gpu_roots(struct GpuRoots *r) { r->chat=roots.chat; }
static volatile unsigned char pages[4*1024*1024];
static void observe(struct EngineScan *scan,unsigned node,const char *data) {
    FILE *file=fmemopen((void *)data,strlen(data),"r");
    assert(file);
    read_counters(scan,node,file);
    fclose(file);
}
static void check_engines(void) {
    struct EngineScan scan={0};
    struct GpuClients *s=&scan.result;
    const char *active="drm-client-id:\t19\ndrm-engine-gfx:\t12345678901 ns\n"
                       "drm-engine-capacity-gfx:\t2\ndrm-engine-compute:\t99 ns\n";
    observe(&scan,0,active);
    observe(&scan,0,active);
    assert(s->engine_ns[0]==12345679000ULL && s->reporting[0]==1 && !s->incomplete[0]);
    observe(&scan,1,active);
    assert(s->engine_ns[1]==s->engine_ns[0] && s->reporting[1]==1);
    observe(&scan,0,"drm-client-id: 12\ndrm-engine-video: 50 ns\n");
    assert(s->engine_ns[0]==12345679050ULL && s->reporting[0]==2);
    observe(&scan,2,"drm-client-id: 0\ndrm-engine-gfx: 0 ns\n");
    assert(!s->engine_ns[2] && s->reporting[2]==1 && !s->incomplete[2]);
    const char *bad[]={"drm-client-id: 3\n","drm-engine-gfx: 1 ns\n",
        "drm-client-id: 8\ndrm-engine-gfx: 5 ticks\n",
        "drm-client-id: 2\ndrm-engine-video: -4 ns\n",
        "drm-client-id: 9\ndrm-engine-copy: 18446744073709551615 ns\ndrm-engine-gfx: 1 ns\n"};
    for (unsigned i=0;i<sizeof bad/sizeof bad[0];i++) {
        s->incomplete[3]=0;
        observe(&scan,3,bad[i]);
        assert(!s->reporting[3] && !s->engine_ns[3] && s->incomplete[3]);
    }
    puts("GPU 引擎計時去重、跨節點、零值、缺漏與溢位通過");
}
static void check_buffers(void) {
    struct EngineScan scan={.result={.count=1,.nodes={{GPU_BROWSER,128}}}};
    const char *sample="drm-client-id: 3\ndrm-memory-vram: 128 KiB\ndrm-resident-vram: 1 MiB\n"
        "drm-resident-gtt: 8 KiB\ndrm-memory-gtt: 8 KiB\ndrm-resident-cpu: 256\n"
        "drm-total-vram: 12 MiB\ndrm-shared-vram: 2 KiB\ndrm-engine-gfx: 4 ns\n";
    observe(&scan,0,sample);
    observe(&scan,0,sample);
    observe(&scan,1,sample);
    struct GpuBuffers *b=scan.result.buffers;
    assert(b->bytes[GPU_RESIDENT]==1048576+8192+256 && !b->incomplete);
    assert(b->reporting[GPU_RESIDENT]==1 && b->bytes[GPU_VRAM]==1048576 && b->bytes[GPU_GTT]==8192);
    assert(!memcmp(b,b+1,sizeof *b));
    observe(&scan,0,"drm-client-id: 7\ndrm-memory-vram0: 0 KiB\n");
    assert(b->reporting[GPU_VRAM]==2 && b->reporting[GPU_GTT]==1 && !b->incomplete);
    assert(scan.result.reporting[0]==1 && scan.result.incomplete[0]);
    struct EngineScan next=scan;
    measure_interval(&next,&scan,1000);
    assert(next.result.interval_ms[0]==1000 && !next.result.delta_ns[0]);
    observe(&scan,2,"drm-client-id: 8\ndrm-resident-gtt: 18446744073709551615 KiB\ndrm-engine-gfx: 8 ns\n");
    assert(!b[2].reporting[0] && b[2].incomplete && scan.result.engine_ns[2]==8 && !scan.result.incomplete[2]);
    observe(&scan,3,"drm-client-id: 1\ndrm-resident-gtt: 4 KB\n");
    assert(!b[3].reporting[0] && b[3].incomplete);
    puts("DRM 常駐記憶體單位、別名、去重、零值、溢位與獨立缺值通過");
}
static void check_rates(void) {
    struct EngineScan prev={.result={.count=2,.nodes={{0,128},{0,129}}}};
    struct EngineScan next={.result={.count=2,.nodes={{0,129},{0,128}}}};
    const char *same="drm-client-id: 2\ndrm-engine-gfx: 100 ns\n";
    observe(&prev,0,same);
    observe(&prev,1,same);
    observe(&prev,1,"drm-client-id: 3\ndrm-engine-gfx: 50 ns\n");
    observe(&next,0,"drm-client-id: 3\ndrm-engine-gfx: 500 ns\n");
    observe(&next,0,same);
    observe(&next,1,same);
    struct EngineScan s=next;
    measure_interval(&s,&prev,1000);
    assert(s.result.interval_ms[0]==1000 && s.result.delta_ns[0]==450);
    assert(s.result.interval_ms[1]==1000 && !s.result.delta_ns[1]);
    for (int i=0;i<7;i++) {
        s=next;
        if (i==0) s.ids[1]=7;
        if (i==1) { s.totals[1]--; s.result.engine_ns[0]--; }
        if (i==2) s.result.incomplete[0]=1;
        if (i==3) s.result.partial=1;
        if (i==4) s.result.reporting[0]--;
        measure_interval(&s,&prev,i==5?999:i==6?5001:5000);
        assert(!s.result.interval_ms[0] && !s.result.delta_ns[0]);
    }
    s=next;
    s.result.incomplete[0]=prev.result.incomplete[1]=1;
    measure_interval(&s,&prev,1500);
    assert(s.result.interval_ms[0]==1500 && s.result.delta_ns[0]==450 && s.result.incomplete[0]);
    puts("引擎速率跨節點重排、閒置、區間、客戶端更換與計數器重設通過");
}
int main(void) {
    check_rates();
    check_engines();
    check_buffers();
    int pipefd[2];
    assert(pipe(pipefd)==0);
    assert(!prctl(PR_SET_NAME,"chrome",0,0,0));
    pid_t child=fork();
    assert(child>=0);
    if (!child) {
        close(pipefd[0]);
        assert(!prctl(PR_SET_NAME,"Xvnc",0,0,0));
        for (unsigned i=0;i<sizeof pages;i+=4096) pages[i]=1;
        assert(write(pipefd[1],"x",1)==1);
        alarm(10);
        pause();
        _exit(1);
    }
    close(pipefd[1]);
    char ready;
    assert(read(pipefd[0],&ready,1)==1);
    close(pipefd[0]);
    roots.browser=getpid();
    struct GpuClients s;
    assert(!gpu_clients_read(&s,false));
    for (int i=0;i<200;i++) {
        usleep(5000);
        if (gpu_clients_read(&s,false)) break;
        assert(i<199);
    }
    assert(s.active==3 && s.sampled[GPU_BROWSER]==1 && s.sampled[GPU_X11]==1);
    assert(s.rss[GPU_X11]>=3*1024*1024 && !s.sampled[GPU_WEB] && !s.rss[GPU_CHAT]);
    assert(s.anon[GPU_X11]>=3*1024*1024 && s.anon[GPU_X11]<=s.rss[GPU_X11]);
    assert(!s.anon[GPU_CHAT] && !s.anon[GPU_WEB]);
    assert(gpu_clients_read(&s,true));
    roots=(struct GpuRoots){.chat=getpid()};
    s=scan_clients(&roots).result;
    assert(s.active==8 && s.sampled[GPU_CHAT]==2 && s.rss[GPU_CHAT]>=3*1024*1024);
    assert(s.anon[GPU_CHAT]>=3*1024*1024 && s.anon[GPU_CHAT]<=s.rss[GPU_CHAT]);
    uint64_t before=s.anon[GPU_CHAT];
    kill(child,SIGTERM);
    assert(waitpid(child,NULL,0)==child);
    s=scan_clients(&roots).result;
    assert(s.sampled[GPU_CHAT]==1 && s.anon[GPU_CHAT]<before);
    roots=(struct GpuRoots){0};
    assert(gpu_clients_read(&s,false) && !s.active && !s.sampled[GPU_BROWSER]);
    puts("繪圖程序記憶體分組、快取與關閉後清除通過");
}
