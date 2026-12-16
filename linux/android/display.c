#define _GNU_SOURCE
#include <errno.h>
#include <linux/input-event-codes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server.h>
#include <xkbcommon/xkbcommon.h>
#include "xdg-shell.h"

/* 每個 APK 使用一個獨立程序。fd 0 是桌面通道，fd 1 為已綁定的私有監聽端。 */
typedef struct wl_client Client;
typedef struct wl_resource Resource;
typedef struct { uint32_t kind,x,y,w,h; } Packet;
enum { WIDTH=960, HEIGHT=540 };
static struct wl_display *display;
static struct wl_event_source *control, *timer;
static Resource *main_surface,*pointer,*keyboard;
static struct xkb_keymap *map;
static struct xkb_state *keys;
static int keyfd;
static size_t keylen;
static uint32_t buttons;
static bool entered,focused;
static struct wl_list callbacks,windows;
struct Surface {
    Resource *buffer,*xdg,*top;
    struct wl_listener released;
    struct wl_list pending;
    bool configured,detached;
    Resource *surface;
    struct wl_list stack;
    uint32_t *image;
    int w,h;
};
static uint32_t millis(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC,&ts);
    return ts.tv_sec*1000u + ts.tv_nsec/1000000;
}
static uint32_t serial(void) { return wl_display_next_serial(display); }
static void stop(void) { wl_display_terminate(display); }
static void drop(Client *c,Resource *r) { wl_resource_destroy(r); }
static void unlink_callback(Resource *r) { wl_list_remove(wl_resource_get_link(r)); }
static void complete(struct wl_list *list) {
    Resource *r,*next;
    wl_resource_for_each_safe(r,next,list) {
        wl_callback_send_done(r,millis());
        wl_resource_destroy(r);
    }
}
static int tick(void *unused) { complete(&callbacks); return 0; }
static Resource *make(Client *c,const struct wl_interface *type,uint32_t v,uint32_t id,
                      const void *impl,void *data,wl_resource_destroy_func_t release) {
    Resource *r=wl_resource_create(c,type,v,id);
    if (!r) { wl_client_post_no_memory(c); return NULL; }
    wl_resource_set_implementation(r,impl,data,release);
    return r;
}

