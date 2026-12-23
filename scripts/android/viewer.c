// 桌面通道的本機檢視器，傳遞鍵盤、滑鼠、BGRA 前景、RGBA 影片及雙聲道 PCM。
// 所有 APK、額外套件與網路選項皆由啟動者明確指定。
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <SDL.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { AUDIO_BYTES=480*4 };
static int W=960, H=540;
static uint8_t pixels[960*540*4];
static SDL_Texture *video;
static int video_visible, video_w, video_h, gpu;
static SDL_Rect video_rect;
static uint8_t *video_pixels;
static size_t video_capacity;
static unsigned uploads, composites;
static SDL_AudioDeviceID device;
static SDL_Texture *surface;
static SDL_Renderer *renderer;
static unsigned frames, chunks;
static int fd;

static int input(uint32_t type, uint32_t a, uint32_t b, uint32_t c) {
    uint32_t msg[5]={SDL_SwapLE32(type),SDL_SwapLE32(a),SDL_SwapLE32(b),SDL_SwapLE32(c),0};
    return send(fd,msg,sizeof msg,MSG_DONTWAIT)==sizeof msg;
}
static void play(void) {
    static int tried;
    if (!tried) {
        tried=1;
        SDL_AudioSpec fmt={.freq=48000,.format=AUDIO_S16LSB,.channels=2,.samples=512};
        if (SDL_InitSubSystem(SDL_INIT_AUDIO)==0)
            device=SDL_OpenAudioDevice(NULL,0,&fmt,NULL,0);
        if (!device) fprintf(stderr,"無可用音訊裝置，%s\n",SDL_GetError());
        else SDL_PauseAudioDevice(device,0);
    }
    if (!device) return;
    if (SDL_GetQueuedAudioSize(device)>AUDIO_BYTES*24) SDL_ClearQueuedAudio(device);
    if (SDL_QueueAudio(device,pixels,AUDIO_BYTES)<0)
        fprintf(stderr,"播放音訊失敗，%s\n",SDL_GetError());
}
static int draw(void) {
    if (SDL_RenderClear(renderer)<0) return -1;
    if (video_visible && SDL_RenderCopy(renderer,video,NULL,&video_rect)<0) return -1;
    if (frames && SDL_RenderCopy(renderer,surface,NULL,NULL)<0) return -1;
    SDL_RenderPresent(renderer);
    return 0;
}
// 一幀依序接收選用的影片位置和原始紋理、預乘透明度前景及完成標記。
static int receive_packet(void) {
    static uint32_t header[5];
    static size_t got, need;
    static int connected, ready, layer;
    static SDL_Rect next_rect;
    uint8_t *ptr=need ? (header[0]==10 ? video_pixels : pixels) : (uint8_t*)header;
    size_t length=need ? need : sizeof header;
    ssize_t n=recv(fd,ptr+got,length-got,MSG_DONTWAIT);
    if (n<0 && (errno==EINTR || errno==EAGAIN || errno==EWOULDBLOCK)) return 0;
    if (n<=0) return n==0 && frames && !got && !need && !ready && !layer ? 2 : -1;
    got+=(size_t)n;
    if (got<length) return 1;
    got=0;
    if (need) {
        if (header[0]==8) { play(); chunks++; }
        else if (header[0]==10) {
            int w=(int)header[1], h=(int)header[2];
            if (!video || w!=video_w || h!=video_h) {
                if (video) SDL_DestroyTexture(video);
                video=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STREAMING,w,h);
                if (!video || SDL_SetTextureBlendMode(video,SDL_BLENDMODE_NONE)<0) return -1;
                video_w=w; video_h=h;
            }
            if (SDL_UpdateTexture(video,NULL,video_pixels,w*4)<0) return -1;
            uploads++;
            layer=2;
        } else {
            if (SDL_UpdateTexture(surface,NULL,pixels,W*4)<0) return -1;
            ready=1;
        }
        need=0;
        return 1;
    }
    for (int i=0;i<5;i++) header[i]=SDL_SwapLE32(header[i]);
    if (header[0]==1 && !connected && header[3]==(unsigned)W && header[4]==(unsigned)H) connected=1;
    else if (!connected) return -1;
    else if (header[0]==9 && gpu && !layer && !ready) {
        unsigned x=header[1],y=header[2],w=header[3],h=header[4];
        if (!w || !h || w>(unsigned)W || h>(unsigned)H || x>(unsigned)W-w || y>(unsigned)H-h) return -1;
        next_rect=(SDL_Rect){(int)x,(int)y,(int)w,(int)h};
        layer=1;
    } else if (header[0]==10 && layer==1 && !ready) {
        unsigned w=header[1],h=header[2];
        if (!w || !h || w>4096 || h>4096 || w*h>4194304 || header[3]>1 || header[4]) return -1;
        if (header[3]) {
            need=(size_t)w*h*4;
            if (need>video_capacity) {
                void *data=realloc(video_pixels,need);
                if (!data) return -1;
                video_pixels=data; video_capacity=need;
            }
        } else {
            if (!video || w!=(unsigned)video_w || h!=(unsigned)video_h) return -1;
            layer=2;
        }
    } else if (header[0]==2 && layer!=1 && !ready && !header[1] && !header[2] &&
               header[3]==(unsigned)W && header[4]==(unsigned)H) need=sizeof pixels;
    else if (header[0]==4 && ready) {
        ready=0; frames++;
        video_visible=(layer==2);
        if (video_visible) { video_rect=next_rect; composites++; }
        layer=0;
        if (draw()<0) return -1;
    } else if (header[0]==8 && !layer && !ready && header[1]==48000 && header[2]==2 &&
               header[3]==480 && header[4]==2) need=AUDIO_BYTES;
    else return -1;
    return 1;
}
static int event(const SDL_Event *e) {
    switch (e->type) {
        case SDL_QUIT: return 0;
        case SDL_WINDOWEVENT:
            if (e->window.event==SDL_WINDOWEVENT_EXPOSED && draw()<0) return 0;
            break;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
            if (e->button.button==SDL_BUTTON_LEFT)
                return input(1,SDL_clamp(e->button.x,0,W-1),SDL_clamp(e->button.y,0,H-1),
                             e->type==SDL_MOUSEBUTTONDOWN);
            break;
        case SDL_MOUSEMOTION:
            if (e->motion.state&SDL_BUTTON_LMASK)
                (void)input(1,SDL_clamp(e->motion.x,0,W-1),SDL_clamp(e->motion.y,0,H-1),1);
            break;
        case SDL_KEYDOWN:
            switch (e->key.keysym.sym) {
                case SDLK_ESCAPE: return input(2,0xff1b,1,0);
                case SDLK_BACKSPACE: return input(2,0xff08,1,0);
                case SDLK_RETURN:
                case SDLK_KP_ENTER: return input(2,0xff0d,1,0);
                default: break;
            }
            break;
        case SDL_TEXTINPUT: {
            // 明訂位元組順序，避免不同 SDL / iconv 實作對 UCS-4 的解讀不一致。
            Uint32 *text=(Uint32 *)SDL_iconv_string("UTF-32LE","UTF-8",
                e->text.text,strlen(e->text.text)+1);
            if (text) {
                for (Uint32 *p=text;*p;p++) {
                    Uint32 code=SDL_SwapLE32(*p);
                    if (code>=32 && !input(2,0x01000000u|code,1,0)) {
                        SDL_free(text);
                        return 0;
                    }
                }
                SDL_free(text);
            }
            break;
        }
    }
    return 1;
}
int main(int argc, char **argv) {
    if (argc<3) {
        fprintf(stderr,"用法  android-viewer 主程式路徑 APK或XAPK [驗簽與網路選項]\n");
        return 2;
    }
    if (argc>3 && strcmp(argv[3],"--portrait")==0) { W=540; H=960; }
    int pair[2];
    if (socketpair(AF_UNIX,SOCK_STREAM,0,pair)<0) { perror("socketpair"); return 1; }
    // 放大單向畫面通道的緩衝區。系統拒絕時仍可分批讀寫。
    int capacity=512*1024;
    (void)setsockopt(pair[0],SOL_SOCKET,SO_RCVBUF,&capacity,sizeof capacity);
    (void)setsockopt(pair[1],SOL_SOCKET,SO_SNDBUF,&capacity,sizeof capacity);
    pid_t child=fork();
    if (child<0) { perror("fork"); return 1; }
    if (child==0) {
        close(pair[0]);
        if (dup2(pair[1],STDIN_FILENO)<0) _exit(126);
        if (pair[1]!=STDIN_FILENO) close(pair[1]);
        // 在 SDL 初始化前建立子程序，由父程序確認 GPU 混色支援後再選擇畫面協定。
        uint8_t layers;
        if (read(STDIN_FILENO,&layers,1)!=1) _exit(126);
        char **args=calloc((size_t)argc+3,sizeof(char*));
        if (!args) _exit(126);
        args[0]=argv[1];
        args[1]="--android-worker";
        for (int i=2;i<argc;i++) args[i]=argv[i];
        if (layers) args[argc++]="--gpu-layers";
        args[argc]="--stream-pcm";
        execv(args[0],args);
        perror("execv");
        _exit(127);
    }
    close(pair[1]);
    fd=pair[0];
    signal(SIGPIPE,SIG_IGN);
    int ok=0;
    SDL_Window *window=NULL;
    if (SDL_Init(SDL_INIT_VIDEO)<0) goto finish;
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY,"linear");
    window=SDL_CreateWindow("AgenticOS · Android",SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,
                            W,H,SDL_WINDOW_RESIZABLE|SDL_WINDOW_ALLOW_HIGHDPI);
    if (!window) goto finish;
    renderer=SDL_CreateRenderer(window,-1,SDL_RENDERER_ACCELERATED);
    if (!renderer) renderer=SDL_CreateRenderer(window,-1,SDL_RENDERER_SOFTWARE);
    if (!renderer || SDL_RenderSetLogicalSize(renderer,W,H)<0) goto finish;
    surface=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_BGRA32,SDL_TEXTUREACCESS_STREAMING,W,H);
    if (!surface) goto finish;
    SDL_RendererInfo info;
    if (SDL_GetRendererInfo(renderer,&info)<0) goto finish;
    SDL_BlendMode premultiplied=SDL_ComposeCustomBlendMode(
        SDL_BLENDFACTOR_ONE,SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,SDL_BLENDOPERATION_ADD,
        SDL_BLENDFACTOR_ONE,SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,SDL_BLENDOPERATION_ADD);
    int accelerated=(info.flags & SDL_RENDERER_ACCELERATED)!=0;
    gpu=accelerated && SDL_SetTextureBlendMode(surface,premultiplied)==0;
    fprintf(stderr,"顯示後端 %s，硬體加速 %d，影片分層 %d，尺寸 %d × %d\n",info.name,accelerated,gpu,W,H);
    uint8_t layers=(uint8_t)gpu;
    if (send(fd,&layers,1,0)!=1) goto finish;
    SDL_StartTextInput();
    if (draw()<0) goto finish;
    for (;;) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) if (!event(&e)) { ok=1; goto finish; }
        int state=receive_packet();
        if (state<0 || state==2) { ok=state==2; break; }
        if (!state) {
            // 一張畫面可分成很多段。資料抵達立即讀，避免每段都睡滿一個輪詢週期。
            struct pollfd next={.fd=fd,.events=POLLIN};
            if (poll(&next,1,3)<0 && errno!=EINTR) break;
        }
    }
finish:
    if (!ok) fprintf(stderr,"工作程序或畫面通道中斷，%s\n",SDL_GetError());
    close(fd);
    if (device) SDL_CloseAudioDevice(device);
    free(video_pixels);
    if (video) SDL_DestroyTexture(video);
    if (surface) SDL_DestroyTexture(surface);
    if (renderer) SDL_DestroyRenderer(renderer);
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
    fprintf(stderr,"影片紋理更新 %u，GPU 合成 %u\n",uploads,composites);
    int status=0;
    for (int i=0;i<50;i++) {
        pid_t done=waitpid(child,&status,WNOHANG);
        if (done==child) {
            fprintf(stderr,"接收畫格 %u，音訊區塊 %u\n",frames,chunks);
            return ok && WIFEXITED(status) && !WEXITSTATUS(status) ? 0 : 1;
        }
        if (done<0 && errno!=EINTR) return 1;
        SDL_Delay(10);
    }
    kill(child,SIGTERM);
    while (waitpid(child,&status,0)<0 && errno==EINTR) {}
    return ok ? 0 : 1;
}
