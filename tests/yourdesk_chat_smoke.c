/* 將原生對話測試面板供給獨立的 YourDesk 主機，不連接使用者的桌面。 */
#define main conversation_main
#include "conversation_branch_smoke.c"
#undef main
#include "../linux/display/screenshot.h"
#include "../kernel/boot-splash.h"

bool linux_shared_frame_size(unsigned *w,unsigned *h) {
    *w=WIDTH;
    *h=HEIGHT;
    return true;
}

bool linux_read_shared_panel(void (*capture)(const struct BootPanel *,void *),void *context) {
    const struct BootPanel display={
        .pixels=(uint8_t *)pixels,.stride=WIDTH*4,.width=WIDTH,.height=HEIGHT,.bytes=4,
        .red={16,8},.green={8,8},.blue={0,8},.alpha={24,8}
    };
    capture(&display,context);
    return true;
}

/* 用對話元件實際解碼的縮圖定位合成畫面，略過按鈕圓角。 */
static bool visible_preview(void) {
    const uint32_t *expected=chat_branch.images[1].pixels;
    if (!transcript.shown || !transcript.rect[1].h) return false;
    for (int y=0;y<=HEIGHT-128;y++) for (int x=0;x<=WIDTH-128;x++) {
        if ((pixels[(y+64)*WIDTH+x+64]&0xffffff)!=expected[64*128+64]) continue;
        bool match=true;
        for (int v=8;match && v<120;v++) for (int u=8;u<120;u++)
            if ((pixels[(y+v)*WIDTH+x+u]&0xffffff)!=expected[v*128+u]) { match=false; break; }
        if (match) {
            struct GpuRoots roots={0};
            webview_gpu_roots(&roots);
            assert(roots.chat>0 && webview_stats().buffers);
            printf("WebView %d %d\nLinux RGB [",x,y);
            for (int j=0;j<4;j++) for (int i=0;i<4;i++) for (int shift=16;shift>=0;shift-=8) {
                unsigned sum=0;
                for (int v=0;v<28;v++) for (int u=0;u<28;u++)
                    sum+=(expected[(8+28*j+v)*128+8+28*i+u]>>shift)&255;
                printf("%u ",sum/(28*28));
            }
            puts("]");
            fflush(stdout);
            return true;
        }
    }
    return false;
}

static void reply_frames(FILE *in) {
    static char frame[65536];
    int kind,parts=0;
    while ((kind=receive_chat_frame(in,frame,sizeof frame))!=EOF) {
        if (kind==CONVERSATION_EDIT_FRAME && !strncmp(frame,"image-page\t",11)) {
            parts++;
            assert(chat_branch.images[1].parts==(unsigned)parts);
        }
    }
    assert(parts==CHAT_IMAGE_PARTS && count==2 && chat_image_response(1));
    on_frame('S',"ready");
    on_frame('P',"0");
}

int main(int argc,char **argv) {
    assert(argc==2 && linux_font_load(argv[1])>=2);
    assert(getenv("AGENTICOS_CONVERSATION_DRAFT_DIR"));
    render(NULL);
    if (window_get(WIN_WIFI)->open) window_close(WIN_WIFI);
    on_frame('H',"");
    on_frame('B',"測試");
    on_frame('G',"zh-TW");
    on_frame('@',"advanced");
    on_frame('C',"macrtc");
    copy(draft,sizeof draft,"/image --size 512x512 水彩");
    render(NULL);
    struct ScreenShare share={.channel=STDIN_FILENO};
    const struct DamageRegions dirty_panel={.count=1,.areas={{0,0,WIDTH,HEIGHT}}};
    bool attached=false, sent=false;
    const char *preview=getenv("AOS_TEST_PREVIEW");
    if (preview) {
        webview_set_render_node(getenv("AGENTICOS_WEBVIEW_RENDER_NODE"));
        desktop_chat_install(&chat_web_driver);
        on_frame(CONVERSATION_EDIT_FRAME,"desktop-provider\tlocal");
    }
    bool loaded=false;
    bool ready=false;
    unsigned serial=0;
    uint64_t stop=hal.millis()+(preview ? 142000 : 16000), refresh=0;
    while (hal.millis()<stop && share.channel>=0) {
        struct pollfd fd=screen_share_waiter(&share);
        int n=poll(&fd,1,20);
        if (n<0 && errno==EINTR) continue;
        assert(n>=0);
        screen_share_poll(&share,fd.revents,true);
        if (share.channel<0 || (attached && !share.connected)) break;
        if (submitted && !sent) {
            assert(submitted==1 && !screen_share_receiving_attachment());
            assert(strstr(submitted_text,".png") && strstr(submitted_text,"水彩"));
            assert(clipboard_files.attachment || clipboard_image(NULL));
            sent=true;
            if (preview) {
                on_frame('K',"");
                on_frame('u',submitted_text);
            }
            printf("已收到完整附件與送出事件\n%s\n",submitted_text);
            fflush(stdout);
        }
        if (sent && preview) {
            transcript_poll(hal.millis(),true);
            assert(!transcript.failed);
            if (!loaded) {
                FILE *in=fopen(preview,"rb");
                if (in) {
                    reply_frames(in);
                    fclose(in);
                    loaded=true;
                }
            }
        }
        chat_thumb_poll(hal.millis());
        if (share.connected && hal.millis()>=refresh) {
            refresh=hal.millis()+150;
            render(NULL);
            if (loaded && !ready) ready=visible_preview();
            /* 在測試面板編入單調遞增的 12 位序號，讓 Mac 排除重播的舊畫格。 */
            if (preview) {
                if (!sent && chat_has_thumb() && chat_thumb.w) {
                    struct DockWorkspace a=desktop_chat_workspace(WIDTH,HEIGHT-LINUX_STATUS_HEIGHT);
                    struct ControlRect box=chat_thumb_box(chat_compose_field(a.w,a.h),a.h);
                    assert(box.y+box.h<chat_text_box(a.w,a.h).y);
                    for (int y=0;y<32;y++) for (int x=256;x<288;x++) pixels[y*WIDTH+x]=0xff00ffffu;
                }
                ++serial;
                for (int y=0;y<32;y++) for (int x=0;x<240;x++) {
                    unsigned cell=x/16;
                    bool white=cell==14 ? sent : cell==0 || (cell>=2 && (serial & (1u<<(cell-2))));
                    pixels[y*WIDTH+x]=white ? 0xffffffffu : 0xff000000u;
                }
            }
            /* 只在頂端加同步記號，保留原本的 WebView 縮圖與位置。 */
            if (ready) for (int y=0;y<32;y++) for (int x=400;x<560;x++)
                pixels[y*WIDTH+x]=x<480 ? 0xffff00ffu : 0xff00ff00u;
            screen_share_presented(&share,&dirty_panel);
            if (sent) attached=true;
        }
        assert(submitted<=1);
    }
    if (preview) transcript_poll(hal.millis(),false);
    screen_share_close(&share);
    assert(attached && submitted==1 && (!preview || ready));
    return 0;
}
