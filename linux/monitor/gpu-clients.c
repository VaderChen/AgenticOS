#define _GNU_SOURCE
#include "gpu-clients.h"
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* 只沿桌面啟動的工作階段向下查詢，不讀命令列或視窗內容。 */
static int add_node(struct GpuClients *out,unsigned role,unsigned minor) {
    for (unsigned i=0;i<out->count;i++)
        if (out->nodes[i].role==role && out->nodes[i].minor==minor) return (int)i;
    if (out->count==GPU_NODES) { out->partial|=1u<<role; return -1; }
    char path[96];
    snprintf(path,sizeof path,"/sys/class/drm/renderD%u/device/vendor",minor);
    FILE *f=fopen(path,"re");
    unsigned vendor=0;
    if (f) {
        if (fscanf(f,"%x",&vendor)!=1 || vendor>65535) vendor=0;
        fclose(f);
    }
    out->nodes[out->count]=(struct GpuNode){role,minor,vendor>>8,vendor&255};
    return out->count++;
}
/* statm 常駐頁數扣掉檔案及共享記憶體頁得到匿名頁估計量。同一次讀取，不掃描頁表。 */
static void read_memory(struct GpuClients *out,pid_t pid,unsigned role) {
    char path[64];
    snprintf(path,sizeof path,"/proc/%d/statm",pid);
    FILE *file=fopen(path,"re");
    unsigned long long total,pages,shared;
    long size=sysconf(_SC_PAGESIZE);
    if (file && size>0 && fscanf(file,"%llu %llu %llu",&total,&pages,&shared)==3 && shared<=pages &&
        pages<=(UINT64_MAX-out->rss[role])/(uint64_t)size) {
        out->rss[role]+=pages*(uint64_t)size;
        out->anon[role]+=(pages-shared)*(uint64_t)size;
        out->sampled[role]++;
    } else out->partial|=1u<<role;
    if (file) fclose(file);
}
/* 同一繪圖客戶端可跨執行緒或程序共用描述符。只為相鄰兩次取樣核對識別碼。 */
enum { ENGINE_LIMIT=256 };
struct EngineScan {
    struct GpuClients result;
    uint64_t ids[ENGINE_LIMIT], totals[ENGINE_LIMIT];
    uint8_t nodes[ENGINE_LIMIT];
    bool timed[ENGINE_LIMIT];
    unsigned seen, attempts;
};
static bool counter_value(const char *s,const char *unit,uint64_t *value) {
    s+=strspn(s," \t");
    if (*s<'0' || *s>'9') return false;
    errno=0;
    char *end;
    unsigned long long n=strtoull(s,&end,10);
    if (errno || (*unit && *end!=' ' && *end!='\t')) return false;
    end+=strspn(end," \t");
    size_t len=strlen(unit);
    if (strncmp(end,unit,len) || end[len+strspn(end+len," \r\t\n")]) return false;
    *value=n;
    return true;
}
/* fdinfo 可能同時列出 drm-memory-* 別名。依區域合併，優先使用 drm-resident-*。
   不把尚未配置實體空間的 drm-total-* 或已包含在常駐量的共享頁重複加總。 */
