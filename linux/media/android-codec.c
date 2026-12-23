// 依序接收未加密的單一編碼存取單元，輸出 RGBA 畫格或交錯的 S16 PCM。
// 唯一通道為描述符 0 的本機雙向 socket，不解析網址、路徑或容器。
#define _GNU_SOURCE
#include <stdint.h>
#include <stdlib.h>
#include <errno.h>
#include <unistd.h>
#include <sys/resource.h>
#include <libavcodec/avcodec.h>
#include <libavutil/cpu.h>
#include <libavutil/hwcontext.h>
#include <string.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
#if defined(__APPLE__)
#include <VideoToolbox/VideoToolbox.h>
extern int sandbox_init(const char *, uint64_t, char **);
#elif defined(__linux__)
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <linux/audit.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif

static int isolate(uint32_t hardware) {
    (void)hardware;
    struct rlimit zero={0,0}, cpu={60,60};
    if (setrlimit(RLIMIT_CORE,&zero) || setrlimit(RLIMIT_CPU,&cpu)) return -1;
    long max=sysconf(_SC_OPEN_MAX);
    if (max<1 || max>4194304) return -1;
    for (int fd=1;fd<max;++fd) close(fd);
#if defined(__APPLE__)
    // 僅影像程序可以向系統解碼服務取得本機連線，不開放檔案、網路或一般 IOKit。
    const char *profile=hardware ?
        "(version 1)(deny default)(allow mach-lookup (global-name \"com.apple.coremedia.videodecoder\"))" :
        "(version 1)(deny default)";
    return sandbox_init(profile,0,NULL);
#elif defined(__linux__) && (defined(__aarch64__) || defined(__x86_64__))
    struct rlimit memory={512UL<<20,512UL<<20};
    if(setrlimit(RLIMIT_AS,&memory)) return -1;
    #if defined(__aarch64__)
    const unsigned arch=AUDIT_ARCH_AARCH64;
    #else
    const unsigned arch=AUDIT_ARCH_X86_64;
    #endif
    #define ALLOW(call) BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K,SYS_##call,0,1), BPF_STMT(BPF_RET|BPF_K,SECCOMP_RET_ALLOW)
    struct sock_filter filter[]={
        BPF_STMT(BPF_LD|BPF_W|BPF_ABS,4),
        BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K,arch,1,0),
        BPF_STMT(BPF_RET|BPF_K,SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD|BPF_W|BPF_ABS,0),
        ALLOW(read), ALLOW(write), ALLOW(exit), ALLOW(exit_group), ALLOW(close),
        ALLOW(brk), ALLOW(mmap), ALLOW(munmap), ALLOW(mremap), ALLOW(mprotect),
        ALLOW(madvise), ALLOW(futex), ALLOW(rt_sigreturn), ALLOW(rt_sigprocmask),
        ALLOW(clock_gettime), ALLOW(getpid),
        BPF_STMT(BPF_RET|BPF_K,SECCOMP_RET_KILL_PROCESS)
    };
    struct sock_fprog program={sizeof filter/sizeof *filter,filter};
    if(prctl(PR_SET_NO_NEW_PRIVS,1,0,0,0)) return -1;
    return syscall(SYS_seccomp,SECCOMP_SET_MODE_FILTER,SECCOMP_FILTER_FLAG_TSYNC,&program)==0 ? 0 : -1;
#else
    return -1;