/* 只保留傳送中的矩形與最新畫面。桌面忙碌時合併後續更新，不累積畫格。 */
static uint32_t *pixels;
static uint8_t wire[WIDTH*HEIGHT*sizeof(uint32_t)+sizeof(Packet)*3];
static size_t offset,length;
static int width,height,first,last;
static bool resized;
static void flush(void) {
    for (;;) {
        if (offset==length) {
            if (first>=last) break;
            offset=length=0;
            if (resized) {
                Packet p={1,0,0,width,height};
                memcpy(wire,&p,sizeof p);
                length+=sizeof p;
                resized=false;
            }
            Packet rect={2,0,first,width,last-first}, end={4,0,0,0,0};
            memcpy(wire+length,&rect,sizeof rect);
            length+=sizeof rect;
            size_t bytes=(last-first)*width*4u;
            memcpy(wire+length,pixels+first*width,bytes);
            length+=bytes;
            memcpy(wire+length,&end,sizeof end);
            length+=sizeof end;
            first=height; last=0;
        }
        ssize_t n=send(0,wire+offset,length-offset,MSG_NOSIGNAL|MSG_DONTWAIT);
        if (n<0 && errno==EINTR) continue;
        if (n<0 && errno==EAGAIN) break;
        if (n<=0) { stop(); return; }
        offset+=(size_t)n;
    }
    wl_event_source_fd_update(control,WL_EVENT_READABLE|(offset<length ? WL_EVENT_WRITABLE:0));
}
// 同一個 APK 的頂層視窗共用桌面通道。新視窗有首幀才切換，背景重繪不搶焦點。
static void focus(void);
static bool same_client(Resource *r);
static void activate(struct Surface *s) {
    if (entered && same_client(pointer)) wl_pointer_send_leave(pointer,serial(),main_surface);
    if (focused && same_client(keyboard)) wl_keyboard_send_leave(keyboard,serial(),main_surface);
    entered=focused=false;
    main_surface=s ? s->surface : NULL;
    pixels=s ? s->image : NULL;
    width=s ? s->w : 0; height=s ? s->h : 0;
    first=0; last=height; resized=true;
    if (s) { focus(); flush(); }
}
static void unmap(struct Surface *s) {
    s->configured=false;
    if (!s->image) return;
    wl_list_remove(&s->stack);
    if (main_surface==s->surface) {
        struct Surface *prev=NULL;
        if (!wl_list_empty(&windows)) prev=wl_container_of(windows.next,prev,stack);
        activate(prev);
    }
    free(s->image);
    s->image=NULL;
}
static void present(struct Surface *s,Resource *buffer) {
    struct wl_shm_buffer *shm=wl_shm_buffer_get(buffer);
    if (!shm) { stop(); return; }
    int w=wl_shm_buffer_get_width(shm),h=wl_shm_buffer_get_height(shm);
    int stride=wl_shm_buffer_get_stride(shm);
    uint32_t fmt=wl_shm_buffer_get_format(shm);
    if (w<=0 || h<=0 || w>WIDTH || h>HEIGHT || stride<w*4 ||
        (fmt!=WL_SHM_FORMAT_ARGB8888 && fmt!=WL_SHM_FORMAT_XRGB8888)) { stop(); return; }
    bool fresh=!s->image;
    if (fresh) {
        if (wl_list_length(&windows)>=8) {
            wl_client_post_no_memory(wl_resource_get_client(s->surface));
            return;
        }
        s->image=malloc(WIDTH*HEIGHT*sizeof *pixels);
        if (!s->image) { wl_client_post_no_memory(wl_resource_get_client(s->surface)); return; }
        wl_list_insert(&windows,&s->stack);
    }
    bool visible=main_surface==s->surface;
    s->w=w; s->h=h;
    if (visible && (w!=width || h!=height)) {
        width=w; height=h; resized=true; first=0; last=h;
    }
    wl_shm_buffer_begin_access(shm);
    const uint8_t *src=wl_shm_buffer_get_data(shm);
    for (int y=0;y<h;y++,src+=stride) {
        uint32_t *dst=s->image+y*w;
        if (!fresh && !resized && !memcmp(dst,src,w*4u)) continue;
        memcpy(dst,src,w*4u);
        if (!visible) continue;
        if (first>y) first=y;
        if (last<=y) last=y+1;
    }
    wl_shm_buffer_end_access(shm);
    if (fresh) activate(s);
    else if (visible) flush();
}
static void forget_buffer(struct wl_listener *l,void *data) {
    struct Surface *s=wl_container_of(l,s,released);
    wl_list_remove(&l->link);
    s->buffer=NULL;
}
static void attach(Client *c,Resource *r,Resource *buf,int32_t x,int32_t y) {
    struct Surface *s=wl_resource_get_user_data(r);
    if (s->buffer) forget_buffer(&s->released,NULL);
    s->detached=buf==NULL;
    s->buffer=buf;
    if (buf) wl_resource_add_destroy_listener(buf,&s->released);
}
static void frame(Client *c,Resource *r,uint32_t id) {
    struct Surface *s=wl_resource_get_user_data(r);
    Resource *cb=make(c,&wl_callback_interface,1,id,NULL,NULL,unlink_callback);
    if (cb) wl_list_insert(s->pending.prev,wl_resource_get_link(cb));
}
static void commit(Client *c,Resource *r) {
    struct Surface *s=wl_resource_get_user_data(r);
    if (s->detached) { unmap(s); s->detached=false; }
    else if (s->top && s->xdg && !s->configured) {
        struct wl_array a;
        wl_array_init(&a);
        uint32_t *state=wl_array_add(&a,2*sizeof *state);
        if (!state) { wl_client_post_no_memory(c); return; }
        state[0]=XDG_TOPLEVEL_STATE_ACTIVATED;
        state[1]=XDG_TOPLEVEL_STATE_FULLSCREEN;
        xdg_toplevel_send_configure(s->top,WIDTH,HEIGHT,&a);
        xdg_surface_send_configure(s->xdg,serial());
        wl_array_release(&a);
        s->configured=true;
    }
    if (s->buffer) {
        if (s->top && s->xdg) present(s,s->buffer);
        wl_buffer_send_release(s->buffer);
        forget_buffer(&s->released,NULL);
    }
    if (!wl_list_empty(&s->pending)) {
        if (wl_list_empty(&callbacks)) wl_event_source_timer_update(timer,16);
        wl_list_insert_list(callbacks.prev,&s->pending);
        wl_list_init(&s->pending);
    }
}
static void surface_destroy(Resource *r) {
    struct Surface *s=wl_resource_get_user_data(r);
    unmap(s);
    if (s->buffer) forget_buffer(&s->released,NULL);
    if (s->xdg) wl_resource_set_user_data(s->xdg,NULL);
    if (s->top) wl_resource_set_user_data(s->top,NULL);
    Resource *cb,*next;
    wl_resource_for_each_safe(cb,next,&s->pending) wl_resource_destroy(cb);
    free(s);
}
static void area(Client *c,Resource *r,int32_t x,int32_t y,int32_t w,int32_t h) {}
static void region(Client *c,Resource *r,Resource *a) {}
static void integer(Client *c,Resource *r,int32_t n) {}
static void number(Client *c,Resource *r,uint32_t n) {}
static const struct wl_surface_interface surfaces={
    .destroy=drop,.attach=attach,.damage=area,.frame=frame,.set_opaque_region=region,
    .set_input_region=region,.commit=commit,.set_buffer_transform=integer,
    .set_buffer_scale=integer,.damage_buffer=area
};
static void new_surface(Client *c,Resource *r,uint32_t id) {
    struct Surface *s=calloc(1,sizeof *s);
    if (!s) { wl_client_post_no_memory(c); return; }
    wl_list_init(&s->pending);
    s->released.notify=forget_buffer;
    if (!make(c,&wl_surface_interface,wl_resource_get_version(r),id,&surfaces,s,surface_destroy)) free(s);
}
static void new_region(Client *c,Resource *r,uint32_t id) {
    static const struct wl_region_interface regions={.destroy=drop,.add=area,.subtract=area};
    make(c,&wl_region_interface,1,id,&regions,NULL,NULL);
}
static void compositor(Client *c,void *data,uint32_t v,uint32_t id) {
    static const struct wl_compositor_interface impl={.create_surface=new_surface,.create_region=new_region};
    make(c,&wl_compositor_interface,v,id,&impl,NULL,NULL);
}

