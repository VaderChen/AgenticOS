/* 草稿只保留一張縮圖。沿用檔案管理員的預覽協定，原圖不進入繪圖迴圈。 */
#include <errno.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>

enum { CHAT_THUMB_EDGE=126, CHAT_THUMB_BYTES=64+4*CHAT_THUMB_EDGE*CHAT_THUMB_EDGE };
static struct ChatThumb {
    char path[DRAFT],thread[sizeof active];
    pid_t child;
    int fd,w,h;
    uint64_t deadline;
    unsigned char *bytes;
    size_t used;
    bool failed;
} chat_thumb={.fd=-1};

int desktop_chat_preview_fd(void) { return chat_thumb.fd; }
bool desktop_chat_preview_pending(void) { return chat_thumb.child>0; }

static void chat_thumb_reset(void) {
    if (chat_thumb.fd>=0) close(chat_thumb.fd);
    if (chat_thumb.child>0) kill(chat_thumb.child,SIGKILL);
    free(chat_thumb.bytes);
    // 新工作要等舊程序回收，避免快速換圖時同時解碼多張大圖。
    chat_thumb=(struct ChatThumb){.fd=-1,.child=chat_thumb.child};
}
static void chat_thumb_start(const char *path) {
    if (path && same(path,chat_thumb.path) && same(active,chat_thumb.thread)) return;
    if (*chat_thumb.path) chat_thumb_reset();
    if (!path || chat_thumb.child>0) return;
    copy(chat_thumb.path,sizeof chat_thumb.path,path);
    copy(chat_thumb.thread,sizeof chat_thumb.thread,active);
    chat_thumb.bytes=malloc(CHAT_THUMB_BYTES);
    if (!chat_thumb.bytes) { chat_thumb.failed=true; return; }
    char size[24];
    snprintf(size,sizeof size,"%dx%d",CHAT_THUMB_EDGE,CHAT_THUMB_EDGE);
    int input=conversation_image_open(active,path);
    char *args[]={"agenticos","--files","--ui","preview",input<0 ? chat_thumb.path : "/dev/stdin",size,NULL};
    chat_thumb.child=desktop_start_file_input("/opt/agenticos/agenticos",args,input,&chat_thumb.fd);
    if (input>=0) close(input);
    if (chat_thumb.child<=0) {
        free(chat_thumb.bytes);
        chat_thumb.bytes=NULL;
        chat_thumb.failed=true;
    }
    chat_thumb.deadline=hal.millis()+10000;
}
static bool chat_thumb_decode(void) {
    unsigned char *bytes=chat_thumb.bytes;
    unsigned char *end=memchr(bytes,'\n',chat_thumb.used<64 ? chat_thumb.used : 64);
    if (!end) return false;
    *end=0;
    unsigned w,h,sw,sh;
    int used=0;
    if (sscanf((char *)bytes,"I\t%u\t%u\t%u\t%u%n",&w,&h,&sw,&sh,&used)!=4 ||
        bytes+used!=end || !w || !h || w>CHAT_THUMB_EDGE || h>CHAT_THUMB_EDGE ||
        sw<w || sh<h || chat_thumb.used!=(size_t)used+1+4*w*h) return false;
    memmove(bytes,end+1,4*w*h);
    chat_thumb.w=(int)w;
    chat_thumb.h=(int)h;
    return true;
}
static void chat_thumb_poll(uint64_t now) {
    if (chat_thumb.child<=0) return;
    bool failed=false;
    if (chat_thumb.fd>=0) {
        size_t room=CHAT_THUMB_BYTES-chat_thumb.used;
        ssize_t n=recv(chat_thumb.fd,chat_thumb.bytes+chat_thumb.used,room,MSG_DONTWAIT);
        if (n>0) chat_thumb.used+=(size_t)n;
        if (now<chat_thumb.deadline && (n>0 || (n<0 && (errno==EAGAIN || errno==EINTR)))) return;
        failed=n!=0 || !room || now>=chat_thumb.deadline;
        close(chat_thumb.fd);
        chat_thumb.fd=-1;
        if (failed) {
            kill(chat_thumb.child,SIGKILL);
            chat_thumb.failed=true;
        }
    }
    int status=0;
    pid_t result=waitpid(chat_thumb.child,&status,WNOHANG);
    if (!result || (result<0 && errno==EINTR)) return;
    chat_thumb.child=0;
    if (*chat_thumb.path && (chat_thumb.failed || result<0 || !WIFEXITED(status) ||
        WEXITSTATUS(status)!=0 || !chat_thumb_decode())) {
        free(chat_thumb.bytes);
        chat_thumb.bytes=NULL;
        chat_thumb.failed=true;
    }
    desktop_invalidate();
}