#endif
}
static int transfer(void *data,size_t count,int sending) {
    uint8_t *p=data;
    while(count) {
        ssize_t n=sending?write(0,p,count):read(0,p,count);
        if(n<0 && errno==EINTR) continue;
        if(n<=0) return -1;
        p+=n;
        count-=(size_t)n;
    }
    return 0;
}
static int receive(void *p,size_t n) { return transfer(p,n,0); }
// 固定 24 位元組小端序表頭。種類 0 表示完成，1 為軟體影像，2 為音訊，3 為 VideoToolbox 影像。
static int reply(uint32_t tag,uint32_t a,uint32_t b,int64_t pts,void *p,uint32_t n) {
    uint32_t words[]={tag,a,b,(uint32_t)pts,(uint32_t)((uint64_t)pts>>32),n};
    return transfer(words,sizeof words,1) || transfer(p,n,1);
}
static int pixels(AVFrame *frame,struct SwsContext **scaler,uint32_t tag) {
    int w=frame->width,h=frame->height;
    if(w<1 || h<1 || w>4096 || h>4096 || w*h>4194304) return -1;
    *scaler=sws_getCachedContext(*scaler,w,h,frame->format,w,h,AV_PIX_FMT_RGBA,
                                  SWS_BILINEAR,NULL,NULL,NULL);
    if(!*scaler) return -1;
    int size=w*h*4;
    uint8_t *buf=av_malloc(size+AV_INPUT_BUFFER_PADDING_SIZE);
    if(!buf) return -1;
    uint8_t *planes[4]={buf};
    int lines[4]={4*w};
    int rows=sws_scale(*scaler,(const uint8_t *const*)frame->data,frame->linesize,0,h,planes,lines);
    int err=rows!=h || reply(tag,w,h,frame->pts,buf,size);
    av_free(buf);
    return err;
}
static int audio(AVFrame *frame) {
    int rate=frame->sample_rate,n=frame->nb_samples,ch=frame->ch_layout.nb_channels;
    if(rate<8000 || rate>192000 || n<1 || n>65536 || ch<1 || ch>2) return -1;
    struct SwrContext *s=NULL;
    AVChannelLayout *layout=&frame->ch_layout;
    int err=swr_alloc_set_opts2(&s,layout,AV_SAMPLE_FMT_S16,rate,layout,frame->format,rate,0,NULL);
    uint8_t *buf=av_malloc(n*ch*2);
    if(err>=0 && s && buf && !swr_init(s)){
        int got=swr_convert(s,&buf,n,(const uint8_t**)frame->extended_data,n);
        err=got!=n || reply(2,rate,ch,frame->pts,buf,n*ch*2);
    } else err=-1;
    av_free(buf);
    swr_free(&s);
    return err;
}
#if defined(__APPLE__)
// 僅在要求硬體視訊的獨立程序預先查詢系統能力，開始讀取封包前即鎖定沙箱。
static uint32_t video_devices(void) {
    if (__builtin_available(macOS 11.0, *))
        VTRegisterSupplementalVideoDecoderIfAvailable(kCMVideoCodecType_VP9);
    uint32_t flags=0;
    for (int i=0;i<2;i++) {
        const AVCodec *codec=avcodec_find_decoder(i ? AV_CODEC_ID_VP9 : AV_CODEC_ID_H264);
        if (!codec || !VTIsHardwareDecodeSupported(i ? kCMVideoCodecType_VP9 : kCMVideoCodecType_H264)) continue;
        const AVCodecHWConfig *cfg;
        for (int j=0;(cfg=avcodec_get_hw_config(codec,j));j++)
            if (cfg->device_type==AV_HWDEVICE_TYPE_VIDEOTOOLBOX &&
                (cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) flags|=1u<<(8+i);
    }
    return flags;
}
static enum AVPixelFormat select_video(AVCodecContext *ctx,const enum AVPixelFormat *formats) {
    for (const enum AVPixelFormat *p=formats;*p!=AV_PIX_FMT_NONE;p++)
        if (*p==AV_PIX_FMT_VIDEOTOOLBOX) return *p;
    // 不支援的設定會由 libavcodec 排除並再次要求選擇。保留同一解碼器的軟體路徑。
    return avcodec_default_get_format(ctx,formats);
}
#endif
static int video(AVFrame *frame,struct SwsContext **scaler) {
#if defined(__APPLE__)
    if (frame->format==AV_PIX_FMT_VIDEOTOOLBOX) {
        // 只有實際取得硬體像素緩衝區的畫格標記為 3。Android 的 PixelCopy 仍需可讀像素。
        AVFrame *down=av_frame_alloc();
        if (!down) return -1;
        int error=-1;
        if (frame->hw_frames_ctx && frame->data[3] && av_hwframe_transfer_data(down,frame,0)>=0) {
            down->pts=frame->pts;
            error=pixels(down,scaler,3);
        }
        av_frame_free(&down);
        return error;
    }
#endif
    return pixels(frame,scaler,1);
}
int main(int argc,char **argv) {
    static const enum AVCodecID ids[]={AV_CODEC_ID_H264,AV_CODEC_ID_VP9,AV_CODEC_ID_AAC,AV_CODEC_ID_OPUS};
    av_log_set_level(AV_LOG_QUIET);
    av_cpu_count();
    uint32_t hardware=0;
    if(argc!=1 && (argc!=2 || strcmp(argv[1],"--video-accel"))) return 2;
#if defined(__APPLE__)
    if(argc==2) hardware=video_devices();
#endif
    if(isolate(hardware)) return 77;
    av_max_alloc(64u<<20);
    uint32_t mask=0;
    for(unsigned i=0;i<4;++i) if(avcodec_find_decoder(ids[i])) mask|=1u<<i;
    uint32_t hello[]={0x31434441,mask|hardware};
    if(transfer(hello,sizeof hello,1)) return 1;
    uint32_t cfg[4];
    if(receive(cfg,sizeof cfg)) return 0;
    uint32_t index=cfg[0],size=cfg[3];
    if(index>=4 || !(mask&(1u<<index)) || size>1048576) return 2;
    const AVCodec *codec=avcodec_find_decoder(ids[index]);
    AVCodecContext *ctx=avcodec_alloc_context3(codec);
    if(!ctx) return 2;
    ctx->pkt_timebase=(AVRational){1,1000000};
    ctx->thread_count=1;
    ctx->max_pixels=4194304;
#if defined(__APPLE__)
    if (hardware & (1u<<(8+index)) &&
        av_hwdevice_ctx_create(&ctx->hw_device_ctx,AV_HWDEVICE_TYPE_VIDEOTOOLBOX,NULL,NULL,0)>=0)
        ctx->get_format=select_video;
#endif
    if(index>=2){
        if(cfg[1]<8000 || cfg[1]>192000 || cfg[2]<1 || cfg[2]>2) return 2;
        ctx->sample_rate=cfg[1];
        av_channel_layout_default(&ctx->ch_layout,cfg[2]);
    }
    if(size){
        ctx->extradata=av_mallocz(size+AV_INPUT_BUFFER_PADDING_SIZE);
        if(!ctx->extradata || receive(ctx->extradata,size)) return 2;
        ctx->extradata_size=size;
    }
    if(avcodec_open2(ctx,codec,NULL)<0) return 3;
    AVFrame *frame=av_frame_alloc();
    AVPacket *pkt=av_packet_alloc();
    struct SwsContext *scaler=NULL;
    if(!frame || !pkt || reply(0,0,0,0,NULL,0)) return 3;
    // 一次傳入一個封包。操作 1 送資料、2 排空延遲畫格、3 清除解碼狀態。
    uint32_t words[4];
    while(!receive(words,sizeof words)) {
        uint32_t op=words[0],n=words[1];
        if(op<1 || op>3 || n>4194304 || (op==1)!=(n>0)) return 4;
        if(op==3) avcodec_flush_buffers(ctx);
        else{
            if(n){
                if(av_new_packet(pkt,(int)n)<0 || receive(pkt->data,n)) return 4;
                pkt->pts=(int64_t)((uint64_t)words[2]|((uint64_t)words[3]<<32));
            }
            int rc=avcodec_send_packet(ctx,n?pkt:NULL);
            av_packet_unref(pkt);
            if(rc<0) return 5;
            unsigned count=0;
            while((rc=avcodec_receive_frame(ctx,frame))>=0) {
                if(++count>32 || (index>=2 ? audio(frame) : video(frame,&scaler))) return 6;
                av_frame_unref(frame);
            }
            if(rc!=AVERROR(EAGAIN) && rc!=AVERROR_EOF) return 7;
        }
        if(reply(0,0,0,0,NULL,0)) return 8;
    }
    sws_freeContext(scaler);
    av_packet_free(&pkt);
    av_frame_free(&frame);
    avcodec_free_context(&ctx);
    return 0;
}