/* xdg-shell 的主視窗固定使用桌面內容區，縮放與外框由 AgenticOS 處理。 */
static void text(Client *c,Resource *r,const char *value) {}
static void limits(Client *c,Resource *r,int32_t w,int32_t h) {}
static void empty(Client *c,Resource *r) {}
static void move(Client *c,Resource *r,Resource *seat,uint32_t sn) {}
static void resize(Client *c,Resource *r,Resource *seat,uint32_t sn,uint32_t edge) {}
static void menu(Client *c,Resource *r,Resource *seat,uint32_t sn,int32_t x,int32_t y) {}
static void clear_role(Resource *r) {
    struct Surface *s=wl_resource_get_user_data(r);
    if (!s) return;
    unmap(s);
    if (r==s->top) s->top=NULL;
    if (r==s->xdg) s->xdg=NULL;
}
static void toplevel(Client *c,Resource *r,uint32_t id) {
    static const struct xdg_toplevel_interface impl={
        .destroy=drop,.set_parent=region,.set_title=text,.set_app_id=text,.show_window_menu=menu,
        .move=move,.resize=resize,.set_max_size=limits,.set_min_size=limits,.set_maximized=empty,
        .unset_maximized=empty,.set_fullscreen=region,.unset_fullscreen=empty,.set_minimized=empty
    };
    struct Surface *s=wl_resource_get_user_data(r);
    if (!s || s->top) { wl_resource_post_error(r,XDG_SURFACE_ERROR_ALREADY_CONSTRUCTED,"invalid role"); return; }
    s->top=make(c,&xdg_toplevel_interface,1,id,&impl,s,clear_role);
}
static void popup(Client *c,Resource *r,uint32_t id,Resource *parent,Resource *pos) {
    wl_resource_post_error(r,XDG_SURFACE_ERROR_NOT_CONSTRUCTED,"popups unavailable");
}
static void shell_surface(Client *c,Resource *r,uint32_t id,Resource *surface) {
    static const struct xdg_surface_interface impl={
        .destroy=drop,.get_toplevel=toplevel,.get_popup=popup,.set_window_geometry=area,.ack_configure=number
    };
    struct Surface *s=wl_resource_get_user_data(surface);
    if (s->xdg || s->top) { wl_resource_post_error(r,XDG_WM_BASE_ERROR_ROLE,"duplicate role"); return; }
    s->surface=surface;
    s->xdg=make(c,&xdg_surface_interface,1,id,&impl,s,clear_role);
}
static void reject(Client *c,Resource *r,uint32_t id) {
    wl_resource_post_error(r,0,"unsupported interface");
}
static void shell(Client *c,void *data,uint32_t v,uint32_t id) {
    static const struct xdg_wm_base_interface impl={drop,reject,shell_surface,number};
    make(c,&xdg_wm_base_interface,v,id,&impl,NULL,NULL);
}
static void output(Client *c,void *data,uint32_t v,uint32_t id) {
    Resource *r=make(c,&wl_output_interface,v,id,NULL,NULL,NULL);
    if (!r) return;
    wl_output_send_geometry(r,0,0,254,143,WL_OUTPUT_SUBPIXEL_UNKNOWN,"AgenticOS","Desktop",0);
    wl_output_send_mode(r,WL_OUTPUT_MODE_CURRENT|WL_OUTPUT_MODE_PREFERRED,WIDTH,HEIGHT,60000);
    if (v>=2) { wl_output_send_scale(r,1); wl_output_send_done(r); }
}