static bool chat_image_extension(const char *path);
static const char *chat_image_path(void);
static void chat_thumb_sync(bool enabled) {
    const char *path=enabled ? (*chat_file ? chat_file : chat_image_path()) : NULL;
    chat_thumb_start(path && *path=='/' && chat_image_extension(path) ? path : NULL);
}
static bool chat_has_thumb(void) {
    return *chat_thumb.path && !chat_thumb.failed && (*chat_file || chat_image_row());
}
static struct ControlRect chat_thumb_box(struct ControlRect field,int h) {
    // 對齊 Web 的 128px、18% 高度與右上角移除按鈕。生圖模式另留尺寸選單。
    int maxw=chat_image_row() ? field.w-clamp(field.w-146,110,208)-48 : field.w-36;
    int w=chat_thumb.w ? chat_thumb.w : 52, height=chat_thumb.h ? chat_thumb.h : 52;
    int limit=clamp(h*18/100,40,128)-2;
    if (height>limit) { w=clamp((w*limit+height/2)/height,1,w); height=limit; }
    limit=clamp(maxw-2,24,126);
    if (w>limit) { height=clamp((height*limit+w/2)/w,1,height); w=limit; }
    return (struct ControlRect){field.x+12,field.y+18,w+2,height+2};
}
static int chat_attachment_row(int width_px,int height_px) {
    int row=*chat_file ? CHAT_FILE_ROW : chat_image_row() ? CHAT_IMAGE_ROW : 0;
    if (chat_has_thumb()) {
        int extra=chat_thumb_box((struct ControlRect){.w=width_px},height_px).h+16;
        if (extra>row) row=extra;
    }
    return row;
}
static struct ControlRect chat_thumb_remove(struct ControlRect box) {
    int edge=box.w<22 ? 22 : box.w;
    return (struct ControlRect){box.x+edge-22,box.y-6,28,28};
}
static void chat_thumb_draw(struct ControlRect box) {
    int x=box.x+1,y=box.y+1,w=box.w-2,h=box.h-2;
    int r=clamp((w<h ? w : h)/2,0,9);
    rounded(box.x,box.y,box.w,box.h,r+1,LINE);
    if (!chat_thumb.w) {
        rounded(x,y,w,h,r,ROW_SURFACE);
        linux_icon(IC_IMAGE,x+w/2-9,y+h/2-9,18,DIM,0);
    } else {
        // 不占用對話 WebView 的保留圖層。
        linux_blit_rgb(x,y,w,h,(const uint32_t *)chat_thumb.bytes,chat_thumb.w,chat_thumb.h);
        for (int i=0;i<r;i++) {
            int pad=0;
            while ((r-pad)*(r-pad)+(r-i)*(r-i)>r*r) ++pad;
            for (int j=0;j<2;++j) {
                int yy=j ? y+h-1-i : y+i;
                rect(x,yy,pad,1,PAPER);
                rect(x+w-pad,yy,pad,1,PAPER);
                rect(x+pad-1,yy,1,1,LINE);
                rect(x+w-pad,yy,1,1,LINE);
            }
        }
    }
    struct ControlRect remove=chat_thumb_remove(box);
    rounded(remove.x,remove.y+1,28,28,14,LINE);
    rounded(remove.x,remove.y,28,28,14,LINE);
    rounded(remove.x+1,remove.y+1,26,26,13,PAPER);
    linux_icon(IC_CLOSE,remove.x+7,remove.y+7,14,INK,0);
    control_hint(remove,T_chat_drop_file);
}