enum { REGION_LIMIT=32 };
struct Regions {
    struct { char name[49]; uint64_t bytes; bool modern; } entries[REGION_LIMIT];
    unsigned count;
};
static bool read_region(struct Regions *r,char *name,bool modern) {
    char *colon=strchr(name,':');
    if (!colon || colon==name || (size_t)(colon-name)>=sizeof r->entries[0].name) return false;
    *colon=0;
    unsigned i=0;
    while (i<r->count && strcmp(name,r->entries[i].name)) i++;
    if (i==REGION_LIMIT) return false;
    if (i<r->count) {
        if (r->entries[i].modern==modern) return false;
        if (!modern) return true;
    }
    const char *raw=colon+1;
    uint64_t n;
    if (counter_value(raw,"KiB",&n)) {
        if (n>UINT64_MAX/1024) return false;
        n*=1024;
    } else if (counter_value(raw,"MiB",&n)) {
        if (n>UINT64_MAX/1048576) return false;
        n*=1048576;
    } else if (!counter_value(raw,"",&n)) return false;
    if (i==r->count) {
        strcpy(r->entries[i].name,name);
        r->count++;
    }
    r->entries[i].bytes=n;
    r->entries[i].modern=modern;
    return true;
}
static bool numbered_region(const char *name,const char *prefix) {
    size_t len=strlen(prefix);
    return !strncmp(name,prefix,len) && !name[len+strspn(name+len,"0123456789")];
}
static bool add_regions(struct GpuBuffers *out,const struct Regions *r) {
    if (!r->count) return false;
    struct GpuBuffers next=*out;
    bool seen[GPU_MEMORY_FIELDS]={true};
    for (unsigned i=0;i<r->count;i++) {
        const char *name=r->entries[i].name;
        uint64_t amount=r->entries[i].bytes;
        if (amount>UINT64_MAX-next.bytes[GPU_RESIDENT]) return false;
        next.bytes[GPU_RESIDENT]+=amount;
        unsigned type=numbered_region(name,"vram") ? GPU_VRAM :
                      numbered_region(name,"gtt") ? GPU_GTT : GPU_RESIDENT;
        if (type!=GPU_RESIDENT) {
            next.bytes[type]+=amount;
            seen[type]=true;
        }
    }
    for (unsigned i=0;i<GPU_MEMORY_FIELDS;i++)
        if (seen[i]) next.reporting[i]++;
    *out=next;
    return true;
}
static void read_counters(struct EngineScan *scan,unsigned node,FILE *file) {
    struct GpuClients *out=&scan->result;
    struct GpuBuffers *buffers=&out->buffers[node];
    char line[512];
    struct Regions regions;
    regions.count=0;
    bool identified=false,reported=false,bad_time=false,bad_memory=false;
    uint64_t id=0,total=0;
    unsigned lines=0;
    while (fgets(line,sizeof line,file)) {
        if (++lines>256 || (!strchr(line,'\n') && !feof(file))) goto incomplete;
        if (!strncmp(line,"drm-client-id:",14)) {
            if (identified || !counter_value(line+14,"",&id)) goto incomplete;
            identified=true;
        } else if (!strncmp(line,"drm-engine-",11) && strncmp(line,"drm-engine-capacity-",20)) {
            char *colon=strchr(line+11,':');
            uint64_t value;
            if (!colon || colon==line+11 || !counter_value(colon+1,"ns",&value) ||
                value>UINT64_MAX-total) { bad_time=true; continue; }
            total+=value;
            reported=true;
        } else if (!strncmp(line,"drm-resident-",13)) {
            if (!read_region(&regions,line+13,true)) bad_memory=true;
        } else if (!strncmp(line,"drm-memory-",11)) {
            if (!read_region(&regions,line+11,false)) bad_memory=true;
        }
    }
    if (ferror(file) || !identified) goto incomplete;
    for (unsigned i=0;i<scan->seen;i++)
        if (scan->nodes[i]==node && scan->ids[i]==id) return;
    if (scan->seen>=ENGINE_LIMIT) goto incomplete;
    unsigned index=scan->seen++;
    scan->nodes[index]=node;
    scan->ids[index]=id;
    if (bad_memory || !add_regions(buffers,&regions)) buffers->incomplete=1;
    if (bad_time || !reported || total>UINT64_MAX-out->engine_ns[node]) {
        out->incomplete[node]=1;
        return;
    }
    scan->timed[index]=true;
    scan->totals[index]=total;
    out->engine_ns[node]+=total;
    out->reporting[node]++;
    return;
incomplete:
    buffers->incomplete=out->incomplete[node]=1;
}
static void read_devices(struct EngineScan *scan,pid_t pid,unsigned role) {
    struct GpuClients *out=&scan->result;
    read_memory(out,pid,role);
    char path[64];
    snprintf(path,sizeof path,"/proc/%d/fd",pid);
    DIR *dir=opendir(path);
    if (!dir) { out->partial|=1u<<role; return; }
    struct dirent *e;
    unsigned budget=4096;
    while ((e=readdir(dir))) {
        if (e->d_name[0]=='.') continue;
        if (!budget--) { out->partial|=1u<<role; break; }
        char link[40];
        ssize_t n=readlinkat(dirfd(dir),e->d_name,link,sizeof link-1);
        if (n<0) {
            if (errno!=ENOENT) out->partial|=1u<<role;
            continue;
        }
        link[n]=0;
        if (n!=19 || strncmp(link,"/dev/dri/renderD",16) || strspn(link+16,"0123456789")!=3) continue;
        unsigned minor=atoi(link+16);
        if (minor<128 || minor>=256) continue;
        int node=add_node(out,role,minor);
        if (node<0) continue;
        if (scan->attempts++>=ENGINE_LIMIT || strlen(e->d_name)>10) {
            out->buffers[node].incomplete=out->incomplete[node]=1;
            continue;
        }
        char info[64];
        snprintf(info,sizeof info,"/proc/%d/fdinfo/%.10s",pid,e->d_name);
        FILE *f=fopen(info,"re");
        if (!f) { out->buffers[node].incomplete=out->incomplete[node]=1; continue; }
        read_counters(scan,(unsigned)node,f);
        fclose(f);
    }
    closedir(dir);
}
static void scan_tree(struct EngineScan *scan,pid_t root,unsigned role) {
    struct GpuClients *out=&scan->result;
    if (root<=0) return;
    unsigned mask=role==GPU_BROWSER ? 3u : 1u<<role;
    pid_t queue[256]={root};
    unsigned count=1;
    for (unsigned i=0;i<count;i++) {
        char path[96],name[32]={0};
        pid_t pid=queue[i];
        FILE *f;
        /* 只有瀏覽器需要依程序名稱拆出 Xvnc。WebView 和對話直接沿用根程序分類。 */
        if (role!=GPU_BROWSER) read_devices(scan,pid,role);
        else {
            snprintf(path,sizeof path,"/proc/%d/comm",pid);
            f=fopen(path,"re");
            if (!f) { out->partial|=mask; continue; }
            if (fgets(name,sizeof name,f)) name[strcspn(name,"\n")]=0;
            fclose(f);
            if (!strcmp(name,"Xtigervnc") || !strcmp(name,"Xvnc"))
                read_devices(scan,pid,GPU_X11);
            else if (!strcmp(name,"chrome") || !strcmp(name,"electron"))
                read_devices(scan,pid,role);
        }
        /* 瀏覽器可能從非主執行緒啟動 GPU 程序。 */
        snprintf(path,sizeof path,"/proc/%d/task",pid);
        DIR *tasks=opendir(path);
        if (!tasks) { out->partial|=mask; continue; }
        struct dirent *tid;
        unsigned limit=512;
        while ((tid=readdir(tasks))) {
            if (tid->d_name[0]=='.') continue;
            if (!limit--) { out->partial|=mask; break; }
            snprintf(path,sizeof path,"/proc/%d/task/%d/children",pid,atoi(tid->d_name));
            f=fopen(path,"re");
            if (!f) { out->partial|=mask; continue; }
            int child;
            while (fscanf(f,"%d",&child)==1 && child>0) {
                if (count>=sizeof queue/sizeof *queue) { out->partial|=mask; break; }
                unsigned j=0;
                while (j<count && queue[j]!=child) j++;
                if (j==count) queue[count++]=child;
            }
            fclose(f);
        }
        closedir(tasks);
    }
}
static struct EngineScan scan_clients(const struct GpuRoots *roots) {
    struct EngineScan scan={.result={.app=roots->app}};
    if (roots->browser>0) scan.result.active|=3;
    if (roots->chat>0) scan.result.active|=1u<<GPU_CHAT;
    scan_tree(&scan,roots->browser,GPU_BROWSER);
    scan_tree(&scan,roots->chat,GPU_CHAT);
    for (unsigned i=0;i<CONTENT_LIMIT;i++) {
        if (roots->web[i]>0) scan.result.active|=1u<<GPU_WEB;
        scan_tree(&scan,roots->web[i],GPU_WEB);
    }
    return scan;
}
/* 重新列舉時節點及描述符順序可能改變。客戶端增減或個別計數倒退均捨棄該區間。 */
static void measure_interval(struct EngineScan *now,const struct EngineScan *prev,uint64_t ms) {
    if (ms<1000 || ms>5000) return;
    struct GpuClients *s=&now->result;
    const struct GpuClients *p=&prev->result;
    for (unsigned n=0;n<s->count;n++) {
        if (!s->reporting[n] ||
            ((s->partial^p->partial)&(1u<<s->nodes[n].role))) continue;
        unsigned k=0;
        while (k<p->count && memcmp(&s->nodes[n],&p->nodes[k],sizeof s->nodes[n])) k++;
        if (k==p->count || p->incomplete[k]!=s->incomplete[n] || p->reporting[k]!=s->reporting[n]) continue;
        unsigned matches=0;
        for (unsigned i=0;i<now->seen;i++) {
            if (!now->timed[i] || now->nodes[i]!=n) continue;
            for (unsigned j=0;j<prev->seen;j++) {
                if (!prev->timed[j] || prev->nodes[j]!=k || prev->ids[j]!=now->ids[i]) continue;
                if (now->totals[i]>=prev->totals[j]) matches++;
                break;
            }
        }
        if (matches==s->reporting[n]) {
            s->interval_ms[n]=(uint16_t)ms;
            s->delta_ns[n]=s->engine_ns[n]-p->engine_ns[k];
        }
    }
}
static struct {
    pthread_mutex_t lock;
    bool running,valid;
    struct GpuRoots roots;
    struct EngineScan snapshot;
    uint64_t at;
} cache={.lock=PTHREAD_MUTEX_INITIALIZER};
static uint64_t milliseconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000+t.tv_nsec/1000000;
}
static void *sample(void *arg) {
    (void)arg;
    struct EngineScan result=scan_clients(&cache.roots);
    uint64_t at=milliseconds();
    /* 取樣期間主執行緒只讀舊快照，配對不占用桌面鎖。 */
    if (cache.valid) measure_interval(&result,&cache.snapshot,at-cache.at);
    pthread_mutex_lock(&cache.lock);
    cache.snapshot=result;
    cache.at=at;
    cache.valid=true;
    cache.running=false;
    pthread_mutex_unlock(&cache.lock);
    return NULL;
}
/* 主執行緒只擷取工作階段識別，檔案系統查詢交給背景執行緒。 */
bool gpu_clients_read(struct GpuClients *result,bool allow_cached) {
    struct GpuRoots roots={0};
    browser_gpu_root(&roots);
    webview_gpu_roots(&roots);
    bool active=roots.browser>0 || roots.chat>0;
    for (unsigned i=0;i<CONTENT_LIMIT;i++) active|=roots.web[i]>0;
    if (!active) { *result=(struct GpuClients){0}; return true; }
    pthread_mutex_lock(&cache.lock);
    bool match=!memcmp(&roots,&cache.roots,sizeof roots);
    bool ready=cache.valid && match && milliseconds()-cache.at<1000;
    bool usable=ready || (allow_cached && cache.valid && match);
    if (usable) *result=cache.snapshot.result;
    if (!ready && !cache.running) {
        if (!match) cache.valid=false;
        cache.roots=roots;
        pthread_t thread;
        if (!pthread_create(&thread,NULL,sample,NULL)) {
            cache.running=true;
            pthread_detach(thread);
        }
    }
    pthread_mutex_unlock(&cache.lock);
    return usable;
}