static bool same_client(Resource *r) {
    return r && main_surface && wl_resource_get_client(r)==wl_resource_get_client(main_surface);
}
static void modifiers(void) {
    wl_keyboard_send_modifiers(keyboard,serial(),xkb_state_serialize_mods(keys,XKB_STATE_MODS_DEPRESSED),
        xkb_state_serialize_mods(keys,XKB_STATE_MODS_LATCHED),
        xkb_state_serialize_mods(keys,XKB_STATE_MODS_LOCKED),0);
}
static void focus(void) {
    if (same_client(pointer) && !entered) {
        wl_pointer_send_enter(pointer,serial(),main_surface,0,0);
        entered=true;
    }
    if (same_client(keyboard) && !focused) {
        struct wl_array a;
        wl_array_init(&a);
        wl_keyboard_send_enter(keyboard,serial(),main_surface,&a);
        modifiers();
        focused=true;
    }
}
static void cursor(Client *c,Resource *r,uint32_t sn,Resource *s,int32_t x,int32_t y) {}
static void lost(Resource *r) {
    if (pointer==r) { pointer=NULL; entered=false; }
    if (keyboard==r) { keyboard=NULL; focused=false; }
}
static void get_pointer(Client *c,Resource *r,uint32_t id) {
    static const struct wl_pointer_interface impl={cursor,drop};
    pointer=make(c,&wl_pointer_interface,wl_resource_get_version(r),id,&impl,NULL,lost);
    entered=false;
    focus();
}
static void get_keyboard(Client *c,Resource *r,uint32_t id) {
    static const struct wl_keyboard_interface impl={drop};
    keyboard=make(c,&wl_keyboard_interface,wl_resource_get_version(r),id,&impl,NULL,lost);
    focused=false;
    if (!keyboard) return;
    wl_keyboard_send_keymap(keyboard,WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1,keyfd,keylen);
    if (wl_resource_get_version(keyboard)>=4) wl_keyboard_send_repeat_info(keyboard,0,400);
    focus();
}
static void seat(Client *c,void *data,uint32_t v,uint32_t id) {
    static const struct wl_seat_interface impl={get_pointer,get_keyboard,reject,drop};
    Resource *r=make(c,&wl_seat_interface,v,id,&impl,NULL,NULL);
    if (!r) return;
    wl_seat_send_capabilities(r,WL_SEAT_CAPABILITY_POINTER|WL_SEAT_CAPABILITY_KEYBOARD);
    if (v>=2) wl_seat_send_name(r,"AgenticOS");
}
static void input(Packet p) {
    if (p.kind==1 && entered && same_client(pointer)) {
        uint32_t now=millis();
        wl_pointer_send_motion(pointer,now,wl_fixed_from_int(p.x),wl_fixed_from_int(p.y));
        const uint32_t btn[]={BTN_LEFT,BTN_MIDDLE,BTN_RIGHT};
        for (unsigned i=0;i<3;i++) if ((buttons^p.w)&(1u<<i))
            wl_pointer_send_button(pointer,serial(),now,btn[i],(p.w>>i)&1u);
        if (p.w&24) wl_pointer_send_axis(pointer,now,WL_POINTER_AXIS_VERTICAL_SCROLL,
                                        wl_fixed_from_int((p.w&8)?-10:10));
        buttons=p.w;
    } else if (p.kind==2 && focused && same_client(keyboard)) {
        for (xkb_keycode_t k=8;k<=xkb_keymap_max_keycode(map);k++) {
            const xkb_keysym_t *syms;
            for (int level=0;level<2;level++) {
                if (xkb_keymap_key_get_syms_by_level(map,k,0,level,&syms)!=1 || *syms!=p.x) continue;
                wl_keyboard_send_key(keyboard,serial(),millis(),k-8,p.y!=0);
                if (xkb_state_update_key(keys,k,p.y?XKB_KEY_DOWN:XKB_KEY_UP)) modifiers();
                return;
            }
        }
    } else if (p.kind==3 && width) {
        first=0; last=height; flush();
    }
}
static int desktop(int fd,uint32_t mask,void *data) {
    static Packet p;
    static size_t have;
    if (mask&(WL_EVENT_HANGUP|WL_EVENT_ERROR)) { stop(); return 0; }
    if (mask&WL_EVENT_WRITABLE) flush();
    if (mask&WL_EVENT_READABLE) {
        ssize_t n=recv(fd,(char *)&p+have,sizeof p-have,MSG_DONTWAIT);
        if (n<0 && (errno==EAGAIN || errno==EINTR)) return 0;
        if (n<=0) { stop(); return 0; }
        have+=(size_t)n;
        if (have==sizeof p) { input(p); have=0; }
    }
    return 0;
}
/* GDK 啟動必須有資料裝置。此工作階段不轉送系統剪貼簿或檔案拖放。 */
static void selection(Client *c,Resource *r,Resource *source,uint32_t sn) {
    if (source) wl_data_source_send_cancelled(source);
}
static void drag(Client *c,Resource *r,Resource *source,Resource *origin,Resource *icon,uint32_t sn) {
    selection(c,r,source,sn);
}
static void device(Client *c,Resource *r,uint32_t id,Resource *seat_resource) {
    static const struct wl_data_device_interface impl={drag,selection,drop};
    make(c,&wl_data_device_interface,wl_resource_get_version(r),id,&impl,NULL,NULL);
}
static void source(Client *c,Resource *r,uint32_t id) {
    static const struct wl_data_source_interface impl={text,drop,number};
    make(c,&wl_data_source_interface,wl_resource_get_version(r),id,&impl,NULL,NULL);
}
static void manager(Client *c,void *data,uint32_t v,uint32_t id) {
    static const struct wl_data_device_manager_interface impl={.create_data_source=source,.get_data_device=device};
    make(c,&wl_data_device_manager_interface,v,id,&impl,NULL,NULL);
}
int main(void) {
    struct xkb_context *ctx=xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!ctx) return 1;
    struct xkb_rule_names names={.layout="us"};
    map=xkb_keymap_new_from_names(ctx,&names,XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!map || !(keys=xkb_state_new(map))) return 1;
    char *str=xkb_keymap_get_as_string(map,XKB_KEYMAP_FORMAT_TEXT_V1);
    if (!str) return 1;
    keylen=strlen(str)+1;
    keyfd=memfd_create("android-keymap",MFD_CLOEXEC|MFD_ALLOW_SEALING);
    if (keyfd<0 || write(keyfd,str,keylen)!=(ssize_t)keylen) return 1;
    free(str);
    wl_list_init(&callbacks);
    wl_list_init(&windows);
    display=wl_display_create();
    if (!display || wl_display_init_shm(display)<0 ||
        !wl_global_create(display,&wl_compositor_interface,4,NULL,compositor) ||
        !wl_global_create(display,&xdg_wm_base_interface,1,NULL,shell) ||
        !wl_global_create(display,&wl_output_interface,2,NULL,output) ||
        !wl_global_create(display,&wl_data_device_manager_interface,3,NULL,manager) ||
        !wl_global_create(display,&wl_seat_interface,4,NULL,seat) ||
        wl_display_add_socket_fd(display,1)<0) return 1;
    struct wl_event_loop *loop=wl_display_get_event_loop(display);
    control=wl_event_loop_add_fd(loop,0,WL_EVENT_READABLE,desktop,NULL);
    timer=wl_event_loop_add_timer(loop,tick,NULL);
    if (!control || !timer) return 1;
    wl_display_run(display);
    wl_display_destroy_clients(display);
    wl_event_source_remove(timer);
    wl_event_source_remove(control);
    wl_display_destroy(display);
    xkb_state_unref(keys);
    xkb_keymap_unref(map);
    xkb_context_unref(ctx);
    close(keyfd);
    return 0;
}
