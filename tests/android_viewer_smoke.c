// 離線驗證獨立檢視器的輸入、原始影片紋理、預乘透明度、重用與撤除圖層。
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <SDL.h>
#include <assert.h>
#include <string.h>
static SDL_Window *hidden_window(const char *name,int x,int y,int w,int h,Uint32 flags) {
    return SDL_CreateWindow(name,x,y,w,h,(flags|SDL_WINDOW_HIDDEN)&~SDL_WINDOW_ALLOW_HIGHDPI);
}
static void readback(SDL_Renderer *r);
#define SDL_CreateWindow hidden_window
#define SDL_RenderPresent readback
#define main viewer_main
#include "../scripts/android/viewer.c"
#undef main
#undef SDL_RenderPresent

static void readback(SDL_Renderer *r) {
    if (frames) {
        uint8_t pixel[4];
        SDL_Rect pt={120,100,1,1};
        assert(SDL_RenderReadPixels(r,&pt,SDL_PIXELFORMAT_RGBA32,pixel,4)==0);
        if (frames<=2) {
            assert(pixel[0]>=126 && pixel[0]<=130 && pixel[1]<=2 && pixel[2]>=125 && pixel[2]<=129);
        } else {
            assert(pixel[0]==0 && pixel[1]==255 && pixel[2]==0);
        }
    }
    SDL_RenderPresent(r);
}
static void write_all(const void *data,size_t n) {
    const uint8_t *p=data;
    while (n) {
        ssize_t written=write(STDIN_FILENO,p,n);
        assert(written>0);
        n-=(size_t)written;
        p+=written;
    }
}
static void header(uint32_t tag,uint32_t a,uint32_t b,uint32_t c,uint32_t d) {
    uint32_t words[]={SDL_SwapLE32(tag),SDL_SwapLE32(a),SDL_SwapLE32(b),SDL_SwapLE32(c),SDL_SwapLE32(d)};
    write_all(words,sizeof words);
}
static int send_test_frames(void) {
    const uint8_t blue[]={0,0,255,255};
    const uint8_t overlay[]={0,0,128,128},green[]={0,255,0,255};
    header(1,0,0,540,960);
    for (int i=0;i<3;i++) {
        if (i<2) {
            header(9,100,80,40,40);
            header(10,1,1,i==0,0);
            if (i==0) write_all(blue,sizeof blue);
        }
        for(size_t j=0;j<sizeof pixels;j+=4) memcpy(pixels+j,i<2?overlay:green,4);
        header(2,0,0,540,960);
        write_all(pixels,sizeof pixels);
        header(4,0,0,0,0);
    }
    return 0;
}
int main(int argc,char **argv) {
    if (argc>1 && !strcmp(argv[1],"--android-worker")) return send_test_frames();
    int pair[2];
    assert(socketpair(AF_UNIX,SOCK_STREAM,0,pair)==0);
    fd=pair[0];
    SDL_Event e={.type=SDL_TEXTINPUT};
    strcpy(e.text.text,"B中🐰");
    assert(event(&e));
    const uint32_t expected[]={66,0x4e2d,0x1f430};
    for (size_t i=0;i<3;i++) {
        uint32_t msg[5];
        assert(recv(pair[1],msg,sizeof msg,MSG_WAITALL)==sizeof msg);
        assert(SDL_SwapLE32(msg[0])==2 && SDL_SwapLE32(msg[1])==(0x01000000u|expected[i]));
    }
    close(pair[0]);close(pair[1]);
    char *args[]={argv[0],argv[0],"test.apk","--portrait",NULL};
    int rc=viewer_main(4,args);
    assert(rc==0 && gpu && frames==3 && uploads==1 && composites==2 && !video_visible);
    puts("UTF-8 輸入、GPU 混色、影片紋理重用與撤除通過");
    return 0;
}
