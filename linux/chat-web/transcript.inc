/* 只傳遞當前頁面的文字與可見縮圖。WebView 不持有主機工具或遠端服務的權限。 */
#include "view.h"
#include "../webview/protocol.h"
static bool transcript_drag;
static char transcript_selection[CLIPBOARD_CAPACITY];
extern FILE *open_memstream(char **,size_t *);
static const struct ChatWebDriver *chat_web;
void desktop_chat_install(const struct ChatWebDriver *driver) { chat_web=driver; }
static struct {
    bool open,shown,visible,ready,overflow,waiting,top,failed;
    unsigned epoch,serial,sent,sw,sh,locale;
    int dy,font,items;
    size_t tail_bytes;
    bool reset_tail,reset_page,assets_dirty,preview;
    unsigned revision;
    uint64_t started;
    struct ControlRect bounds,rect[HISTORY];
} transcript;

/* 同頁重開時恢復捲動位置。-1 表示持續跟隨最新回覆。 */
static struct { unsigned epoch; int offset; bool valid; } transcript_position;
enum { TRANSCRIPT_IDLE_MS=30000 };
static void transcript_visibility(uint64_t now) {
    if (!transcript.open || transcript.visible) { transcript_deadline=0; return; }
    if (transcript_deadline) return;
    transcript_deadline=now+TRANSCRIPT_IDLE_MS;
    chat_web->bind(true);
    chat_web->visible(false);
    chat_web->bind(false);
}
static bool transcript_allowed(void) {
    if (!desktop_agent() || desktop_official_agent() || !count || apps || console || details ||
        screen_guard_active() || power_waiting()) return false;
    for (int i=0;i<count;i++)
        if (history[i].reply.incomplete)
            return false;
    return true;
}
static void transcript_escape(FILE *out,const char *s,size_t n) {
    size_t start=0;
    for (size_t i=0;i<n;i++) {
        unsigned char c=s[i];
        if (c>=32 && c!='"' && c!='\\') continue;
        if (start<i) fwrite(s+start,1,i-start,out);
        if (c<32) fprintf(out,"\\u%04x",c);
        else { fputc('\\',out); fputc(c,out); }
        start=i+1;
    }
    if (start<n) fwrite(s+start,1,n-start,out);
}
static bool transcript_preview(void) {
    return incomplete_reply.text.first && !busy && !chat_history_page;
}
static bool transcript_assets_changed(void) {
    return transcript.assets_dirty || transcript.revision!=chat_branch.revision ||
           transcript.preview!=transcript_preview();
}
static void transcript_field(FILE *out,const char *key,const char *value) {
    fprintf(out,",\"%s\":\"",key);
    transcript_escape(out,value,strlen(value));
    fputc('"',out);
}
static void transcript_assets(FILE *out) {
    fprintf(out,",\"assets\":{\"revision\":%u,\"items\":[",chat_branch.revision);
    bool comma=false;
    for (int i=0;chat_branch.revision && i<count;i++) {
        if (history[i].role!='a') continue;
        struct ChatFileChip *file=&chat_branch.outputs[i];
        const char *image=chat_image_response(i);
        if (!file->total && !image) continue;
        fprintf(out,"%s{\"row\":%d",comma?",":"",i);
        comma=true;
        if (file->total) {
            transcript_field(out,"file",file->name);
            fprintf(out,",\"more\":%zu",file->total-1);
        }
        if (image) {
            transcript_field(out,"image",image);
            fprintf(out,",\"generation\":%u",chat_branch.images[i].generation);
        }
        fputc('}',out);
    }
    fputc(']',out);
    if (comma) {
        transcript_field(out,"outputs",tr(T_chat_outputs));
        transcript_field(out,"open",tr(T_files_open_with_preview));
        transcript_field(out,"edit",tr(T_chat_start_edit_image));
    }
    if (transcript_preview()) {
        transcript_field(out,"title",tr(T_reply_preview));
        if (incomplete_reply.truncated) transcript_field(out,"limit",tr(T_reply_preview_limit));
        fputs(",\"preview\":\"",out);
        for (RichBlock *b=incomplete_reply.text.first;b;b=b->next) transcript_escape(out,b->text,b->used);
        fputc('"',out);
    }
    fputc('}',out);
}
/* 只接受目前頁面的版本和列號。檔案路徑一律由桌面解析。 */
static int transcript_row(const char *args) {
    unsigned revision;
    int i;
    char extra;
    if (sscanf(args,"%u %d%c",&revision,&i,&extra)!=2 || !revision ||
        revision!=chat_branch.revision || transcript.epoch!=chat_epoch ||
        i<0 || i>=count || history[i].role!='a') return -1;
    return i;
}
static char *transcript_thumbnail(const char *args) {
    int i=transcript_row(args);
    if (i<0 || !chat_image_response(i)) return NULL;
    static const char digits[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t n=CHAT_IMAGE_SIDE*CHAT_IMAGE_SIDE;
    char *result=malloc(n*4+1);
    if (!result) return NULL;
    for (size_t j=0;j<n;j++) {
        uint32_t pixel=chat_branch.images[i].pixels[j];
        for (int k=0;k<4;k++) result[4*j+k]=digits[(pixel>>(18-6*k))&63];
    }
    result[4*n]=0;
    return result;
}
static bool chat_attach_image(const char *path,void *thread);
static bool transcript_action(const char *cmd) {
    const char *args=strchr(cmd,' ');
    if (!args || !transcript.shown || window_focus()!=WIN_NONE || screen_guard_active() ||
        !chat_branch_available() || chat_paging.pending) return false;
    int i=transcript_row(args+1);
    if (i<0) return false;
    if (!strncmp(cmd,"outputs ",8) && chat_branch.outputs[i].total) {
        tool_log_open_outputs(chat_branch.index[i]);
        return true;
    }
    const char *path=chat_branch.images[i].path;
    if (!chat_image_response(i) || !*path) return false;
    if (!strncmp(cmd,"edit ",5)) return chat_attach_image(path,active);
    if (strncmp(cmd,"open ",5)) return false;
    files_open_image(path);
    return true;
}
static char *transcript_data(bool init) {
    char *data=NULL;
    size_t length=0;
    FILE *out=open_memstream(&data,&length);
    if (!out) return NULL;
    init=init || transcript.reset_page || transcript.items>count;
    int first=init ? 0 : transcript.items;
    if (first && transcript.sent!=transcript.serial) first--;
    fprintf(out,"{\"serial\":%u,\"lang\":\"%s\",\"font\":%d,\"top\":%d,\"first\":%d,\"dy\":%d,\"messages\":[",
        transcript.serial,locale_tags[transcript.locale],transcript.font,transcript.top,first,transcript.dy);
    for (int i=first;i<count;i++) {
        bool user=history[i].role=='u';
        /* 串流追加時只傳尚未送出的位元組。區塊可重新配置，不能持有舊指標。 */
        bool append=!init && !transcript.reset_tail && !user && i==transcript.items-1;
        size_t skip=append ? transcript.tail_bytes : 0;
        fprintf(out,"%s{\"role\":\"%s\",\"timestamp_ms\":%llu,\"copy\":%d,\"append\":%d,\"stream\":%d,\"content\":\"",
                i==first?"":",",user?"user":"assistant",history[i].timestamp_ms,chat_can_copy_message(i),append,stream && i==count-1 && !user);
        size_t bytes=0;
        if (user) {
            const char *plain=chat_prompt_text(history[i].text);
            transcript_escape(out,plain,strlen(plain));
        } else for (RichBlock *b=history[i].reply.first;b;b=b->next) {
            size_t used=(size_t)b->used;
            bytes+=used;
            if (skip>=used) { skip-=used; continue; }
            transcript_escape(out,b->text+skip,used-skip);
            skip=0;
        }
        if (i==count-1) transcript.tail_bytes=bytes;
        fputs("\"}",out);
    }
    fputc(']',out);
    if (init && transcript_position.valid && transcript_position.epoch==chat_epoch)
        fprintf(out,",\"position\":%d",transcript_position.offset);
    if (init || transcript_assets_changed() || (transcript.reset_tail && chat_branch.revision))
        transcript_assets(out);
    fputc('}',out);
    bool error=ferror(out);
    if (fclose(out) || error || length>4*1024*1024) { free(data); return NULL; }
    transcript.reset_page=transcript.reset_tail=false;
    transcript.assets_dirty=false;
    transcript.revision=chat_branch.revision;
    transcript.preview=transcript_preview();
    transcript.items=count;
    transcript.dy=0;
    transcript.sent=transcript.serial;
    transcript.waiting=false;
    return data;
}
static bool transcript_command(const char *cmd) {
    int i,w,h,overflow,offset,n;
    unsigned serial;
    if (!strncmp(cmd,"selection ",10)) {
        if (!transcript.shown || transcript.epoch!=chat_epoch || draft_focused ||
            strlen(cmd+10)>=sizeof transcript_selection) return false;
        copy(transcript_selection,sizeof transcript_selection,cmd+10);
        return true;
    }
    if (sscanf(cmd,"rects %u %d %d %d %d%n",&serial,&w,&h,&overflow,&offset,&n)==5) {
        if (offset < -1 || offset>100000000) return false;
        if (serial==transcript.sent && transcript.epoch==chat_epoch) {
            transcript.ready=true;
            transcript_position=(__typeof__(transcript_position)){chat_epoch,offset,true};
        }
        if (serial!=transcript.serial || w<=0 || h<=0 || w>16384 || h>16384) return false;
        cmd+=n;
        struct ControlRect box=transcript.bounds;
        memset(transcript.rect,0,sizeof transcript.rect);
        int x,y,width,bottom;
        while (sscanf(cmd," %d %d %d %d %d%n",&i,&x,&y,&width,&bottom,&n)==5) {
            cmd+=n;
            if (i<0 || i>=count || x<0 || x>w || y<0 || bottom>h || bottom<=y || width<0 || width>w) continue;
            transcript.rect[i]=(struct ControlRect){box.x+x*box.w/w,box.y+y*box.h/h,width*box.w/w,(bottom-y)*box.h/h};
        }
        if (!transcript.shown || transcript.overflow!=(overflow!=0)) dirty=true;
        else memcpy(chat_branch.message_region,transcript.rect,sizeof transcript.rect);
        transcript.overflow=overflow!=0;
    } else if (same(cmd,"older")) chat_page_request(CHAT_PAGE_OLDER);
    else if (same(cmd,"newer")) chat_page_request(CHAT_PAGE_NEWER);
    else if (sscanf(cmd,"copy %d",&i)==1) return chat_copy_message(i);
    else return transcript_action(cmd);
    return true;
}
static void transcript_poll(uint64_t now,bool visible) {
    if (!chat_web) return;
    chat_web->bind(true);
    unsigned old_w,old_h,first,length;
    const uint32_t *previous=chat_web->pixels(&old_w,&old_h);
    bool idle=transcript_deadline && now>=transcript_deadline;
    if (transcript.open && (idle || !visible || transcript.epoch!=chat_epoch || !transcript_allowed())) {
        linux_image_detach(previous);
        chat_web->close();
        dirty=true;
        transcript.open=transcript.shown=false;
        transcript_deadline=0;
    }
    transcript.serial=chat_serial;
    bool changed=chat_web->poll(&first,&length);
    if (transcript.open) {
        if (changed) {
            unsigned w,h;
            const uint32_t *pixels=chat_web->pixels(&w,&h);
            struct LayerPatch patches[GFX_LAYER_PATCH_LIMIT];
            unsigned n=chat_web->patches ? chat_web->patches(patches,GFX_LAYER_PATCH_LIMIT) : 0;
            if (old_w!=w || old_h!=h || !linux_refresh_image_patches(previous,pixels,w*h,first,length,patches,n)) {
                linux_image_detach(previous);
                dirty=true;
            }
        }
        unsigned id;
        char *cmd=chat_web->request(&id);
        if (cmd) {
            if (same(cmd,"init") || same(cmd,"sync")) {
                char *data=transcript_data(same(cmd,"init"));
                if (data) chat_web->reply(id,data);
                else transcript.failed=true;
                free(data);
            } else if (!strncmp(cmd,"thumb ",6)) {
                char *data=transcript_thumbnail(cmd+6);
                chat_web->reply(id,data ? data : "error");
                free(data);
            } else {
                chat_web->bind(false);
                bool ok=transcript_command(cmd);
                chat_web->bind(true);
                chat_web->reply(id,ok?"ok":"error");
            }
            free(cmd);
        }
        if (transcript.failed || chat_web->failed() ||
            (transcript.visible && (!transcript.ready || transcript.waiting) && now-transcript.started>15000)) {
            linux_image_detach(chat_web->pixels(&old_w,&old_h));
            chat_web->close();
            transcript.open=transcript.shown=false;
            transcript_deadline=0;
            transcript.failed=dirty=true;
        } else if (transcript.visible && transcript.ready && !transcript.waiting &&
                   (transcript.sent!=transcript.serial || transcript.dy || transcript_assets_changed())) {
            transcript.waiting=chat_web->notify();
            transcript.started=now;
            if (!transcript.waiting) transcript.failed=true;
        }
    }
    chat_web->bind(false);
}
static bool transcript_draw(int x,int y,int right,int bottom) {
    int w=right-x,h=bottom-y;
    if (!chat_web || w<100 || h<60 || !transcript_allowed()) return false;
    if (windows_chat_covered(x+tx,y+ty,w,h)) return true;
    // 切頁和首幀等待期間由 WebView 保留訊息區，避免先畫出舊版原生氣泡。
    if (transcript.epoch!=chat_epoch && transcript.open) { dirty=true; return true; }
    if (transcript.failed && transcript.epoch==chat_epoch) return false;
    chat_web->bind(true);
    // 遮住期間暫停畫格確認，恢復時重新計算等待時間，沿用原本的差分底圖。
    if (!transcript.open || transcript_deadline) {
        chat_web->visible(true);
        transcript.started=hal.millis();
    }
    if (!transcript.open) {
        transcript=(__typeof__(transcript)){.started=hal.millis(),.epoch=chat_epoch,.top=chat_page_top};
        transcript.open=chat_web->open(locale_tags[desktop_locale()],w,h);
        if (!transcript.open) { chat_web->close(); transcript.failed=true; }
    } else chat_web->resize(w,h);
    transcript.visible=true;
    transcript.bounds=(struct ControlRect){x,y,w,h};
    int font=linux_font_pixels(16);
    if (transcript.font!=font || transcript.locale!=desktop_locale()) {
        if (transcript.locale!=desktop_locale()) transcript.reset_page=true;
        transcript.locale=desktop_locale();
        transcript.font=font;
        chat_serial++;
    }
    transcript.serial=chat_serial;
    if (transcript.open && transcript.ready && !transcript.waiting &&
        (transcript.sent!=transcript.serial || transcript_assets_changed())) {
        transcript.waiting=chat_web->notify();
        transcript.started=hal.millis();
    }
    const uint32_t *pixels=chat_web->pixels(&transcript.sw,&transcript.sh);
    transcript.shown=transcript.ready && pixels;
    if (transcript.shown) {
        if (window_focus()==WIN_NONE) linux_image_blit_scaled(x,y,w,h,pixels,transcript.sw,transcript.sh);
        else linux_blit_rgb(x,y,w,h,pixels,transcript.sw,transcript.sh);
        memcpy(chat_branch.message_region,transcript.rect,sizeof transcript.rect);
        chat_bar=(struct ScrollBar){0};
        chat_history_overflow=transcript.overflow;
    }
    chat_web->bind(false);
    return transcript.open;
}
static void transcript_scroll(int dy) {
    /* 等待 WebView 回傳差分畫格，滾輪本身不要求桌面重畫舊畫面。 */
    transcript.dy=clamp(transcript.dy+dy,-4096,4096);
}
static void transcript_pointer(unsigned kind,int x,int y) {
    struct ControlRect b=transcript.bounds;
    if (!transcript.shown || transcript.epoch!=chat_epoch) { transcript_drag=false; return; }
    chat_web->bind(true);
    chat_web->pointer(kind,clamp(x-b.x,0,b.w-1)*transcript.sw/b.w,
                           clamp(y-b.y,0,b.h-1)*transcript.sh/b.h);
    chat_web->bind(false);
}
static bool transcript_tap(int x,int y) {
    struct ControlRect b=transcript.bounds;
    if (!transcript.shown || transcript.epoch!=chat_epoch || !control_contains(b,x,y)) return false;
    transcript_drag=true;
    transcript_pointer(WEB_EDITOR_POINTER_DOWN,x,y);
    return true;
}
