#if defined(AGENTICOS_LINUX) && !defined(_POSIX_C_SOURCE) && !defined(_GNU_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(AGENTICOS_LINUX) || defined(AGENTICOS_UEFI)
#include "messages.h"
#endif
#ifdef AGENTICOS_LINUX
#include "../linux/ui/controls.h"
#include "../linux/sharing/remote-viewer.h"
#include "../linux/installer/view.h"
#include <time.h>
#include "../linux/ui/theme-runtime.h"
#include "../linux/ui/collection.h"
#include "../linux/input/clipboard.h"
#include "../linux/sharing/screen-share.h"
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../linux/input/ime.h"
#include "../linux/ui/input-text.h"
#include "../linux/agent/conversation-draft.h"
#include "../linux/input/keyboard.h"
#include "../linux/display/display-size.h"
#include "../linux/display/host-display.h"
#include "../linux/monitor/hardware-status.h"
#include "../linux/display/display-motion.h"
#include "../linux/display/magnifier.h"
#include "../linux/ui/surface.h"
#include "../linux/display/display-timing.h"
#include "../linux/shell/desktop-open.h"
#include "../linux/browser/client.h"
#include "../linux/display/screenshot.h"
#include "../linux/shell/power.h"
#include "../linux/shell/screen-idle.h"
#include "../linux/shell/startup-apps.h"
#include "../linux/ui/activity.h"
#include "../linux/ui/font.h"
#include "../linux/display/pointer-frame.h"
#include "../linux/ui/coverage.h"
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../linux/ui/icons.h"
#include "../linux/shell/windows.h"
#include "../linux/apps/app-view.h"
#include "../linux/apps/video-view.h"
#include "../linux/apps/media-view.h"
#include "../linux/sharing/remote-viewer.h"
#include "../linux/sharing/vnc-share.h"
#include "../linux/sharing/vnc-viewer.h"
#include "../linux/sharing/yourdesk.h"
#include "../linux/files/file-picker.h"
#include "../linux/apps/text-editor.h"
#include "../linux/agent/plan-view.h"
#include "../linux/agent/reply-question.h"
#include "../linux/agent/memory-view.h"
#include "../linux/files/files-view.h"
#include "../linux/apps/git-view.h"
#include "../linux/monitor/hardware-view.h"
#include "../linux/monitor/monitor-view.h"
#include "../linux/terminal/terminal.h"
#include "../linux/installer/provider-view.h"
#include "../linux/agent/tool-log.h"
#include "../linux/shell/quick-launch.h"
#include "../linux/input/clipboard-view.h"
#include "../linux/clock/clock-timer.h"
#include "../linux/input/character-view.h"
#include "../linux/apps/calculator-view.h"
#include "../linux/display/color-meter.h"
#include "../linux/shell/notification-view.h"
#include "../linux/shell/shell-menu.h"
#include "../linux/shell/desktop-design.h"
#include "../linux/wallpaper/wallpaper.h"
#include "../linux/media/protocol.h"
#include "../linux/graphics/client.h"
#include "../linux/graphics/damage.h"
#include "../linux/graphics/overlay.h"
#define GRAPHICS_IMAGE_SCALE_LINKAGE __attribute__((noinline))
#include "../linux/graphics/image-scale.h"
#define GRAPHICS_VIDEO_BLEND_LINKAGE __attribute__((noinline))
#include "../linux/graphics/video-blend-row.h"
#define GRAPHICS_VIDEO_GLASS_LINKAGE __attribute__((noinline))
#include "../linux/graphics/video-glass.h"
#endif
#define CATALOG_DATA
#include "boot-splash.h"
#include "voice-orb.h"
#include "richtext.h"
#include "ui.h"
#include "system.h"
#include "strings.h"
extern const uint8_t font_width[], font_bitmap[];
typedef struct {
    uint32_t key, code;
} Entry;
extern const Entry cj_table[], cj_end[];
#ifdef AGENTICOS_LINUX
enum { MAX_W = DESKTOP_MAX_WIDTH, MAX_H = DESKTOP_MAX_HEIGHT };
#else
enum { MAX_W = 1024, MAX_H = 768 };
#endif
enum { DRAFT = DESKTOP_EDIT_BYTES, HISTORY = 24, ROWS = 10 };
enum { ANSWER_CONTROL = 0x1f, SEND_WIDTH = 78, STOP_REPLY_WIDTH = 124 };
enum { HOME_APPEARANCE = 0x06, HOME_PLAYBACK = 0x07 };
enum { REPLY_INSTRUCTION = 0x0e };
enum { REPLY_RESUME = 0x22, RESUME_WIDTH = 146 };
enum { REPLY_PREVIEW = 0x05, REPLY_PREVIEW_LIMIT = 12*1024 };
enum { GLOBAL_MEMORY_FRAME = 0x7f };
static bool global_memory_available;
static Display *display;
static uint32_t *canvas, *desktop_pixels;
static int width, height, mx, my, scroll;
static int tx, ty, cx, cy, cw, ch;
#ifdef AGENTICOS_LINUX
static void announce_visible_rows(int available_height);
static struct DockWorkspace chat_viewport;
static bool chat_viewport_active;
#endif
static void canvas_viewport(int ox, int oy, int x, int y, int w, int h) {
#ifdef AGENTICOS_LINUX
    if (chat_viewport_active) {
        struct DockWorkspace area = chat_viewport;
        ox += area.x;
        oy += area.y;
        if (w > 0 && h > 0) {
            int right = x+w < area.w ? x+w : area.w;
            int bottom = y+h < area.h ? y+h : area.h;
            if (x < 0) x = 0;
            if (y < 0) y = 0;
            w = right-x;
            h = bottom-y;
            x += area.x;
            y += area.y;
            if (w <= 0 || h <= 0) { x = width; y = height; w = h = 1; }
        } else {
            x = area.x; y = area.y; w = area.w; h = area.h;
        }
    }
#endif
    tx = ox;
    ty = oy;
    cx = x;
    cy = y;
    cw = w;
    ch = h;
}
#ifdef AGENTICOS_LINUX
static int pointer_x, pointer_y;
static bool pointer_visible;
static bool touch_title_armed;
static uint64_t touch_title_started;
static bool draft_focused;
// 以游標後的位元組數定位，預設沿用從尾端輸入的行為。
static size_t draft_tail;
static struct {
    bool dragging,selected;
    size_t anchor;
    int left,top,limit;
} draft_mark;
static bool draft_range(const char *text,size_t *lo,size_t *hi) {
    if (!draft_mark.selected) return false;
    size_t n=strlen(text),a=draft_mark.anchor;
    if (a>n || draft_tail>n || ((unsigned char)text[a]&0xc0)==0x80) return false;
    size_t b=n-draft_tail;
    *lo=a<b?a:b; *hi=a<b?b:a;
    return a!=b;
}
static size_t draft_offset(const char *text) {
    size_t end=strlen(text);
    if (draft_tail>end || ((unsigned char)text[end-draft_tail]&0xc0)==0x80) draft_tail=0;
    return end-draft_tail;
}


enum { TOUCH_TITLE_HOLD_MS = 550 };
static bool cursor_on_surface;
static enum CursorShape pointer_shape, previous_shape;
static int previous_x, previous_y;
/* 桌面執行緒只快取形狀，色彩與狀態列透明度仍逐幀套用。 */
struct PointerMask {
    uint8_t pixels[CURSOR_HEIGHT][CURSOR_WIDTH];
    int left,top,right,bottom;
};
static const struct PointerMask *pointer_mask(enum CursorShape shape) {
    static struct PointerMask masks[POINTER_SHAPES];
    struct PointerMask *mask=&masks[shape];
    if (!mask->right) {
        mask->left=CURSOR_WIDTH;
        mask->top=CURSOR_HEIGHT;
        for (int y=0;y<CURSOR_HEIGHT;y++) for (int x=0;x<CURSOR_WIDTH;x++) {
            unsigned pixel=cursor_pixel(shape,x,y);
            if (!pixel) continue;
            mask->pixels[y][x]=pixel;
            if (x<mask->left) mask->left=x;
            if (y<mask->top) mask->top=y;
            if (x>=mask->right) mask->right=x+1;
            mask->bottom=y+1;
        }
    }
    return mask;
}
static unsigned pointer_pixel(unsigned x,unsigned y,bool previous) {
    enum CursorShape shape=previous ? previous_shape : pointer_shape;
    x+=cursor_hot_x(shape)-(previous ? previous_x : pointer_x);
    y+=cursor_hot_y(shape)-(previous ? previous_y : pointer_y);
    if (x>=CURSOR_WIDTH || y>=CURSOR_HEIGHT) return 0;
    return pointer_mask(shape)->pixels[y][x];
}
void linux_viewport(int ox, int oy, int x, int y, int w, int h) {
    canvas_viewport(ox, oy, x, y, w, h);
}
#endif
static unsigned lang, voice_lang = UI_LANGUAGE_COUNT;
bool desktop_voice_follows_system(void) { return voice_lang == UI_LANGUAGE_COUNT; }
unsigned desktop_voice_locale(void) { return desktop_voice_follows_system() ? lang : voice_lang; }
static const char *voice_tag(void) { return locale_tags[desktop_voice_locale()]; }
static bool apps, console;
static bool provider_ready;
static bool dirty = true, moved = true, held, online, bound, busy, recording, details, caps,
            stream;
static unsigned shifts;
static unsigned status_id = T_offline;
static char tool_activity[128], answer_id[24], account[96], draft[DRAFT], composing[49];
static char reply_instruction_pending[sizeof answer_id];
static bool reply_instruction_ready, preserve_reply_draft;
static unsigned ime;
#ifdef AGENTICOS_LINUX
enum { INPUT_METHOD_FRAME = 0x01 };
static unsigned selected_ime[UI_LANGUAGE_COUNT], preferred_ime[UI_LANGUAGE_COUNT], shortcut_modifiers;
static bool shift_tap, use_katakana;
static char smart_zhuyin_preview[IME_CANDIDATE_BYTES];
enum { SMART_PAGE = 7 };
static unsigned smart_choice;
static struct ZhuyinEdit smart_edit;
static bool zhuyin_paged;
static void reset_ime(unsigned index);
#endif
static unsigned choices[256], choice_count, choice_page;
/* 每塊皆可單獨排 Markdown，避免封包或單次排版上限截掉長回覆。 */
enum { RICH_BLOCK_BYTES = 16384 };
typedef struct RichBlock {
    struct RichBlock *next, *previous;
    int capacity;
    int used, width, height, font;
    unsigned language;
#ifdef AGENTICOS_LINUX
    uint64_t layout_id;
#endif
    char text[];
} RichBlock;
typedef struct { RichBlock *first, *last; bool incomplete; } RichMessage;
static void rich_clear(RichMessage *message) {
    while (message->first) {
        RichBlock *block = message->first;
        message->first = block->next;
        memset(block, 0, sizeof(*block) + (size_t)block->used + 1);
        release_pages(block);
    }
    message->last = NULL;
    message->incomplete = false;
}
/* 短回覆從一頁開始。串流跨頁時只替換最後一塊，不改變 Markdown 分段。 */
static RichBlock *rich_reserve(RichMessage *message, RichBlock *old, size_t needed) {
    if (old && needed <= (size_t)old->capacity) return old;
    size_t pages = (sizeof(RichBlock) + needed + 1 + 4095) / 4096;
    RichBlock *block = allocate_pages(pages);
    if (!block) {
        message->incomplete = true;
        set_status("out_of_memory");
        return NULL;
    }
    *block = (RichBlock){.previous = old ? old->previous : message->last};
    block->capacity = (int)(pages * 4096 - sizeof(*block) - 1);
    if (old) {
        block->used = old->used;
        memcpy(block->text, old->text, old->used);
#ifdef AGENTICOS_LINUX
        block->layout_id = old->layout_id;
#endif
        memset(old, 0, sizeof(*old) + (size_t)old->used + 1);
        release_pages(old);
    }
    if (block->previous) block->previous->next = block;
    else message->first = block;
    message->last = block;
    return block;
}
static void rich_append(RichMessage *message, const char *s) {
    size_t remaining = length(s);
    RichBlock *b = message->last;
    while (remaining) {
        size_t take = b ? RICH_BLOCK_BYTES - b->used : RICH_BLOCK_BYTES;
        if (take > remaining) take = remaining;
        if (take < remaining) {
            while (take && ((unsigned char)s[take] & 0xc0) == 0x80) take--;
            for (size_t i = take; i > take / 2; i--)
                if (s[i-1] == '\n') { take = i; break; }
        }
        if (take) {
            b = rich_reserve(message, b, (b ? b->used : 0) + take);
            if (!b) return;
            memcpy(b->text + b->used, s, take);
            b->used += (int)take;
            b->text[b->used] = 0;
            b->width = 0;
#ifdef AGENTICOS_LINUX
            if (!b->layout_id && linux_host_fullscreen_supported()) {
                static uint64_t next_layout_id;
                b->layout_id = ++next_layout_id;
            }
#endif
            s += take;
            remaining -= take;
        }
        b = NULL;
    }
}
static int rich_message(RichMessage *message, int x, int y, int w, int top, int bottom, int font, bool dark) {
#ifdef AGENTICOS_LINUX
    font = linux_font_pixels(font);
#endif
    int start = y;
    for (RichBlock *b = message->first; b; b = b->next) {
        bool measure = b->width != w || b->language != lang || b->font != font;
        if (measure || (bottom > top && y < bottom && y + b->height > top)) {
            uint64_t layout_id = 0;
#ifdef AGENTICOS_LINUX
            layout_id = b->layout_id;
#endif
            b->height = rich_render(b->text, (unsigned)b->used, layout_id, x, y, w,
                                    top, bottom, lang, font, dark);
            b->width = w;
            b->font = font;
            b->language = lang;
        }
        y += b->height;
    }
    return y - start;
}
static struct {
    RichMessage reply;
    unsigned long long timestamp_ms;
    char role;
    char text[8193];
    int measured_width, measured_height, measured_font, measured_text_width;
    unsigned measured_lang;
    bool measured_plain;
} history[HISTORY];
static int count;
static struct {
    RichMessage text;
    int width, height, font;
    unsigned language;
    bool truncated;
} incomplete_reply;
static void clear_reply_preview(void) {
    rich_clear(&incomplete_reply.text);
    incomplete_reply.width = 0;
    incomplete_reply.truncated = false;
}
struct ChatReadState {
    unsigned revision;
    size_t first;
    bool known, unread;
};
static struct {
    char id[24], title[129];
    bool pinned, auto_known, auto_context;
    struct ChatReadState read;
} threads[ROWS];
static int thread_count;
static bool threads_prev, threads_next;
#ifdef AGENTICOS_LINUX
enum {
    CHAT_TOOL_INSET_Y = 10, CHAT_TOOL_ROW_HEIGHT = 2*CHAT_TOOL_INSET_Y+CONTROL_QUICK_HEIGHT,
    CHAT_STATUS_ROW_HEIGHT = 28, THREAD_LABEL_Y = CHAT_TOOL_ROW_HEIGHT+12,
    THREAD_LIST_Y = THREAD_LABEL_Y+29, THREAD_PITCH = 60, SIDE_BOTTOM = 136
};
#else
enum { NEW_CHAT_Y = 78, THREAD_LABEL_Y = 133, THREAD_LIST_Y = 156, THREAD_PITCH = 32, SIDE_BOTTOM = 178 };
#endif
static char active[24];
#ifdef AGENTICOS_LINUX
static struct ChatReadState chat_read, delivered_read;
static char saved_draft[DRAFT];
// 僅暫存同一份草稿的圖片指令與選項，對談送出時不帶入來源路徑。
static int pending_keep;
static char parked_image_prefix[DRAFT], next_image_prefix[128];
static uint64_t draft_save_at;
static bool draft_save_failed;

static char chat_file[DRAFT];
#define CHAT_FILE_SUFFIX "\n\n[附件] "
// 使用保留的控制字元區分附件與使用者輸入的純文字。
#define CHAT_FILE_HEADER "\036file\t"
static void restore_conversation_draft(const char *id) {
    conversation_draft_load(id,saved_draft,sizeof saved_draft);
    draft_save_failed=false;
    chat_file[0]=0;
    const char *body=saved_draft;
    if (!strncmp(body,CHAT_FILE_HEADER "/",sizeof CHAT_FILE_HEADER)) {
        const char *path=body+sizeof CHAT_FILE_HEADER-1;
        const char *end=strchr(path,'\n');
        if (end && strcspn(path,"\t\r\n")== (size_t)(end-path)) {
            memcpy(chat_file,path,end-path);
            chat_file[end-path]=0;
            body=end+1;
        }
    }
    memcpy(draft,body,strlen(body)+1);
}
static void save_conversation_draft(void) {
    if (!*active || !conversation_draft_enabled()) return;
    char record[DRAFT];
    const char *text=draft;
    if (*chat_file) {
        int n=snprintf(record,sizeof record,CHAT_FILE_HEADER "%s\n%s",chat_file,draft);
        if (n<0 || (size_t)n>=sizeof record) {
            if (!draft_save_failed) dirty=true;
            draft_save_failed=true;
            return;
        }
        text=record;
    }
    if (!strcmp(saved_draft,text) && !draft_save_failed) return;
    bool saved = conversation_draft_save(active, text);
    if (saved) memcpy(saved_draft, text, strlen(text) + 1);
    if (draft_save_failed != !saved) dirty = true;
    draft_save_failed = !saved;
}

static void conversation_draft_tick(uint64_t now) {
    if (now < draft_save_at) return;
    draft_save_at = now + 750;
    save_conversation_draft();
}

static struct {
    char run[37], thread[sizeof active];
    uint64_t started;
    bool stopping;
} live_reply;

enum { FOLLOWUP_WAIT_MS = 2500, FOLLOWUP_RECEIPT_MS = 4000, FOLLOWUP_ITEMS = 8 };
static struct {
    char next[sizeof live_reply.run], pending_thread[sizeof active], pending_draft[DRAFT];
    char preview[225];
    unsigned count, serial, pending;
    uint64_t sent;
    bool enabled, ready, manage;
} followups;
enum FollowupOperation { QUEUE_IDLE, QUEUE_LIST, QUEUE_READ, QUEUE_EDIT, QUEUE_MOVE, QUEUE_REMOVE };
struct FollowupRow { char run[37], preview[225]; };
static struct {
    struct FollowupRow rows[FOLLOWUP_ITEMS];
    char selected[37], revision[65], input[DRAFT];
    unsigned count, pending, status;
    size_t caret;
    uint64_t sent;
    enum FollowupOperation operation;
    bool refresh, loaded;
} followup_view;
static void followup_open(void);
static void followup_insert(const char *text);

enum { CONVERSATION_EXPORT_FRAME = 0x23, CONVERSATION_EXPORT_WAIT = 30000, CONVERSATION_EXPORT_BOTTOM = 124 };
enum { CONVERSATION_EDIT_FRAME = '*', THREAD_EDIT_TIMEOUT = 12000 };
static bool archive_search_available;
static bool context_compaction_available;
static bool thread_edit_available;
static bool pending_reply_search_available;
static bool parked_reply_search_available;
static unsigned thread_edit_nonce;
static struct {
    char id[sizeof active], title[sizeof threads[0].title], input[DRAFT];
    bool pinned, renaming, archive, compact, auto_known, auto_context, quick;
    struct ChatReadState read;
    unsigned pending, notice, selection;
    uint64_t sent;
} thread_options;
static struct {
    char thread[sizeof active], folder[4096];
    unsigned nonce;
    uint64_t sent;
    bool waiting, failed;
} chat_export;
enum { CHAT_IMAGE_SIDE = 128, CHAT_IMAGE_WIRE_SIDE = 160, CHAT_IMAGE_ROWS = 20,
       CHAT_IMAGE_PARTS = CHAT_IMAGE_WIRE_SIDE / CHAT_IMAGE_ROWS };
struct ChatImage {
    struct ControlRect hit, edit;
    char path[1024];
    unsigned parts,generation;
    uint32_t *pixels;
};
struct ChatFileChip {
    char name[96];
    size_t total;
    struct ControlRect hit;
};
static struct {
    struct ControlRect message_region[HISTORY], copy_region[HISTORY];
    struct ChatFileChip outputs[HISTORY];
    struct ChatImage images[HISTORY];
    size_t index[HISTORY];
    unsigned revision, pending;
    uint64_t sent;
    bool origin;
    bool trace[HISTORY];
} chat_branch;
enum ChatPageDirection { CHAT_PAGE_OLDER, CHAT_PAGE_NEWER, CHAT_PAGE_LATEST, CHAT_PAGE_DIRECTIONS };
static struct {
    unsigned pending;
    uint64_t sent;
    bool older, newer, top;
} chat_paging;
static unsigned reply_outcome_status;
#endif
static char resume_run[37];
static bool reply_parked;
static bool chat_history_page;
static bool chat_history_overflow;
#ifdef AGENTICOS_LINUX
static int chat_scroll_max, chat_scroll_top, chat_scroll_bottom;
static struct ScrollBar chat_bar;
static struct ScrollBarInput chat_bar_input;
#endif
static char deleting_id[24], deleting_title[sizeof threads[0].title];
static bool delete_selected;
static enum HomeMode home_mode;
static bool keypad_numeric = true, num_lock_held;
static unsigned char keypad_held[KEY_KP_DECIMAL-KEY_KP_7+1];
static bool mode_menu;
static bool reply_queue_visible(void) {
    return desktop_agent() && !apps && !console && !details && online && !busy && !recording &&
           *active && *resume_run && !chat_history_page;
}
static bool resume_available(void) { return reply_queue_visible() && !reply_parked; }
static bool reply_instruction_editable(void) {
#ifdef AGENTICOS_LINUX
    if (window_focus() != WIN_NONE) return false;
#endif
    return online && reply_instruction_ready && *answer_id && !*reply_instruction_pending &&
           desktop_agent() && !apps && !console && !details && !recording && !chat_history_page;
}
#ifdef AGENTICOS_LINUX
static bool followup_offer(void) {
    return followups.enabled && reply_instruction_editable() && !live_reply.stopping &&
           *live_reply.run && *active && !strcmp(active,live_reply.thread);
}
static void followup_command(bool cancel);
#endif
static unsigned mode_choice, mic_level, envelope;
static uint64_t orb_at, orb_sample, temp_until;
#ifdef AGENTICOS_LINUX
static uint64_t desktop_frame_at, orb_level_at;
static unsigned desktop_refresh;
static struct PointerFrame pointer_frame;
static bool host_display_visible = true, desktop_observed = true;
static bool quick_ask_pending;
#endif
static uint32_t orb_seed;
static char heard[2049];
static RichMessage response;
static int response_scroll, response_scroll_max, touch_y;
static bool clearing_temporary, home_playing;
enum HomeMode desktop_mode(void) { return home_mode; }
bool desktop_simple(void) { return home_mode == HOME_CONVERSATION; }
bool desktop_agent(void) { return home_mode == HOME_AGENT; }
bool desktop_mode_menu(void) { return mode_menu; }
static uint64_t retention_ms(void) {
#ifdef AGENTICOS_LINUX
    return linux_retention_ms();
#else
    return hal.millis();
#endif
}
static void clear_temporary(void) {
    temp_until=0; response_scroll=response_scroll_max=0;
    home_playing=false;
    for(size_t i=0;i<sizeof heard;i++)heard[i]=0;
    rich_clear(&response); touch_y=0;
}
const char *tr(unsigned id) { return catalog[lang][id]; }
static bool same(const char *a, const char *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static const char *skip_prefix(const char *text,const char *prefix) {
    while (*prefix) if (*text++ != *prefix++) return NULL;
    return text;
}
static void copy(char *dest, size_t n, const char *s) {
    dest[0] = 0;
    append(dest, n, s);
}
static void confirm_thread_delete(const char *id,const char *title) {
    copy(deleting_id,sizeof deleting_id,id);
    copy(deleting_title,sizeof deleting_title,*title ? title : tr(T_newchat));
    delete_selected = false;
    dirty = true;
}
void set_status(const char *s) {
    status_id = T_api_error;
    for (unsigned i = 0; i < T_COUNT; i++) {
        if (same(keys[i], s)) {
            status_id = i;
            break;
        }
    }
    dirty = true;
}
static int clamp(int x, int lo, int hi) { return x < lo ? lo : (x > hi ? hi : x); }
static uint32_t color(uint32_t rgb) {
#ifdef AGENTICOS_LINUX
    rgb = theme_resolve(rgb);
#endif
    return display->rgb ? (rgb >> 16) | ((rgb & 255) << 16) | (rgb & 0xff00) : rgb;
}
#ifdef AGENTICOS_LINUX
static bool drawing_bar;
static unsigned status_dirty;
static unsigned status_edge_first, status_edge_end;
void desktop_status_invalidate(unsigned parts) { status_dirty |= parts; }
static unsigned desktop_bar_height = LINUX_STATUS_HEIGHT;
unsigned linux_desktop_bar_height(void) { return desktop_bar_height; }
static char host_operation;
bool desktop_waiting(const char *operations) {
    while (*operations) if (*operations++ == host_operation) return true;
    return false;
}
void linux_activity(int x, int y, unsigned tint) {
    int l = cw > 0 && cx > 0 ? cx : 0, t = ch > 0 && cy > 0 ? cy : 0;
    int r = cw > 0 && cx + cw < width ? cx + cw : width;
    int b = ch > 0 && cy + ch < height ? cy + ch : height;
    activity_place(canvas, width, x + tx, y + ty, l, t, r, b, color(tint));
}
static struct OrbSpec gpu_orb;
bool desktop_recording(void){return recording;}
void linux_orb_frame(struct OrbSpec *out) { *out=gpu_orb; }
static const uint32_t *layer;
static unsigned layer_count,layer_rgba;
static uint64_t layer_revision, layer_fixed_revision;
static struct LayerUpdate layer_update;
static struct LayerPatch layer_patches[GFX_LAYER_PATCH_LIMIT];
static bool layer_blended, layer_refresh_pending;
static struct {
    const uint32_t *pixels;
    uint64_t used[(MEDIA_WIDTH*MEDIA_HEIGHT+63)/64];
} wallpaper_samples;
static struct DamageRegions retained_damage;
static bool retained_canvas_written;
static void retain_canvas_damage(struct Region area) {
    retained_canvas_written = true;
    graphics_add_region(&retained_damage, area);
}
static bool dma_frame_pending;
static const uint32_t dma_layer_key;
static struct DamageRegions dma_layer_areas;
static bool dma_needs_pixels;
static bool status_video_backdrop;
static struct {
    struct GraphicsVideoEffect items[GFX_VIDEO_EFFECT_MAX];
    uint32_t *input;
    unsigned count, words, outputs, capacity, glass, previews;
    bool changed;
} video_effects;
bool linux_layer_dma(void) { return layer == &dma_layer_key; }
bool linux_layer_dma_needs_pixels(void) { return dma_needs_pixels; }
static bool video_layer_effects(void) {
    return linux_layer_dma() && wallpaper_video_owns_dma() && graphics_supports_video_effects();
}
static bool video_pixel(uint32_t p) {
    return p-GFX_LAYER_TAG < layer_count || p-GFX_VIDEO_EFFECT_TAG < video_effects.outputs;
}
void linux_video_preview_drawn(void) { ++video_effects.previews; }
bool linux_upload_video_effects(void) {
    if (!video_effects.changed || !video_layer_effects()) return true;
    if (!graphics_set_video_effects(video_effects.items,video_effects.count,video_effects.input,
                                    video_effects.words,video_effects.outputs)) return false;
    video_effects.changed = false;
    return true;
}
void linux_video_effect_counts(unsigned *glass,unsigned *previews) {
    *glass = video_effects.glass;
    *previews = video_effects.previews;
}
struct DamageRegions linux_dma_frame_regions(void) {
    struct DamageRegions regions = dma_layer_areas;
    if (status_video_backdrop)
        graphics_add_region(&regions,(struct Region){0,0,(unsigned)width,desktop_bar_height});
    return regions;
}
bool linux_refresh_dma_layer(unsigned pixels) {
    if (dirty || !linux_layer_dma() || dma_needs_pixels || layer_count != pixels) return false;
    /* WebView 與影片使用各自的幀號投影可見區域，不必重掃未修改的桌面索引。 */
    if (!wallpaper_video_owns_dma() || wallpaper_video_frame()) {
        dma_frame_pending = true;
        return true;
    }
    struct DamageRegions regions = linux_dma_frame_regions();
    for (unsigned i=0; i<regions.count; ++i)
        retain_canvas_damage(regions.areas[i]);
    return true;
}
const uint32_t *linux_layer_info(unsigned *n, unsigned *rgba, uint64_t *revision) {
    *n = layer_count;
    *rgba = layer_rgba;
    *revision = layer ? (layer_fixed_revision ? layer_fixed_revision : layer_revision) : 0;
    return linux_layer_dma() ? NULL : layer;
}
void linux_image_keep_revision(const uint32_t *pixels,uint64_t *revision) {
    if (!pixels || pixels != layer) return;
    if (!*revision) *revision = layer_revision;
    layer_fixed_revision = *revision;
}
struct LayerUpdate linux_layer_update(void) {
    return layer_refresh_pending ? layer_update : (struct LayerUpdate){0};
}
static void refresh_layer(const uint32_t *pixels,unsigned first,unsigned length) {
    if (!length || first >= layer_count || length > layer_count-first) {
        layer_update = (struct LayerUpdate){0};
    } else if (!layer_refresh_pending) {
        layer_update = (struct LayerUpdate){.base_revision=layer_fixed_revision ? layer_fixed_revision : layer_revision,
                                            .first=first,.end=first+length};
    } else if (layer_update.end) {
        /* 同次提交前又收到畫格，須涵蓋兩次寫入，不能只採用最後的分區。 */
        layer_update.projected = false;
        layer_update.patch_count = 0;
        layer_update.patches = NULL;
        if (first < layer_update.first) layer_update.first = first;
        if (first+length > layer_update.end) layer_update.end = first+length;
    }
    layer = pixels;
    /* WebView 的差分畫格可以直接寫回原緩衝區。 */
    layer_fixed_revision = 0;
    ++layer_revision;
    layer_refresh_pending = true;
}
bool linux_refresh_image_layer_range(const uint32_t *previous, const uint32_t *pixels, unsigned count,
                                     unsigned first, unsigned length) {
    if (dirty || !previous || !pixels || layer != previous || layer_count != count || layer_blended)
        return false;
    refresh_layer(pixels,first,length);
    return true;
}
bool linux_refresh_image_patches(const uint32_t *previous,const uint32_t *pixels,unsigned count,
                                 unsigned first,unsigned length,const struct LayerPatch *patches,unsigned n) {
    /* 尚未提交的分區也要保留。任一幀缺少清單或超過容量就使用聯集範圍。 */
    unsigned prior=layer_refresh_pending ? layer_update.patch_count : 0;
    bool complete=!layer_refresh_pending || prior;
    if (!linux_refresh_image_layer_range(previous,pixels,count,first,length)) return false;
    if (complete && layer_update.end && n && n<=GFX_LAYER_PATCH_LIMIT-prior && patches) {
        memcpy(layer_patches+prior,patches,n*sizeof *patches);
        layer_update.patches=layer_patches;
        layer_update.patch_count=prior+n;
    }
    return true;
}
bool linux_refresh_image_layer(const uint32_t *previous, const uint32_t *pixels, unsigned count) {
    return linux_refresh_image_layer_range(previous,pixels,count,0,0);
}
void linux_track_wallpaper_samples(const uint32_t *pixels) {
    if (!pixels || layer != pixels || layer_blended || layer_count > MEDIA_WIDTH*MEDIA_HEIGHT ||
        wallpaper_samples.pixels == pixels) return;
    memset(wallpaper_samples.used,0,((layer_count+63)/64)*sizeof *wallpaper_samples.used);
    wallpaper_samples.pixels = pixels;
}
bool linux_refresh_wallpaper_frame(const uint32_t *previous,const uint32_t *incoming,
                                   unsigned count,unsigned first,unsigned length,bool patch) {
    if (dirty || !previous || !incoming || layer != previous || wallpaper_samples.pixels != previous ||
        layer_count != count || !length || first >= count || length > count-first) return false;
    /* 前景已混色的底圖取樣保持相同時，沿用前景，未混色的圖層索引由顯示卡重取樣。 */
    unsigned end = first+length;
    for (unsigned block=first/64; block<=(end-1)/64; ++block) {
        uint64_t used = wallpaper_samples.used[block];
        while (used) {
            unsigned index = block*64+(unsigned)__builtin_ctzll(used);
            if (index >= end) break;
            if (index >= first && previous[index] != incoming[index-first]) return false;
            used &= used-1;
        }
    }
    wallpaper_samples.pixels = patch ? previous : incoming;
    refresh_layer(wallpaper_samples.pixels,first,length);
    return true;
}
void linux_image_detach(const uint32_t *pixels) {
    if (!pixels || layer != pixels) return;
    layer = NULL;
    layer_count = 0;
    layer_update = (struct LayerUpdate){0};
    dirty = true;
}
static uint32_t image_rgb(uint32_t pixel, bool rgba) {
    if (rgba) return ((pixel & 255) << 16) | (pixel & 0xff00) | ((pixel >> 16) & 255);
    return pixel & 0xffffff;
}
static inline uint32_t resolve_layer_color(uint32_t p, bool blending) {
    if (p-GFX_VIDEO_EFFECT_TAG < video_effects.outputs && video_layer_effects()) {
        dma_needs_pixels = true;
        return 0;
    }
    unsigned i=p&0xffffff;
    if (p >> 24 == 254 && i < layer_count) {
        if (linux_layer_dma()) {
            dma_needs_pixels = true;
            return 0;
        }
        /* 原生半透明像素會保存混色後的 RGB，下次更新圖層時必須重算。 */
        if (blending) {
            layer_blended = true;
            if (layer == wallpaper_samples.pixels)
                wallpaper_samples.used[i/64] |= UINT64_C(1) << (i%64);
        }
        return image_rgb(layer[i], layer_rgba);
    }
    return p&0xffffff;
}
static uint32_t surface_color(uint32_t p) { return resolve_layer_color(p, false); }
static uint32_t status_under(unsigned x, unsigned y) {
    const unsigned stride=display->stride;
    unsigned base=(desktop_bar_height+y/4)*stride;
    uint32_t a=surface_color(display->pixels[base+(x>5?x-5:0)]);
    uint32_t b=surface_color(display->pixels[base+((int)x+5<width?x+5:(unsigned)width-1)]);
    /* 每個色頻獨立取兩個取樣的整數平均值。 */
    return (a & b) + (((a ^ b) & 0xfefefe) >> 1);
}
static uint32_t status_over(uint32_t p, uint32_t background) {
    unsigned inv=255-(p>>24),rgb=0;
    for(unsigned c=0;c<24;c+=8){
        unsigned under=(background>>c)&255;
        unsigned v=((p>>c)&255)+(under*inv+127)/255;
        rgb|=(v>255?255:v)<<c;
    }
    return rgb;
}
uint32_t linux_resolve_pixel(unsigned x,unsigned y,uint32_t p){
    if(y>=desktop_bar_height)return surface_color(p);
    if ((p>>24)==255) return p&0xffffffu;
    return status_over(p, status_under(x,y));
}
void linux_edge_colors(const struct EdgePixel *edge, uint32_t rgb[4]) {
    if (edge->y < desktop_bar_height) {
        const uint32_t *samples = edge->quad;
        if (((samples[0] & samples[1] & samples[2] & samples[3]) >> 24) == 255) {
            for (unsigned q = 0; q < 4; ++q) rgb[q] = samples[q] & 0xffffffu;
            return;
        }
        uint32_t under = status_under(edge->x, edge->y);
        for (unsigned q = 0; q < 4; ++q) rgb[q] = status_over(edge->quad[q], under);
    } else {
        for (unsigned q = 0; q < 4; ++q) rgb[q] = surface_color(edge->quad[q]);
    }
}
uint32_t linux_display_pixel(unsigned x,unsigned y){
    return linux_resolve_pixel(x,y,display->pixels[(size_t)y*display->stride+x]);
}
static struct EdgePixel *edges;
static unsigned edge_count,edge_capacity;
/* 僅有部分取樣覆蓋的像素需要保留四象限色彩。以小方塊重用每幀的索引。 */
enum { EDGE_TILE = 8, EDGE_COLUMNS = (MAX_W+EDGE_TILE-1)/EDGE_TILE,
       EDGE_ROWS = (MAX_H+EDGE_TILE-1)/EDGE_TILE };
typedef struct { uint32_t slot[EDGE_TILE*EDGE_TILE]; } EdgeTile;
struct EdgeTileSpan { uint16_t first, end; };
static uint16_t *tile_index;
static bool average_coverage;
bool linux_coverage_uses_average(void) { return average_coverage; }
static unsigned tile_columns, tile_slots;
static struct EdgeTileSpan edge_tile_spans[EDGE_ROWS];
static EdgeTile *edge_tiles;
static unsigned tile_count, tile_capacity;
_Static_assert(EDGE_ROWS*EDGE_COLUMNS <= UINT16_MAX, "tile index range");
static uint32_t *edge_slot(unsigned x, unsigned y, bool create) {
    if (!tile_index) return NULL;
    unsigned col = x / EDGE_TILE, row = y / EDGE_TILE;
    uint16_t *id = &tile_index[row * tile_columns + col];
    if (!*id) {
        if (!create) return NULL;
        if (tile_count == tile_capacity) {
            unsigned next = tile_capacity ? tile_capacity*2 : 16;
            if (next > tile_slots) next = tile_slots;
            EdgeTile *larger = realloc(edge_tiles, (size_t)next * sizeof *larger);
            if (!larger) return NULL;
            edge_tiles = larger;
            tile_capacity = next;
        }
        memset(&edge_tiles[tile_count], 0, sizeof *edge_tiles);
        *id = (uint16_t)++tile_count;
        struct EdgeTileSpan *span = &edge_tile_spans[row];
        if (!span->end || col < span->first) span->first = col;
        if (col >= span->end) span->end = col + 1;
    }
    return &edge_tiles[*id-1].slot[(y%EDGE_TILE)*EDGE_TILE + x%EDGE_TILE];
}
const struct EdgePixel *linux_edges(unsigned *count){ *count=edge_count;return edges; }
static unsigned edge_row(int y){return (unsigned)y+(drawing_bar?0:desktop_bar_height);}
static void forget_edges(int x, int y, int right, int bottom) {
    if (!edge_count || right <= x || bottom <= y) return;
    int top = (int)edge_row(y), end = (int)edge_row(bottom);
    int first_col = x / EDGE_TILE, end_col = (right + EDGE_TILE - 1) / EDGE_TILE;
    /* 大部分畫格只在窗框和圖示留下反鋸齒資料，略過這些區域之外的圖塊。 */
    while (top < end) {
        int tile_row = top / EDGE_TILE, y_offset = top % EDGE_TILE;
        int rows = clamp(EDGE_TILE - y_offset, 1, end - top);
        struct EdgeTileSpan span = edge_tile_spans[tile_row];
        int left_col = first_col > span.first ? first_col : span.first;
        int stop_col = end_col < span.end ? end_col : span.end;
        const uint16_t *index = tile_index + tile_row * tile_columns;
        for (int col = left_col; col < stop_col; ++col) {
            unsigned id = index[col];
            if (!id) continue;
            int left = col * EDGE_TILE;
            int x_offset = left < x ? x - left : 0;
            int cols = clamp(right - left, 0, EDGE_TILE) - x_offset;
            uint32_t *slot = edge_tiles[id - 1].slot + y_offset * EDGE_TILE + x_offset;
            if (cols == EDGE_TILE)
                memset(slot, 0, (size_t)rows * EDGE_TILE * sizeof *slot);
            else
                for (int row = 0; row < rows; ++row)
                    memset(slot + row * EDGE_TILE, 0, (size_t)cols * sizeof *slot);
        }
        top += rows;
    }
}
static void begin_edges(void){
    if (tile_count) {
        memset(tile_index, 0, tile_slots * sizeof *tile_index);
        memset(edge_tile_spans, 0, sizeof edge_tile_spans);
    }
    tile_count = edge_count = 0;
}
bool linux_edge_visible(unsigned i){
    struct EdgePixel *e=&edges[i];
    if(cursor_on_surface && pointer_pixel(e->x,e->y,false))return false;
    uint32_t *slot=edge_slot(e->x,e->y,false);
    return slot && *slot==i+1 &&
           display->pixels[(size_t)e->y*display->stride+e->x]==e->expected;
}
static inline const struct EdgePixel *visible_edge_at_slot(uint32_t id, unsigned x, unsigned y) {
    if (!id || (cursor_on_surface && pointer_pixel(x,y,false))) return NULL;
    const struct EdgePixel *edge = &edges[id - 1];
    return display->pixels[(size_t)y * display->stride + x] == edge->expected ? edge : NULL;
}
const struct EdgePixel *linux_edge_at(unsigned x, unsigned y) {
    const uint32_t *slot = edge_slot(x, y, false);
    return slot ? visible_edge_at_slot(*slot,x,y) : NULL;
}
bool linux_visit_edge_rect(unsigned x, unsigned y, unsigned right, unsigned bottom,
                           EdgeVisitor visit, void *context) {
    if (!edge_count || !tile_index) return true;
    if (right > display->width) right = display->width;
    if (bottom > display->height) bottom = display->height;
    if (x >= right || y >= bottom) return true;
    unsigned first_col = x / EDGE_TILE, end_col = (right + EDGE_TILE - 1) / EDGE_TILE;
    while (y < bottom) {
        unsigned tile_row = y / EDGE_TILE, end_y = (tile_row + 1) * EDGE_TILE;
        if (end_y > bottom) end_y = bottom;
        struct EdgeTileSpan span = edge_tile_spans[tile_row];
        unsigned first = first_col > span.first ? first_col : span.first;
        unsigned end = end_col < span.end ? end_col : span.end;
        if (first >= end) { y = end_y; continue; }
        const uint16_t *index = tile_index + (size_t)tile_row * tile_columns;
        for (; y < end_y; ++y) {
            unsigned row = (y % EDGE_TILE) * EDGE_TILE;
            for (unsigned col = first; col < end; ++col) {
                unsigned id = index[col];
                if (!id) continue;
                unsigned left = col * EDGE_TILE, stop = left + EDGE_TILE;
                if (stop > right) stop = right;
                const uint32_t *slots = edge_tiles[id - 1].slot + row;
                for (unsigned px = x > left ? x : left; px < stop; ++px) {
                    const struct EdgePixel *edge = visible_edge_at_slot(slots[px-left],px,y);
                    if (edge && !visit(edge,context)) return false;
                }
            }
        }
    }
    return true;
}
struct ImageClip { int left, top, right, bottom; };
/* 優先扣除較大的遮擋區，限制單次縮放的分段數，避免零碎區域過多。 */
enum { IMAGE_COVERS = 4, IMAGE_CLIPS = 16 };
static struct ImageClip image_covers[IMAGE_COVERS];
static unsigned image_cover_count;

static uint64_t image_area(struct ImageClip r) {
    return (uint64_t)((int64_t)r.right-r.left) * (uint64_t)((int64_t)r.bottom-r.top);
}

void linux_image_add_occlusion(int left, int top, int right, int bottom) {
    if (left >= right || top >= bottom) return;
    struct ImageClip next = {left,top,right,bottom};
    unsigned pos = 0;
    for (unsigned i=0;i<image_cover_count;i++) {
        struct ImageClip old = image_covers[i];
        if (left >= old.left && top >= old.top && right <= old.right && bottom <= old.bottom) return;
        if (image_area(old) >= image_area(next)) ++pos;
    }
    if (pos == IMAGE_COVERS) return;
    if (image_cover_count < IMAGE_COVERS) ++image_cover_count;
    for (unsigned i=image_cover_count-1;i>pos;i--) image_covers[i]=image_covers[i-1];
    image_covers[pos]=next;
}

void linux_image_occlusion(int left, int top, int right, int bottom) {
    image_cover_count=0;
    linux_image_add_occlusion(left,top,right,bottom);
}

static unsigned subtract_image_cover(struct ImageClip bounds, struct ImageClip mask,
                                     struct ImageClip visible[4]) {
    struct ImageClip cover = {
        clamp(mask.left, bounds.left, bounds.right),
        clamp(mask.top, bounds.top, bounds.bottom),
        clamp(mask.right, bounds.left, bounds.right),
        clamp(mask.bottom, bounds.top, bounds.bottom),
    };
    if (cover.left >= cover.right || cover.top >= cover.bottom) {
        visible[0] = bounds;
        return 1;
    }
    unsigned count = 0;
    if (bounds.top < cover.top)
        visible[count++] = (struct ImageClip){bounds.left, bounds.top, bounds.right, cover.top};
    if (bounds.left < cover.left)
        visible[count++] = (struct ImageClip){bounds.left, cover.top, cover.left, cover.bottom};
    if (cover.right < bounds.right)
        visible[count++] = (struct ImageClip){cover.right, cover.top, bounds.right, cover.bottom};
    if (cover.bottom < bounds.bottom)
        visible[count++] = (struct ImageClip){bounds.left, cover.bottom, bounds.right, bounds.bottom};
    return count;
}
static unsigned visible_image_clips(struct ImageClip bounds, struct ImageClip visible[IMAGE_CLIPS]) {
    if (bounds.left >= bounds.right || bounds.top >= bounds.bottom) return 0;
    if (!image_cover_count) {
        visible[0]=bounds;
        return 1;
    }
    unsigned count=subtract_image_cover(bounds,image_covers[0],visible);
    for (unsigned i=1;i<image_cover_count && count;i++) {
        struct ImageClip next[IMAGE_CLIPS+3];
        unsigned used=0;
        for (unsigned j=0;j<count;j++) {
            used+=subtract_image_cover(visible[j],image_covers[i],next+used);
            // 保留前一輪的完整區域，超過上限只多畫被遮住的像素。
            if (used>IMAGE_CLIPS) return count;
        }
        for (unsigned j=0;j<used;j++) visible[j]=next[j];
        count=used;
    }
    return count;
}
static bool try_scale_bitmap(const uint32_t *source,unsigned sw,unsigned sh,
                             int x,int y,int w,int h,struct ImageClip clip) {
    unsigned span=(unsigned)(clip.right-clip.left), lines=(unsigned)(clip.bottom-clip.top);
    if (span < 32 || lines < 2 || !linux_host_fullscreen_supported()) return false;
    struct GraphicsImageScale scale = {
        .rows=image_samples(clip.top-y,sh,(unsigned)h),
        .width=span,.height=lines,.stride=(unsigned)width,.source_width=sw,.source_height=sh,
    };
    uint32_t columns[MAX_W];
    struct ImageSamples cols = image_samples(clip.left-x,sw,(unsigned)w);
    for (unsigned col=0; col<span; ++col) columns[col] = next_image_sample(&cols);
    return graphics_try_scale_bitmap(canvas+(size_t)clip.top*width+clip.left,columns,&scale,source);
}
static __attribute__((noinline)) void blit_rgb_rows(int x, int y, int w, int h, const uint32_t *src, unsigned sw,
                          unsigned sh, struct ImageClip clip) {
    int left = clip.left, top = clip.top, right = clip.right, bottom = clip.bottom;
    forget_edges(left, top, right, bottom);

    typedef uint32_t FourPixels __attribute__((vector_size(16)));
    const FourPixels rgb = {0xffffffu, 0xffffffu, 0xffffffu, 0xffffffu};
    static const FourPixels shifted[4] = {
        {0}, {0, ~0u, ~0u, ~0u}, {0, 0, ~0u, ~0u}, {0, 0, 0, ~0u}
    };
    unsigned columns[MAX_W];
    unsigned n = (unsigned)(right - left);
    unsigned group_start = 0, group_end = 0;
    int step = sw > (unsigned)w ? 1 : -1;
    /* 各片仍按原本的視窗位置取樣。首點之後以整數餘數推進，避免逐點除法。 */
    struct ImageSamples rows = image_samples(top - y, sh, (unsigned)h);
    if (sw != (unsigned)w) {
        struct ImageSamples samples = image_samples(left - x, sw, (unsigned)w);
        for (unsigned i = 0; i < n; ++i) columns[i] = next_image_sample(&samples);
    }
    /* 大幅縮小時直接依索引取樣，讓純量迴圈保有獨立且連續的排程。 */
    if ((uint64_t)sw * 3 > (uint64_t)(unsigned)w * 4 && sh >= (unsigned)h) {
        for (int yy = top; yy < bottom; ++yy) {
            const uint32_t *row = src + (size_t)next_image_sample(&rows) * sw;
            uint32_t *out = canvas + (size_t)yy * width + left;
            for (int i = 0; i < right - left; ++i) out[i] = row[columns[i]] & 0xffffff;
        }
        return;
    }
    if (sw != (unsigned)w) {
        /* 寬比為 2/3 至 4/3 時，每四個取樣中至多一次跳過或重複。
           兩側各保留至少四個可見像素，讓未對齊的四像素讀取位於同一來源列。 */
        if (n >= 12 && (uint64_t)sw * 3 >= (uint64_t)(unsigned)w * 2 &&
                (uint64_t)sw * 3 <= (uint64_t)(unsigned)w * 4) {
            group_start = 4;
            group_end = (n - 4) & ~3u;
            for (unsigned i = group_start; i < group_end; i += 4) {
                unsigned cut = 1;
                while (cut < 4 && columns[i + cut] == columns[i] + cut) ++cut;
                columns[i + 1] = cut;
            }
        }
    }
    unsigned previous = ~0u;
    for (int yy = top; yy < bottom; ++yy) {
        unsigned sy = next_image_sample(&rows);
        uint32_t *out = canvas + (size_t)yy * width + left;
        if (sy == previous) {
            memcpy(out, out - width, n * sizeof *out);
            continue;
        }
        previous = sy;
        const uint32_t *row = src + (size_t)sy * sw;
        if (sw == (unsigned)w) {
            row += left - x;
            for (unsigned i = 0; i < n; ++i) out[i] = row[i] & 0xffffffu;
            continue;
        }
        unsigned i = 0;
        for (; i < group_start; ++i) out[i] = row[columns[i]] & 0xffffffu;
        for (; i < group_end; i += 4) {
            const uint32_t *p = row + columns[i];
            unsigned cut = columns[i + 1];
            FourPixels pixels;
            __builtin_memcpy(&pixels, p, sizeof pixels);
            if (cut < 4) {
                FourPixels alternate;
                __builtin_memcpy(&alternate, p + step, sizeof alternate);
                pixels = (pixels & ~shifted[cut]) | (alternate & shifted[cut]);
            }
            pixels &= rgb;
            __builtin_memcpy(out + i, &pixels, sizeof pixels);
        }
        for (; i < n; ++i) out[i] = row[columns[i]] & 0xffffffu;
    }
}
/* 水平二倍縮放不需要索引表。放大時若裁切自同一對的後半開始，先補單點再成對輸出。 */
static __attribute__((noinline)) void blit_rgb_pairs(int x, int y, bool half, int h, const uint32_t *src,
                                                     unsigned sw, unsigned sh, struct ImageClip clip) {
    int left = clip.left, top = clip.top, bottom = clip.bottom;
    unsigned n = (unsigned)(clip.right - left);
    forget_edges(left, top, clip.right, bottom);
    struct ImageSamples rows = image_samples(top - y, sh, (unsigned)h);
    unsigned origin = (unsigned)(left - x);
    unsigned previous = ~0u;
    for (int yy = top; yy < bottom; ++yy) {
        unsigned sy = next_image_sample(&rows);
        uint32_t *out = canvas + (size_t)yy * width + left;
        if (sy == previous) {
            memcpy(out, out - width, n * sizeof *out);
            continue;
        }
        previous = sy;
        const uint32_t *row = src + (size_t)sy * sw;
        if (half) {
            row += origin * 2;
            for (unsigned i = 0; i < n; ++i) out[i] = row[2*i] & 0xffffffu;
        } else {
            row += origin / 2;
            unsigned i = origin & 1;
            if (i) out[0] = *row++ & 0xffffffu;
            for (; i+1 < n; i += 2) out[i] = out[i+1] = *row++ & 0xffffffu;
            if (i < n) out[i] = *row & 0xffffffu;
        }
    }
}

static void blit_rgb_clip(int x,int y,int w,int h,const uint32_t *src,unsigned sw,
                          unsigned sh,struct ImageClip clip) {
    if (try_scale_bitmap(src,sw,sh,x,y,w,h,clip)) {
        forget_edges(clip.left,clip.top,clip.right,clip.bottom);
        return;
    }
    bool half = (uint64_t)(unsigned)w * 2 == sw;
    if (half || (uint64_t)sw * 2 == (unsigned)w)
        blit_rgb_pairs(x,y,half,h,src,sw,sh,clip);
    else
        blit_rgb_rows(x,y,w,h,src,sw,sh,clip);
}
static struct ImageClip rgb_bounds(int x, int y, int w, int h) {
    return (struct ImageClip){clamp(clamp(x, cx, cx + cw), 0, width),
                              clamp(clamp(y, cy, cy + ch), 0, height),
                              clamp(clamp(x + w, cx, cx + cw), 0, width),
                              clamp(clamp(y + h, cy, cy + ch), 0, height)};
}
void linux_blit_rgb(int x, int y, int w, int h, const uint32_t *src, unsigned sw, unsigned sh) {
    if (w <= 0 || h <= 0 || !sw || !sh) return;
    x += tx;
    y += ty;
    struct ImageClip visible[IMAGE_CLIPS];
    unsigned count = visible_image_clips(rgb_bounds(x, y, w, h), visible);
    for (unsigned i = 0; i < count; ++i)
        blit_rgb_clip(x, y, w, h, src, sw, sh, visible[i]);
}
static struct {
    int x, y, w, h;
    unsigned sw, sh;
    struct ImageClip clip;
} browser_frame;
static struct {
    uint32_t *pixels;
    size_t capacity;
} browser_layer;

static void release_browser_layer(void) {
    if (!browser_layer.pixels) return;
    if (layer == browser_layer.pixels) {
        linux_image_detach(browser_layer.pixels);
        browser_frame.w = 0;
    }
    free(browser_layer.pixels);
    browser_layer.pixels = NULL;
    browser_layer.capacity = 0;
}

static struct {
    int x, y, w, h;
    struct ImageClip clip;
    LinuxRegionPaint paint;
} opaque_region;

void linux_retain_opaque_region(int x,int y,int w,int h,LinuxRegionPaint paint) {
    uint32_t *surface = desktop_bar_height ? desktop_pixels : display->pixels;
    if (canvas != surface || w <= 0 || h <= 0) return;
    x += tx;
    y += ty;
    struct ImageClip clip = rgb_bounds(x,y,w,h);
    if (clip.left >= clip.right || clip.top >= clip.bottom) return;
    opaque_region.x = x;
    opaque_region.y = y;
    opaque_region.w = w;
    opaque_region.h = h;
    opaque_region.clip = clip;
    opaque_region.paint = paint;
}
static void draw_browser_frame(int w, int h, const uint32_t *pixels, unsigned sw, unsigned sh,
                               bool use_layer) {
    if (!pixels || w <= 0 || h <= 0 || !sw || !sh) return;
    bool foreground = canvas == desktop_pixels && window_focus() == WIN_BROWSER;
    bool scaled = (unsigned)w != sw || (unsigned)h != sh;
    uint64_t count = (uint64_t)sw * sh;
    if (foreground && scaled && !layer && use_layer &&
        count <= GFX_LAYER_INDEX_COUNT && count <= (uint64_t)display->width * display->height) {
        if (count > browser_layer.capacity) {
            uint32_t *copy = realloc(browser_layer.pixels,(size_t)count*sizeof *copy);
            if (copy) {
                browser_layer.pixels = copy;
                browser_layer.capacity = count;
            }
        }
        if (count <= browser_layer.capacity) {
            /* 接收端可能改寫或換掉畫格。桌面持有自己的來源，離開接收鎖後也可安全合成。 */
            memcpy(browser_layer.pixels,pixels,(size_t)count*sizeof *pixels);
            linux_image_blit_scaled(0,0,w,h,browser_layer.pixels,sw,sh);
        } else linux_blit_rgb(0,0,w,h,pixels,sw,sh);
    } else linux_blit_rgb(0,0,w,h,pixels,sw,sh);
    if (foreground) {
        browser_frame.x = tx;
        browser_frame.y = ty;
        browser_frame.w = w;
        browser_frame.h = h;
        browser_frame.sw = sw;
        browser_frame.sh = sh;
        browser_frame.clip = rgb_bounds(tx, ty, w, h);
    }
}
void linux_draw_browser_frame(int w, int h, const uint32_t *pixels, unsigned sw, unsigned sh) {
    /* 共用記憶體的 GPU 可在拖曳改變尺寸時取樣。固定尺寸的差分更新走原有小區塊路徑。 */
    bool use_layer = window_resizing(WIN_BROWSER) && graphics_device_kind() == GFX_DEVICE_INTEGRATED;
    draw_browser_frame(w,h,pixels,sw,sh,use_layer);
}
void linux_protect_retained_regions(void) {
    browser_frame.w = 0;
    opaque_region.paint = NULL;
}
static bool overlaps_retained(struct ImageClip clip,int x,int y,int w,int h) {
    return x < clip.right && x+w > clip.left && y < clip.bottom && y+h > clip.top;
}
void linux_protect_retained_rect(int x,int y,int w,int h) {
    if (browser_frame.w && overlaps_retained(browser_frame.clip,x,y,w,h)) browser_frame.w = 0;
    if (opaque_region.paint && overlaps_retained(opaque_region.clip,x,y,w,h)) opaque_region.paint = NULL;
}
/* floor(桌面座標 × 來源寬 / 桌面寬) 落在變更區間時，才要重取樣。 */
static int image_boundary(unsigned source, unsigned span, unsigned samples) {
    return (int)(((uint64_t)source * span + samples - 1) / samples);
}
bool linux_refresh_browser_frame(const uint32_t *pixels, unsigned sw, unsigned sh,
                                 const struct DamageRegions *changed) {
    if (dirty || !browser_frame.w || browser_frame.sw != sw || browser_frame.sh != sh ||
        changed->count > GFX_DAMAGE_MAX_REGIONS)
        return false;
    struct DamageRegions updates = *changed;
    bool indexed = layer && layer == browser_layer.pixels;
    bool can_project = !layer_refresh_pending || layer_update.projected;
    struct LayerPatch patches[GFX_DAMAGE_MAX_REGIONS];
    unsigned first = sw * sh, end = 0;
    for (unsigned i = 0; i < updates.count; ++i) {
        struct Region part = updates.areas[i];
        if (!part.w || !part.h || part.x >= sw || part.y >= sh ||
            part.w > sw - part.x || part.h > sh - part.y) return false;
        unsigned start_index = part.y * sw + part.x;
        unsigned end_index = (part.y + part.h - 1) * sw + part.x + part.w;
        patches[i]=(struct LayerPatch){start_index,part.w,sw,part.h};
        if (start_index < first) first = start_index;
        if (end_index > end) end = end_index;
    }
    if (indexed && end > first &&
        !linux_refresh_image_patches(browser_layer.pixels,browser_layer.pixels,sw*sh,first,end-first,patches,updates.count))
        return false;
    if (!indexed && updates.count > 1) {
        struct Region bounds = updates.areas[0];
        unsigned area = bounds.w * bounds.h;
        for (unsigned i = 1; i < updates.count; ++i) {
            struct Region part = updates.areas[i];
            bounds = graphics_bounds(bounds, part);
            area += part.w * part.h;
        }
        /* 密集更新共用橫向取樣表，避免為相近的區塊反覆建立。 */
        if (bounds.w * bounds.h <= area + area / 2)
            updates = (struct DamageRegions){.count = 1, .areas = {bounds}};
    }
    int x = browser_frame.x, y = browser_frame.y, w = browser_frame.w, h = browser_frame.h;
    struct ImageClip clip = browser_frame.clip;
    for (unsigned i = 0; i < updates.count; ++i) {
        struct Region part = updates.areas[i];
        if (indexed) {
            size_t at = (size_t)part.y * sw + part.x;
            for (unsigned row = 0; row < part.h; ++row, at += sw)
                memcpy(browser_layer.pixels+at,pixels+at,part.w*sizeof *pixels);
        }
        int left = x + image_boundary(part.x, w, sw);
        int top = y + image_boundary(part.y, h, sh);
        int right = x + image_boundary(part.x + part.w, w, sw);
        int bottom = y + image_boundary(part.y + part.h, h, sh);
        struct ImageClip visible = {clamp(left, clip.left, clip.right), clamp(top, clip.top, clip.bottom),
                                    clamp(right, clip.left, clip.right), clamp(bottom, clip.top, clip.bottom)};
        if (visible.left >= visible.right || visible.top >= visible.bottom)
            continue;
        if (!indexed) blit_rgb_clip(x, y, w, h, pixels, sw, sh, visible);
        struct Region area = {visible.left, visible.top + desktop_bar_height,
                              visible.right - visible.left, visible.bottom - visible.top};
        if (indexed) graphics_add_region(&retained_damage, area);
        else retain_canvas_damage(area);
    }
    if (indexed && end > first) layer_update.projected = can_project;
    return true;
}
static bool retain_image(const uint32_t *pixels, uint64_t count, bool rgba) {
    /* 合成器每幀只接受一個影像來源，資料量也不能超過桌面畫布。 */
    if (count > GFX_LAYER_INDEX_COUNT || count > (uint64_t)display->width*display->height ||
        (layer && (layer != pixels || layer_count != count || layer_rgba != (unsigned)rgba)))
        return false;
    layer = pixels;
    layer_count = (unsigned)count;
    layer_rgba = rgba;
    layer_update = (struct LayerUpdate){0};
    layer_fixed_revision = 0;
    ++layer_revision;
    return true;
}
static void image_blit_region(int x,int y,int w,int h,const uint32_t *pixels,uint64_t pixels_count,
                              unsigned first,unsigned stride,bool rgba,bool retain) {
    if (w <= 0 || h <= 0 || !pixels || (unsigned)w > stride) return;
    x += tx;
    y += ty;
    struct ImageClip visible[IMAGE_CLIPS];
    unsigned count = visible_image_clips(rgb_bounds(x,y,w,h),visible);
    if (!count) return;
    bool indexed = retain && retain_image(pixels,pixels_count,rgba);
    for (unsigned i = 0; i < count; ++i) {
        struct ImageClip clip = visible[i];
        forget_edges(clip.left, clip.top, clip.right, clip.bottom);
        for (int yy = clip.top; yy < clip.bottom; ++yy) {
            size_t start = first + (size_t)(yy-y)*stride + (unsigned)(clip.left-x);
            uint32_t *out = canvas + (size_t)yy * width + clip.left;
            unsigned span = (unsigned)(clip.right-clip.left);
            if (indexed) {
                uint32_t index = GFX_LAYER_TAG + (uint32_t)start;
                for (unsigned col = 0; col < span; ++col) out[col] = index++;
            } else if (rgba) {
                const uint32_t *in = pixels + start;
                for (unsigned col = 0; col < span; ++col) out[col] = image_rgb(in[col],true);
            } else {
                const uint32_t *in = pixels + start;
                for (unsigned col = 0; col < span; ++col) out[col] = in[col] & 0xffffffu;
            }
        }
    }
}
void linux_image_blit(int x,int y,int w,int h,const uint32_t *pixels,unsigned stride,bool rgba,bool retain) {
    image_blit_region(x,y,w,h,pixels,(uint64_t)h*stride,0,stride,rgba,retain);
}
void linux_image_blit_region(int x,int y,int w,int h,const uint32_t *pixels,
                             unsigned count,unsigned first,unsigned stride,bool retain) {
    if (w <= 0 || h <= 0 || first+(uint64_t)(h-1)*stride+(unsigned)w > count) return;
    image_blit_region(x,y,w,h,pixels,count,first,stride,false,retain);
}
static bool image_blit_scaled(int x,int y,int w,int h,const uint32_t *pixels,unsigned sw,unsigned sh) {
    if (w <= 0 || h <= 0 || !sw || !sh || !pixels) return false;
    bool dma = pixels == &dma_layer_key;
    if (!dma && (unsigned)w == sw && (unsigned)h == sh) {
        linux_image_blit(x,y,w,h,pixels,sw,false,true);
        return true;
    }
    x += tx;
    y += ty;
    struct ImageClip clips[IMAGE_CLIPS];
    unsigned count = visible_image_clips(rgb_bounds(x,y,w,h),clips);
    if (!count) return true;
    if (dma && layer && !linux_layer_dma()) {
        if ((uint64_t)sw*sh > GFX_LAYER_INDEX_COUNT ||
            (uint64_t)sw*sh > (uint64_t)display->width*display->height) return false;
        /* 系統仍可保留一個可取樣圖層。先解析已畫好的底圖索引，再交給 WebView。 */
        for (size_t i = 0, n = (size_t)width*height; i < n; ++i) {
            uint32_t p = canvas[i];
            if (p >> 24 == 254 && (p&0xffffffu) < layer_count) canvas[i] = surface_color(p);
        }
        layer = NULL;
    }
    if (!retain_image(pixels,(uint64_t)sw*sh,false)) {
        if (dma) return false;
        for (unsigned i = 0; i < count; ++i)
            blit_rgb_clip(x,y,w,h,pixels,sw,sh,clips[i]);
        return true;
    }
    for (unsigned part = 0; part < count; ++part) {
        struct ImageClip r = clips[part];
        if (dma) {
            struct Region area = {r.left,r.top+desktop_bar_height,r.right-r.left,r.bottom-r.top};
            graphics_add_region(&dma_layer_areas,area);
        }
        forget_edges(r.left,r.top,r.right,r.bottom);
        unsigned columns[MAX_W], span = (unsigned)(r.right-r.left);
        struct ImageSamples cols = image_samples(r.left-x,sw,(unsigned)w);
        for (unsigned i = 0; i < span; ++i) columns[i] = next_image_sample(&cols);
        struct GraphicsImageScale scale = {
            .rows=image_samples(r.top-y,sh,(unsigned)h), .width=span,
            .height=(unsigned)(r.bottom-r.top), .stride=(unsigned)width,
            .source_width=sw, .source_height=sh,
        };
        uint32_t *out=canvas+(size_t)r.top*width+r.left;
        if (span >= 32 && scale.height >= 2 && linux_host_fullscreen_supported() &&
            graphics_try_scale_bitmap(out,columns,&scale,NULL)) continue;
        graphics_scale_bitmap(out,columns,&scale,NULL);
    }
    return true;
}
void linux_image_blit_clipped(int x,int y,int w,int h,const uint32_t *pixels,unsigned sw,unsigned sh,
                              int left,int top,int width_px,int height_px,bool retain) {
    struct ImageClip bounds = rgb_bounds(tx+left,ty+top,width_px,height_px);
    if (bounds.right <= bounds.left || bounds.bottom <= bounds.top) return;
    int old_x = cx, old_y = cy, old_w = cw, old_h = ch;
    cx = bounds.left; cy = bounds.top;
    cw = bounds.right-cx; ch = bounds.bottom-cy;
    if (retain) linux_image_blit_scaled(x,y,w,h,pixels,sw,sh);
    else linux_blit_rgb(x,y,w,h,pixels,sw,sh);
    cx = old_x; cy = old_y; cw = old_w; ch = old_h;
}
void linux_image_blit_scaled(int x,int y,int w,int h,const uint32_t *pixels,unsigned sw,unsigned sh) {
    (void)image_blit_scaled(x,y,w,h,pixels,sw,sh);
}
bool linux_image_blit_dma(int x,int y,int w,int h,unsigned sw,unsigned sh) {
    return image_blit_scaled(x,y,w,h,&dma_layer_key,sw,sh);
}
#if defined(__aarch64__)
static uint32_t blend_color(uint32_t old, uint32_t fg, unsigned alpha) {
    const uint32_t mask = 0x00ff00ffu;
    unsigned inv = 255-alpha;
    uint32_t ga_fg = ((fg >> 8) & 255) | (drawing_bar ? 0xff0000u : 0);
    uint32_t rb = (old & mask)*inv + (fg & mask)*alpha;
    uint32_t ga = ((old >> 8) & mask)*inv + ga_fg*alpha;
    uint32_t pixel = graphics_blend_channels(rb) | (graphics_blend_channels(ga) << 8);
    return drawing_bar ? pixel : pixel & 0xffffffu;
}
#else
static uint32_t blend_color(uint32_t old,uint32_t fg,unsigned alpha){
    unsigned inv=255-alpha;
    unsigned red=((old>>16&255)*inv+(fg>>16&255)*alpha+127)/255;
    unsigned green=((old>>8&255)*inv+(fg>>8&255)*alpha+127)/255;
    unsigned blue=((old&255)*inv+(fg&255)*alpha+127)/255;
    unsigned coverage=drawing_bar?alpha+((old>>24)*inv+127)/255:0;
    return (coverage<<24)|(red<<16)|(green<<8)|blue;
}
#endif
static bool reserve_video_effect(unsigned words,unsigned outputs,bool new_item) {
    if (words > GFX_VIDEO_EFFECT_WORDS-video_effects.words ||
        outputs > GFX_VIDEO_EFFECT_WORDS-video_effects.outputs ||
        (new_item && video_effects.count >= GFX_VIDEO_EFFECT_MAX)) return false;
    unsigned needed = video_effects.words+words;
    if (needed <= video_effects.capacity) return true;
    unsigned capacity = video_effects.capacity ? video_effects.capacity*2 : 1024;
    if (capacity < needed) capacity = needed;
    if (capacity > GFX_VIDEO_EFFECT_WORDS) capacity = GFX_VIDEO_EFFECT_WORDS;
    uint32_t *input = realloc(video_effects.input,(size_t)capacity*sizeof *input);
    if (!input) return false;
    video_effects.input = input;
    video_effects.capacity = capacity;
    return true;
}
static struct GraphicsVideoEffect *start_video_blend(void) {
    struct GraphicsVideoEffect *op = &video_effects.items[video_effects.count++];
    *op = (struct GraphicsVideoEffect){.kind=GFX_VIDEO_BLEND,
                                       .input=video_effects.words,.output=video_effects.outputs};
    return op;
}
static uint32_t write_video_blend(struct GraphicsVideoEffect *op,uint32_t base,uint32_t rgba) {
    ++op->w;
    video_effects.input[video_effects.words++] = base;
    video_effects.input[video_effects.words++] = rgba;
    video_effects.changed = true;
    return GFX_VIDEO_EFFECT_TAG+video_effects.outputs++;
}
static uint32_t blend_surface(uint32_t base,uint32_t fg,unsigned alpha) {
    if (!alpha) return base;
    if (drawing_bar) return blend_color(base,fg,alpha);
    if (alpha == 255) return fg&0xffffffu;
    if (video_pixel(base) && video_layer_effects()) {
        struct GraphicsVideoEffect *last = video_effects.count ? video_effects.items+video_effects.count-1 : NULL;
        bool append = last && last->kind == GFX_VIDEO_BLEND &&
                      (base-GFX_VIDEO_EFFECT_TAG >= video_effects.outputs ||
                       base-GFX_VIDEO_EFFECT_TAG < last->output);
        if (reserve_video_effect(2,1,!append))
            return write_video_blend(append ? last : start_video_blend(),base,(alpha<<24)|(fg&0xffffffu));
    }
    return blend_color(resolve_layer_color(base,true),fg,alpha);
}
static struct GraphicsVideoBlendSpan video_blend_span(void) {
    struct GraphicsVideoEffect *next = &video_effects.items[video_effects.count];
    return (struct GraphicsVideoBlendSpan){
        .input=video_effects.input+video_effects.words, .next=next,
        .previous=video_effects.count && next[-1].kind == GFX_VIDEO_BLEND ? next-1 : NULL,
        .words=video_effects.words, .outputs=video_effects.outputs,
    };
}
static void finish_video_blend(const struct GraphicsVideoBlendSpan *span) {
    if (span->words != video_effects.words) {
        video_effects.count += span->added;
        video_effects.words = span->words;
        video_effects.outputs = span->outputs;
        video_effects.changed = true;
    }
}
static bool blend_video_row(uint32_t *row,const uint8_t *alpha,uint32_t *slots,unsigned count,uint32_t fg) {
    if (!reserve_video_effect(count*2,count,true)) return false;
    struct GraphicsVideoBlendSpan span = video_blend_span();
    graphics_video_blend_row(&span,row,alpha,slots,count,fg,layer_count);
    finish_video_blend(&span);
    return true;
}
/* 狀態列直接畫到顯示緩衝區，桌面工作畫布使用緊密排列的邏輯列。 */
static unsigned canvas_stride(void) {
    return drawing_bar ? display->stride : (unsigned)width;
}
static bool inside_canvas(int x,int y){
    return x>=0 && y>=0 && x<width && y<height &&
           (cw<=0 || (x>=cx && x<cx+cw && y>=cy && y<cy+ch));
}
void linux_blend(int x,int y,unsigned rgb,uint8_t alpha){
    x+=tx; y+=ty;
    if(!inside_canvas(x,y))return;
    uint32_t *pixel=&canvas[(size_t)y*canvas_stride()+x];
    uint32_t *slot=edge_slot(x,edge_row(y),false);
    if(slot)*slot=0;
    *pixel=blend_surface(*pixel,color(rgb),alpha);
}

#include "../linux/ui/rgba-sprite.inc"

static int backdrop_inset(int y,int h,int radius) {
    int edge = y < h-1-y ? y : h-1-y;
    if (edge >= radius) return 0;
    float dy = radius-edge-0.5f;
    return (int)(radius-sqrtf(radius*radius-dy*dy)+0.5f);
}

static const struct GraphicsGlassInset *backdrop_insets(int radius) {
    static struct GraphicsGlassInset insets[DESKTOP_MAX_WIDTH/2];
    static int cached = -1;
    if (radius != cached) {
        for (int edge=0; edge<radius; ++edge) {
            insets[edge].outer = (uint16_t)backdrop_inset(edge,2*radius+1,radius);
            insets[edge].inner = (uint16_t)backdrop_inset(edge,2*radius-1,radius-1);
        }
        cached = radius;
    }
    return insets;
}

/* 同一列背景樣本供多條掃描線使用。保留兩條水平內插列，逐行只混合垂直方向。 */
static void backdrop_sample_row(uint32_t *out,const uint32_t *samples,int span,bool refract) {
    const unsigned step = GFX_THEME_SAMPLE_STEP;
    for (int n=0; n<span; ++n) {
        int sx = refract ? clamp(n+clamp(10-n,0,10)/3-clamp(n-span+11,0,10)/3,0,span-1) : n;
        unsigned i = (unsigned)sx/step;
        unsigned fraction = ((unsigned)sx%step)*(256/step);
        out[n] = blend_color(samples[i],samples[i+1],fraction);
    }
}

static void backdrop_panel(int x,int y,int w,int h,int radius,unsigned border,
                           unsigned tint,uint8_t opacity,bool blur,bool title) {
    if (w < 3 || h < 3 || w > DESKTOP_MAX_WIDTH || h > DESKTOP_MAX_HEIGHT) return;
    if (radius > w/2) radius = w/2;
    if (radius > (title ? h-1 : h/2)) radius = title ? h-1 : h/2;
    x += tx;
    y += ty;
    int left = clamp(x,0,width), right = clamp(x+w,0,width);
    int top = clamp(y,0,height), bottom = clamp(y+h,0,height);
    if (cw > 0) {
        left = clamp(left,cx,cx+cw);
        right = clamp(right,cx,cx+cw);
        top = clamp(top,cy,cy+ch);
        bottom = clamp(bottom,cy,cy+ch);
    }
    if (left >= right || top >= bottom) return;
    const unsigned stride = canvas_stride();
    enum { STEP=GFX_THEME_SAMPLE_STEP, SAMPLE_COLS=DESKTOP_MAX_WIDTH/STEP+4,
           SAMPLE_ROWS=DESKTOP_MAX_HEIGHT/STEP+4 };
    static uint32_t samples[SAMPLE_ROWS*SAMPLE_COLS], software[SAMPLE_ROWS*SAMPLE_COLS];
    const uint32_t *blurred = NULL, *glass = NULL;
    int cols = 0;
    bool refract = blur && theme_drawing() == THEME_CLASSIC;
    border = color(border);
    tint = color(tint);
    if (blur) {
        cols = (right-left+STEP-1)/STEP+1;
        int rows = (bottom-top+STEP-1)/STEP+1, padded = cols+2;
        unsigned span = (unsigned)(right-left), lines = (unsigned)(bottom-top);
        unsigned words = (unsigned)(rows+2)*padded;
        if (!drawing_bar && video_layer_effects() && reserve_video_effect(words,span*lines,true)) {
            struct GraphicsVideoEffect *op = &video_effects.items[video_effects.count++];
            *op = (struct GraphicsVideoEffect){.kind=GFX_VIDEO_GLASS,.input=video_effects.words,
                .output=video_effects.outputs,.w=span,.h=lines,.x=(unsigned)left,.y=(unsigned)top,
                .color=tint&0xffffffu,.opacity=opacity,.refract=refract};
            const struct GraphicsVideoGlass panel = {
                .x=x,.y=y,.w=w,.h=h,.left=left,.top=top,.right=right,.bottom=bottom,
                .width=width,.height=height,.stride=(int)stride,.radius=radius>0 ? radius : 0,
                .title=title,.border=border,.tag=GFX_VIDEO_EFFECT_TAG+video_effects.outputs,
            };
            forget_edges(left,top,right,bottom);
            graphics_prepare_video_glass(canvas,video_effects.input+video_effects.words,
                                         &panel,backdrop_insets(panel.radius));
            video_effects.words += words;
            video_effects.outputs += span*lines;
            video_effects.changed = true;
            ++video_effects.glass;
            graphics_add_region(&dma_layer_areas,(struct Region){left,top+desktop_bar_height,span,lines});
            return;
        }
        for (int j=0; j<rows+2; ++j) {
            const uint32_t *row = canvas+(size_t)clamp(top+(j-1)*STEP,0,height-1)*stride;
            for (int i=0; i<padded; ++i) {
                uint32_t sample = row[clamp(left+(i-1)*STEP,0,width-1)];
                samples[j*padded+i] = resolve_layer_color(sample,true);
            }
        }
        if (!drawing_bar && span*lines >= 16384)
            glass = graphics_theme_glass(samples,(unsigned)padded,(unsigned)rows+2,
                                         (struct Region){left,top,span,lines},tint,opacity,refract);
        if (!glass) blurred = theme_panel_backdrop(samples,(unsigned)padded,(unsigned)rows+2,tint,opacity);
        if (!glass && !blurred) {
            for (int j=0; j<rows; ++j)
              for (int i=0; i<cols; ++i) {
                unsigned red=0,green=0,blue=0;
                for (int dy=0; dy<3; ++dy)
                    for (int dx=0; dx<3; ++dx) {
                        unsigned value = samples[(j+dy)*padded+i+dx];
                        red += value>>16&255; green += value>>8&255; blue += value&255;
                    }
                unsigned sample = (red/9)<<16 | (green/9)<<8 | blue/9;
                software[j*cols+i] = blend_color(sample,tint,opacity);
              }
            blurred = software;
        }
    }
    forget_edges(left,top,right,bottom);
    int shape = title ? h+radius : h;
    static uint32_t scanlines[2][DESKTOP_MAX_WIDTH];
    uint32_t *upper = scanlines[0], *lower = scanlines[1];
    int previous_sample = -2;
    for (int yy=top; yy<bottom; ++yy) {
        int line = yy-y, edge = backdrop_inset(line,shape,radius);
        int start = clamp(x+edge,left,right), end = clamp(x+w-edge,left,right);
        int inner = line == 0 || line == h-1 ? w/2 : 1+backdrop_inset(line-1,shape-2,radius-1);
        uint32_t *row = canvas+(size_t)yy*stride;
        if (glass) {
            int middle = line == 0 || line == h-1 ? end : clamp(x+inner,start,end);
            int edge_end = clamp(x+w-inner,middle,end);
            for (int xx=start; xx<middle; ++xx) row[xx] = border;
            if (middle < edge_end)
                memcpy(row+middle,glass+(size_t)(yy-top)*(right-left)+middle-left,
                       (size_t)(edge_end-middle)*sizeof *row);
            for (int xx=edge_end; xx<end; ++xx) row[xx] = border;
            continue;
        }
        int sy = yy-top;
        if (refract) sy = clamp(sy+clamp(10-sy,0,10)/3-clamp(yy-bottom+11,0,10)/3,0,bottom-top-1);
        int j = sy/STEP;
        unsigned yfrac = (unsigned)(sy%STEP)*(256/STEP);
        if (blurred && j != previous_sample) {
            if (j == previous_sample+1) {
                uint32_t *reuse = upper;
                upper = lower;
                lower = reuse;
            } else backdrop_sample_row(upper,blurred+j*cols,right-left,refract);
            backdrop_sample_row(lower,blurred+(j+1)*cols,right-left,refract);
            previous_sample = j;
        }
        for (int xx=start; xx<end; ++xx) {
            if (line == 0 || line == h-1 || xx<x+inner || xx>=x+w-inner) {
                row[xx] = border;
                continue;
            }
            if (blurred) {
                int sx = xx-left;
                row[xx] = blend_color(upper[sx],lower[sx],yfrac);
                if (refract) {
                    uint32_t seed = (uint32_t)xx*0x85ebca6bu ^ (uint32_t)yy*0xc2b2ae35u;
                    unsigned grain = (seed ^ (seed >> 16)) & 3u;
                    if (grain != 1) row[xx] = blend_color(row[xx],grain == 0 ? 0 : 0xffffff,3);
                }
            } else row[xx] = blend_surface(row[xx],tint,opacity);
        }
    }
}
void linux_backdrop_panel(int x,int y,int w,int h,int radius,unsigned border,
                          unsigned tint,uint8_t opacity,bool blur) {
    backdrop_panel(x,y,w,h,radius,border,tint,opacity,blur,false);
}
void linux_backdrop_title(int x,int y,int w,int h,int radius,unsigned border,
                          unsigned tint,uint8_t opacity,bool blur) {
    backdrop_panel(x,y,w,h,radius,border,tint,opacity,blur,true);
}
struct GlyphRowClip { int left, right; };
static inline struct GlyphRowClip glyph_row_clip(int x, int y, int count, bool bold) {
    if (count <= 0 || y < 0 || y >= height || (cw > 0 && (y < cy || y >= cy + ch)))
        return (struct GlyphRowClip){0};
    int left = clamp(x, 0, width), right = clamp(x + count + bold, 0, width);
    if (cw > 0) {
        if (left < cx) left = cx;
        if (right > cx + cw) right = cx + cw;
    }
    return (struct GlyphRowClip){left, right};
}
/* 同一列共用裁切與色序，透明樣本保留底圖既有的反鋸齒輪廓。 */
static int glyph_row_segment(int left, int right, unsigned y, uint32_t **slots) {
    *slots = NULL;
    if (!edge_count || !tile_index) return right;
    unsigned row = y / EDGE_TILE;
    const struct EdgeTileSpan occupied = edge_tile_spans[row];
    int first = occupied.first * EDGE_TILE, limit = occupied.end * EDGE_TILE;
    if (left >= limit || right <= first) return right;
    if (left < first) return first;
    int end = left + EDGE_TILE - left % EDGE_TILE;
    *slots = edge_slot(left, y, false);
    if (!*slots) {
        const uint16_t *indices = tile_index + row * tile_columns;
        while (end < right && !indices[end / EDGE_TILE]) end += EDGE_TILE;
    }
    return end < right ? end : right;
}

/* 沒有輪廓圖磚時，單次混色的遮罩共用裁切及圖層暫存空間。 */
static bool try_blend_bitmap(int x,int y,unsigned rgb,const uint8_t *alpha,int w,int h,int pitch,bool single_pass) {
    bool video_blend = !drawing_bar && video_layer_effects();
    if (video_blend && !single_pass) return false;
    if (!video_blend && !average_coverage && !linux_host_fullscreen_supported()) return false;
    if (w<=0 || h<=0) return average_coverage;
    x += tx;
    y += ty;
    struct ImageClip clip = {clamp(x,0,width),clamp(y,0,height),
                             clamp(x+w,0,width),clamp(y+h,0,height)};
    if (cw>0) clip=rgb_bounds(x,y,w,h);
    if (clip.left>=clip.right || clip.top>=clip.bottom) return true;
    if (edge_count && tile_index) {
        unsigned first = (unsigned)clip.left / EDGE_TILE, end = (unsigned)(clip.right-1) / EDGE_TILE + 1;
        unsigned bottom = edge_row(clip.bottom-1) / EDGE_TILE;
        for (unsigned row=edge_row(clip.top)/EDGE_TILE; row<=bottom; ++row) {
            const struct EdgeTileSpan occupied = edge_tile_spans[row];
            const uint16_t *index=tile_index+(size_t)row*tile_columns;
            unsigned col = first > occupied.first ? first : occupied.first;
            unsigned stop = end < occupied.end ? end : occupied.end;
            for (; col<stop; ++col)
                if (index[col]) return false;
        }
    }
    unsigned stride=canvas_stride();
    unsigned span=(unsigned)(clip.right-clip.left), lines=(unsigned)(clip.bottom-clip.top);
    uint32_t *pixels=canvas+(size_t)clip.top*stride+clip.left;
    const uint8_t *mask=alpha+(size_t)(clip.top-y)*pitch+(clip.left-x);
    if (video_blend) {
        if (lines < 2 || span > GFX_VIDEO_EFFECT_WORDS / 2 / lines) return false;
        unsigned count=span*lines;
        if (!reserve_video_effect(count*2,count,true)) return false;
        struct GraphicsVideoBlendSpan blend = video_blend_span();
        graphics_video_blend_bitmap(&blend,pixels,mask,lines,span,color(rgb)&0xffffffu,layer_count,
                                    ((uint64_t)stride<<32)|(unsigned)pitch);
        finish_video_blend(&blend);
        return true;
    }
    if (layer_count && !drawing_bar) {
        for (int row=clip.top; row<clip.bottom; ++row)
            if (layer_prefix(canvas+(size_t)row*stride+clip.left,span,layer_count)<span) return false;
    }
    uint32_t solid=(color(rgb)&0xffffffu) | (drawing_bar ? 0xff000000u : 0);
    linux_blend_bitmap_pixels(pixels,mask,span,lines,stride,pitch,solid);
    return true;
}
bool linux_try_blend_bitmap(int x,int y,unsigned rgb,const uint8_t *alpha,int w,int h,int pitch) {
    return try_blend_bitmap(x,y,rgb,alpha,w,h,pitch,false);
}
bool linux_try_blend_single_pass_bitmap(int x,int y,unsigned rgb,const uint8_t *alpha,int w,int h,int pitch) {
    return try_blend_bitmap(x,y,rgb,alpha,w,h,pitch,true);
}

void linux_blend_row(int x, int y, unsigned rgb, const uint8_t *alpha, int count) {
    x += tx;
    y += ty;
    struct GlyphRowClip clip = glyph_row_clip(x, y, count, false);
    int left = clip.left, right = clip.right;
    if (right <= left) return;
    uint32_t fg = color(rgb) & 0xffffffu, solid = fg | (drawing_bar ? 0xff000000u : 0);
    uint32_t *row = canvas + (size_t)y * canvas_stride();
    unsigned edge_y = edge_row(y);
    bool may_reference_layer = !drawing_bar && layer_count;
    bool video_blend = !drawing_bar && video_layer_effects();
    while (left < right) {
        uint32_t *slots;
        int end = glyph_row_segment(left, right, edge_y, &slots);
        int col = left;
        if (video_blend && blend_video_row(row+col,alpha+(col-x),slots,(unsigned)(end-col),fg)) {
            left = end;
            continue;
        }
        if (!slots && !video_blend) {
            /* 可見底圖與保留的影像圖層可能同列出現。從第一個圖層索引起逐點處理。 */
            int last = end;
            if (may_reference_layer && end-col >= 4)
                last = col + (int)layer_prefix(row+col, (unsigned)(end-col), layer_count);
            unsigned span = (last - col) & ~3u;
            if (span) {
                linux_blend_glyph_span(row+col,alpha+(col-x),span,solid,0,false);
                col += (int)span;
            }
        }
        for (; col < end; col++) {
            unsigned a = alpha[col - x];
            if (!a) continue;
            if (slots) slots[col - left] = 0;
            row[col] = a == 255 ? solid : blend_surface(row[col],fg,a);
        }
        left = end;
    }
}
void linux_blend_bold_row(int x, int y, unsigned rgb, const uint8_t *alpha, int count) {
    x += tx;
    y += ty;
    struct GlyphRowClip clip = glyph_row_clip(x, y, count, true);
    int left = clip.left, right = clip.right;
    if (right <= left) return;
    int glyph_end = x + count;
    uint32_t fg = color(rgb) & 0xffffffu, solid = fg | (drawing_bar ? 0xff000000u : 0);
    uint32_t *row = canvas + (size_t)y * canvas_stride();
    unsigned edge_y = edge_row(y);
    bool may_reference_layer = !drawing_bar && layer_count;
    bool video_blend = !drawing_bar && video_layer_effects();
    unsigned previous = left > x ? alpha[left - x - 1] : 0;
    while (left < right) {
        uint32_t *slots;
        int end = glyph_row_segment(left, right, edge_y, &slots);
        int col = left, limit = end < glyph_end ? end : glyph_end;
        if (!slots && !video_blend && limit-col >= 4) {
            if (may_reference_layer)
                limit = col + (int)layer_prefix(row+col, (unsigned)(limit-col), layer_count);
            unsigned span = (limit - col) & ~3u;
            if (span) {
                linux_blend_glyph_span(row+col,alpha+(col-x),span,solid,previous,true);
                col += (int)span;
                previous = alpha[col - x - 1];
            }
        }
        for (; col < end; col++) {
            unsigned current = col < glyph_end ? alpha[col - x] : 0;
            unsigned shifted = previous;
            previous = current;
            if (!(shifted | current)) continue;
            if (slots) slots[col - left] = 0;
            if (shifted == 255 || (current == 255 && !shifted)) {
                row[col] = solid;
                continue;
            }
            /* 保留左側筆畫先混色的順序、兩次捨入及圖層取樣狀態。 */
            if (current == 255) {
                row[col] = solid;
                continue;
            }
            if (video_blend && video_pixel(row[col])) {
                unsigned coverage = shifted+current-(shifted*current+127)/255;
                row[col] = blend_surface(row[col],fg,coverage);
            } else {
                uint32_t pixel = drawing_bar ? row[col] : resolve_layer_color(row[col],true);
                if (shifted) pixel = blend_color(pixel,fg,shifted);
                row[col] = current ? blend_color(pixel,fg,current) : pixel;
            }
        }
        left = end;
    }
}
void linux_coverage(int x,int y,unsigned rgb,uint64_t samples){
    if(samples==UINT64_MAX){linux_blend(x,y,rgb,255);return;}
    if (average_coverage || video_layer_effects()) {
        if (samples) linux_blend(x,y,rgb,(__builtin_popcountll(samples)*255+32)/64);
        return;
    }
    x+=tx; y+=ty;
    if(!samples || !inside_canvas(x,y))return;
    unsigned row=edge_row(y);
    uint32_t *pixel=&canvas[(size_t)y*canvas_stride()+x], original=*pixel;
    uint32_t fg=color(rgb),bg=drawing_bar?original:resolve_layer_color(original,true);
    *pixel=blend_color(bg,fg,(__builtin_popcountll(samples)*255+32)/64);
    uint32_t *slot=edge_slot(x,row,true);
    if(!slot)return;
    struct EdgePixel *edge;
    if(*slot && edges[*slot-1].expected==original)edge=&edges[*slot-1];
    else{
        if(edge_count==edge_capacity){
            unsigned next=edge_capacity?2*edge_capacity:1024;
            struct EdgePixel *p=realloc(edges,(size_t)next*sizeof *p);
            if(!p){*slot=0;return;}
            edges=p;edge_capacity=next;
        }
        *slot=++edge_count;edge=&edges[*slot-1];
        *edge=(struct EdgePixel){(uint16_t)x,(uint16_t)row,0,{bg,bg,bg,bg}};
    }
    edge->expected=*pixel;
    for(unsigned i=0;i<4;i++){
        unsigned shift=(i&1)*4+(i>>1)*32;
        unsigned hits=__builtin_popcountll((samples>>shift)&UINT64_C(0x0f0f0f0f));
        edge->quad[i]=blend_color(edge->quad[i],fg,(hits*255+8)/16);
    }
}
#endif
void rect(int x, int y, int w, int h, uint32_t rgb) {
    uint32_t value = color(rgb);
#ifdef AGENTICOS_LINUX
    if(drawing_bar)value|=0xff000000u;
#endif
    x += tx;
    y += ty;
    if (cw > 0) {
        int r = clamp(x + w, cx, cx + cw), b = clamp(y + h, cy, cy + ch);
        x = clamp(x, cx, cx + cw);
        y = clamp(y, cy, cy + ch);
        w = r - x;
        h = b - y;
    }
    int right = clamp(x + w, 0, width), bottom = clamp(y + h, 0, height);
    unsigned stride = width;
#ifdef AGENTICOS_LINUX
    stride = canvas_stride();
    forget_edges(clamp(x,0,width),clamp(y,0,height),right,bottom);
#endif
    for (int yy = clamp(y, 0, height); yy < bottom; yy++)
        for (int xx = clamp(x, 0, width); xx < right; xx++)
            canvas[(size_t)yy * stride + xx] = value;
}
static void glyph(int x, int y, unsigned cp, uint32_t rgb, int scale) {
#ifdef AGENTICOS_LINUX
    if (linux_font_draw(x, y, cp, rgb, scale))
        return;
    if (linux_font_percent() != 100) {
        int pixels = linux_font_pixels(15)*scale;
        rich_glyph(x,y+pixels*13/15,cp,pixels,RT_CODE,rgb);
        return;
    }
#endif
    if (cp > 65535 || !font_width[cp])
        cp = 0xfffd;
    const uint8_t *bits = &font_bitmap[cp * 32];
    for (int j = 0; j < 16; j++) {
        unsigned row = (unsigned)bits[j * 2] << 8 | bits[j * 2 + 1];
        for (int k = 0; k < font_width[cp]; k++)
            if (row & (0x8000u >> k))
                rect(x + k * scale, y + j * scale, scale, scale, rgb);
    }
}
static int advance(unsigned c) {
#ifdef AGENTICOS_LINUX
    int a = linux_font_advance(c);
    if (a > 0)
        return a;
#endif
    int fallback = c < 65536 && font_width[c] ? font_width[c] : 16;
#ifdef AGENTICOS_LINUX
    return linux_font_pixels(fallback);
#else
    return fallback;
#endif
}
#ifndef AGENTICOS_LINUX
static
#endif
int text_width(const char *s) {
    int pixels = 0;
    while (*s)
        pixels += advance(next_unicode(&s));
    return pixels;
}
void label(int x, int y, const char *s, uint32_t rgb, int scale, int right) {
    while (*s) {
        unsigned c = next_unicode(&s);
        int step = advance(c) * scale;
        if (x + step > right)
            break;
        glyph(x, y, c, rgb, scale);
        x += step;
    }
}
#ifdef AGENTICOS_LINUX
int text_width_pixels(const char *s,int pixels) {
    int width = 0;
    while (*s) width += rich_advance(next_unicode(&s),pixels);
    return width;
}

static void label_pixels(int x,int baseline,const char *s,uint32_t rgb,int pixels,int right,unsigned style) {
    while (*s) {
        unsigned cp = next_unicode(&s);
        int step = rich_advance(cp,pixels);
        if (x+step > right) break;
        rich_glyph(x,baseline,cp,pixels,style,rgb);
        x += step;
    }
}

enum { CARET_WIDTH = 2, CARET_HEIGHT = 22, CARET_PIXELS = CARET_WIDTH * CARET_HEIGHT,
       CARET_INTERVAL_MS = 500 };
_Static_assert(CARET_PIXELS <= 64, "插入游標像素遮罩容量");
/* 內容畫布的 0xcf 保留給插入游標，等待動畫使用較低的像素代碼。 */
static const uint32_t caret_marker = 0xcf000000u;
static struct Region caret_rect;
static int caret_last_x, caret_last_y;
static uint32_t caret_background[CARET_PIXELS], caret_color;
static uint64_t caret_visible_pixels;
static bool caret_drawn, caret_was_drawn, caret_on, caret_above_keyboard;
static struct ControlRect chat_composition;
static uint64_t caret_next;
static char caret_preview[DRAFT];

static void input_caret_frame(void) {
    caret_was_drawn = caret_drawn;
    chat_composition=(struct ControlRect){0};
    caret_drawn = caret_above_keyboard = false;
    caret_rect.w = 0;
    caret_visible_pixels = 0;
}
void input_caret_reset(void) {
    caret_on = true;
    caret_next = hal.millis() + CARET_INTERVAL_MS;
}
static bool input_caret_tick(uint64_t now) {
    if (!caret_drawn || now < caret_next)
        return false;
    caret_on = !caret_on;
    caret_next = now + CARET_INTERVAL_MS;
    if (!caret_rect.w) {
        desktop_invalidate();
        return false;
    }
    if (dirty)
        return false;
    unsigned i = 0;
    for (unsigned y = caret_rect.y; y < caret_rect.y + caret_rect.h; ++y) {
        uint32_t *row = desktop_pixels + (size_t)y * display->stride + caret_rect.x;
        for (unsigned x = 0; x < caret_rect.w; ++x, ++i)
            if (caret_visible_pixels & (UINT64_C(1) << i))
                row[x] = caret_on ? caret_color : caret_background[i];
    }
    return true;
}
static unsigned input_caret_wait(uint64_t now, unsigned idle) {
    if (!caret_drawn)
        return idle;
    if (now >= caret_next)
        return 0;
    return caret_next - now < idle ? (unsigned)(caret_next - now) : idle;
}
void input_caret(int x, int y, int w, int h, uint32_t tint, const char *preview) {
    if (caret_drawn || w <= 0 || h <= 0)
        return;
    if (preview && keyboard_covers(x+tx,y+ty+h-1,width,height)) {
        copy(caret_preview, sizeof caret_preview, preview);
        caret_above_keyboard = true;
        return;
    }
    int px = clamp(x + tx, 0, width), right = clamp(x + tx + w, 0, width);
    int py = clamp(y + ty, 0, height), bottom = clamp(y + ty + h, 0, height);
    if (cw > 0) {
        if (px < cx) px = cx;
        if (py < cy) py = cy;
        if (right > cx + cw) right = cx + cw;
        if (bottom > cy + ch) bottom = cy + ch;
    }
    w = right - px;
    h = bottom - py;
    if (w <= 0 || h <= 0)
        return;
    if (!caret_was_drawn || caret_last_x != px || caret_last_y != py)
        input_caret_reset();
    caret_last_x = px;
    caret_last_y = py;
    caret_drawn = true;
    if (w <= CARET_PIXELS / h) {
        /* 僅暫存一般色值。圖層索引或四象限輪廓仍交由完整繪圖處理。 */
        unsigned i = 0;
        for (int yy = py; yy < py + h; ++yy) {
            const uint32_t *row = canvas + (size_t)yy * width + px;
            for (int xx = 0; xx < w; ++xx, ++i) {
                const uint32_t *edge = edge_count ? edge_slot(px + xx, edge_row(yy), false) : NULL;
                if (row[xx] >> 24 || (edge && *edge))
                    goto draw_in_place;
                caret_background[i] = row[xx];
            }
        }
        for (int yy = py; yy < py + h; ++yy) {
            uint32_t *row = canvas + (size_t)yy * width + px;
            for (int xx = 0; xx < w; ++xx)
                row[xx] |= caret_marker;
        }
        caret_rect = (struct Region){px, py, w, h};
        caret_color = color(tint);
        return;
    }
draw_in_place:
    if (caret_on) rect(px - tx, py - ty, w, h, tint);
}
static void input_caret_finish(void) {
    if (!caret_rect.w)
        return;
    /* 只留下最終仍可見的游標像素。後繪製的選單、鍵盤與視窗可蓋住標記。 */
    unsigned i = 0;
    for (unsigned y = caret_rect.y; y < caret_rect.y + caret_rect.h; ++y) {
        uint32_t *row = canvas + (size_t)y * width + caret_rect.x;
        for (unsigned x = 0; x < caret_rect.w; ++x, ++i) {
            if ((row[x] & 0xff000000u) != caret_marker) continue;
            caret_visible_pixels |= UINT64_C(1) << i;
            row[x] = caret_on ? caret_color : caret_background[i];
        }
    }
    if (!caret_visible_pixels)
        caret_drawn = false;
}
static bool refresh_opaque_region(LinuxRegionPaint paint,bool update_caret,int first,int end) {
    if (dirty || canvas != desktop_pixels || !paint || opaque_region.paint != paint) return false;
    struct ImageClip clip = opaque_region.clip;
    if (update_caret) {
        int top=opaque_region.y+first, bottom=opaque_region.y+end;
        if (clip.top<top) clip.top=top;
        if (clip.bottom>bottom) clip.bottom=bottom;
        if (clip.top>=clip.bottom) return true;
    }
    if (update_caret && caret_drawn &&
        (caret_last_x < clip.left || caret_last_y < clip.top ||
         caret_last_x >= clip.right || caret_last_y >= clip.bottom ||
         (caret_rect.w && (caret_rect.x+caret_rect.w > (unsigned)clip.right ||
                           caret_rect.y+caret_rect.h > (unsigned)clip.bottom)))) return false;
    int w = clip.right-clip.left, h = clip.bottom-clip.top;
    /* 全螢幕使用顯示面板的第一列，也可重畫控制列之外的區域。 */
    const int extra_height = desktop_bar_height ? 0 : LINUX_STATUS_HEIGHT;
    if (extra_height) canvas = display->pixels;
    height += extra_height;
    canvas_viewport(0,0,clip.left,clip.top,w,h);
    if (update_caret) input_caret_frame();
    paint(opaque_region.x,opaque_region.y,opaque_region.w,opaque_region.h);
    if (update_caret) input_caret_finish();
    canvas_viewport(0,0,0,0,0,0);
    height -= extra_height;
    canvas = desktop_pixels;
    retain_canvas_damage(
                        (struct Region){clip.left,clip.top+desktop_bar_height,w,h});
    return true;
}
bool linux_refresh_opaque_region(LinuxRegionPaint paint) {
    return refresh_opaque_region(paint,false,0,0);
}
bool linux_refresh_opaque_rows_caret(LinuxRegionPaint paint,int first,int end) {
    return refresh_opaque_region(paint,true,first,end);
}
static void input_line_draw(int x, int y, int right, const char *value,
                            const char *placeholder, bool focused, bool preview) {
    int limit = right - x - (focused ? CARET_WIDTH : 0);
    if (limit < 1)
        return;
    int pixels = linux_font_pixels(15);
    bool fitted = pixels > CARET_HEIGHT;
    int measured = focused ? (fitted ? text_width_pixels(value,CARET_HEIGHT) : text_width(value)) : 0;
    /* 對焦時保留結尾與游標，並以完整 UTF-8 字元為單位移動可視範圍。 */
    while (measured > limit && *value) {
        unsigned cp = next_unicode(&value);
        measured -= fitted ? rich_advance(cp,CARET_HEIGHT) : advance(cp);
    }
    bool empty = !*value;
    const char *text = empty ? placeholder : value;
    int inset = empty && focused ? CARET_WIDTH+2 : 0;
    if (text && fitted)
        label_pixels(x+inset,y+16,text,empty ? DIM : INK,CARET_HEIGHT,x+limit,0);
    else if (text)
        label(x+inset,y,text,empty ? DIM : INK,1,x+limit);
    if (focused)
        input_caret(x + measured, y - 3, CARET_WIDTH, CARET_HEIGHT, ACCENT, preview ? NULL : value);
}
static void text_pointer_area(int x,int top,int right,int bottom);
void input_draw_line(int x, int y, int right, const char *value, const char *placeholder, bool focused) {
    text_pointer_area(x,y-3,right,y-3+CARET_HEIGHT);
    input_line_draw(x, y, right, value, placeholder, focused, false);
}
bool input_caret_preview(int x, int y, int right) {
    if (!caret_above_keyboard)
        return false;
    input_line_draw(x, y, right, caret_preview, NULL, true, true);
    caret_above_keyboard = false;
    return true;
}
#endif
#ifndef AGENTICOS_LINUX
static void right_label(int left, int y, int right, const char *s, uint32_t rgb) {
    label(clamp(right - text_width(s), left, right), y, s, rgb, 1, right);
}
#else
void row_label_pixels(int x,int y,int w,int h,const char *s,uint32_t rgb,int pixels,bool centered) {
    row_label_pixels_weight(x,y,w,h,s,rgb,pixels,centered,false);
}
void row_label_pixels_weight(int x,int y,int w,int h,const char *s,uint32_t rgb,int pixels,bool centered,bool bold) {
    if (bold) --w;
    if (w <= 0 || h <= 0 || pixels <= 0) return;
    int pen = 0, left = w, right = 0, top = h, bottom = -h;
    for (const char *p=s; *p;) {
        unsigned cp = next_unicode(&p);
        int step = rich_advance(cp,pixels);
        if (pen+step > w) break;
        int gx, gy, gw, gh;
        if (!linux_font_pixel_ink(cp,pixels,&gx,&gy,&gw,&gh)) {
            gx = 0;
            gy = -pixels*13/15;
            gw = step;
            gh = (16*pixels+7)/15;
        }
        if (gw > 0 && gh > 0) {
            if (pen+gx < left) left = pen+gx;
            if (pen+gx+gw > right) right = pen+gx+gw;
            if (gy < top) top = gy;
            if (gy+gh > bottom) bottom = gy+gh;
        }
        pen += step;
    }
    if (bottom <= top) return;
    int inset = centered ? clamp((w-right-left)/2,0,w-pen) : 0;
    label_pixels(x+inset,y+(h-bottom-top)/2,s,rgb,pixels,x+w,bold ? RT_BOLD : 0);
}

void row_label(int x, int y, int w, int h, const char *s, uint32_t rgb, int scale, bool centered) {
    /* 固定高度的控制元件仍需保留可辨識的標籤與點擊區。 */
    if (linux_font_percent() > 130 && h > 9 && w > 0) {
        int pixels = linux_font_pixels(15)*scale;
        if (pixels > h-4) pixels = h-4;
        int measured = text_width_pixels(s,pixels);
        if (pixels > 12 && measured > w) pixels = clamp(pixels*w/measured,12,pixels);
        row_label_pixels(x,y,w,h,s,rgb,pixels,centered);
        return;
    }
    int pen = 0, left = w, right = 0, top = h, bottom = 0;
    const char *p = s;
    while (*p) {
        unsigned cp = next_unicode(&p);
        int step = advance(cp) * scale;
        if (pen + step > w) break;
        int gx, gy, gw, gh;
        if (!linux_font_ink(cp, scale, &gx, &gy, &gw, &gh)) {
            gx = gy = 0; gw = step; gh = linux_font_pixels(16) * scale;
        }
        if (gw > 0 && gh > 0) {
            if (pen + gx < left) left = pen + gx;
            if (pen + gx + gw > right) right = pen + gx + gw;
            if (gy < top) top = gy;
            if (gy + gh > bottom) bottom = gy + gh;
        }
        pen += step;
    }
    if (bottom <= top) return;
    int inset = centered ? clamp((w - right - left) / 2, 0, w - pen) : 0;
    label(x + inset, y + (h - bottom - top) / 2, s, rgb, scale, x + w);
}
#endif
struct TextExtent { int width, height, last_width; const char *last_line; };
struct TextMark { const char *start, *end; int first_row; bool found; };
static struct TextExtent wrapped_text_marked(int x, int y, int limit, const char *s,
                                             int lo, int hi, uint32_t rgb, int font,
                                             struct TextMark *mark) {
    int line = 0, widest = 0, row = y;
    int pixels = font;
#ifdef AGENTICOS_LINUX
    pixels = linux_font_pixels(font);
#endif
    int line_height = pixels + 5;
    const char *last_line = s;
    while (*s) {
        const char *previous = s;
        unsigned c = next_unicode(&s);
        if (c == '\r')
            continue;
        int step = c == '\n' ? 0 : font == RICH_BODY ? advance(c) : rich_advance(c,pixels);
        if (c == '\n' || line + step > limit) {
            if (line > widest) widest = line;
            line = 0;
            row += line_height;
            last_line = c == '\n' ? s : previous;
        }
        if (c == '\n')
            continue;
        bool matched = mark && previous >= mark->start && previous < mark->end;
        if (matched && !mark->found) {
            mark->first_row = row;
            mark->found = true;
        }
        if (row >= lo && row + pixels + 1 <= hi) {
            if (matched) rect(x + line,row,step,pixels+1,TINT);
            if (font == RICH_BODY) glyph(x + line,row,c,rgb,1);
            else rich_glyph(x + line,row + pixels * 13/15,c,pixels,0,rgb);
        }
        line += step;
    }
    return (struct TextExtent){line > widest ? line : widest, row - y + line_height, line, last_line};
}
static struct TextExtent wrapped_text_size(int x, int y, int limit, const char *s,
                                           int lo, int hi, uint32_t rgb, int font) {
    return wrapped_text_marked(x,y,limit,s,lo,hi,rgb,font,NULL);
}
static struct TextExtent wrapped_text(int x, int y, int limit, const char *s,
                                      int lo, int hi, uint32_t rgb) {
    return wrapped_text_size(x,y,limit,s,lo,hi,rgb,RICH_BODY);
}
int wrap(int x, int y, int right, const char *s, int lo, int hi, uint32_t rgb) {
    return y + wrapped_text(x, y, right - x, s, lo, hi, rgb).height;
}
#ifdef AGENTICOS_LINUX
int wrap_highlight(int x,int y,int right,const char *text,int lo,int hi,uint32_t rgb,
                   size_t start,size_t end,int *first_row) {
    struct TextMark mark = {.start=text+start,.end=text+end,.first_row=y};
    struct TextExtent extent = wrapped_text_marked(x,y,right-x,text,lo,hi,rgb,RICH_BODY,&mark);
    if (first_row) *first_row = mark.first_row;
    return y+extent.height;
}
static void wrap_input_at(int x,int y,int right,const char *text,int top,int bottom,bool focused,size_t offset) {
    int limit = right - x - CARET_WIDTH;
    if (limit < 1)
        return;
    text_pointer_area(x,top,right,bottom);
    struct TextExtent size = wrapped_text(x, 0, limit, text, 1, 0, INK);
    char prefix[DRAFT];
    if (focused && offset<sizeof prefix && offset<strlen(text)) {
        memcpy(prefix,text,offset);
        prefix[offset]=0;
        size=wrapped_text(x,0,limit,prefix,1,0,INK);
    }
    if (y + size.height > bottom)
        y = bottom - size.height;
    size_t lo,hi;
    if (focused && offset!=(size_t)-1 && draft_range(text,&lo,&hi)) {
        struct TextMark mark={.start=text+lo,.end=text+hi};
        wrapped_text_marked(x,y,limit,text,top,bottom,INK,RICH_BODY,&mark);
    } else wrapped_text(x, y, limit, text, top, bottom, INK);
    int caret_y = y + size.height - linux_font_pixels(RICH_BODY) - 8;
    if (focused && caret_y >= top - 3)
        input_caret(x + size.last_width, caret_y, CARET_WIDTH, CARET_HEIGHT, ACCENT, size.last_line);
}
void desktop_wrap_input(int x,int y,int right,const char *text,int top,int bottom,bool focused) {
    wrap_input_at(x,y,right,text,top,bottom,focused,(size_t)-1);
}
#endif
void button(int x, int y, int w, const char *s, bool primary) {
#ifdef AGENTICOS_LINUX
    control_face(x, y, w, 32, primary);
    int measure = text_width(s);
    int icon = -1;
    if (s == tr(T_conversation))
        icon = IC_CHAT;
    else if (s == tr(T_apps))
        icon = IC_APPS;
    else if (s == tr(T_console))
        icon = IC_CONSOLE;
    else if (s == tr(T_newchat))
        icon = IC_NEW;
    else if (s == tr(T_send))
        icon = IC_SEND;
    else if (s == tr(T_voice))
        icon = IC_MIC;
    else if (s == tr(T_install))
        icon = IC_INSTALL;
    else if (s == tr(T_open))
        icon = IC_OPEN;
    else if (s == tr(T_uninstall))
        icon = IC_DELETE;
    int start = x + clamp((w - measure - (icon < 0 ? 0 : 21)) / 2, 5, w / 2);
    if (icon >= 0) {
        linux_icon((enum Icon)icon, start, y + 7, 17, primary ? PAPER : INK, 0);
        start += 21;
    }
    label(start, y + 7, s, primary ? PAPER : INK, 1, x + w - 3);
#else
    rect(x, y, w, 32, primary ? ACCENT : TINT);
    label(x + 10, y + 8, s, primary ? PAPER : INK, 1, x + w - 4);
#endif
}
#ifdef AGENTICOS_LINUX
static unsigned chat_epoch,chat_serial;
static uint64_t transcript_deadline;
static bool chat_page_top;
#endif
static void add(char role, const char *text) {
#ifdef AGENTICOS_LINUX
    if (count==HISTORY) chat_epoch++;
    chat_serial++;
#endif
#ifdef AGENTICOS_LINUX
    memset(chat_branch.copy_region,0,sizeof chat_branch.copy_region);
#endif
    if (count == HISTORY) {
        rich_clear(&history[0].reply);
        for (int i = 1; i < HISTORY; i++)
            history[i - 1] = history[i];
        count--;
    }
    history[count].timestamp_ms=0;
    history[count].role = role;
    history[count].measured_width = 0;
    history[count].reply = (RichMessage){0};
    if (role == 'a') rich_append(&history[count].reply, text);
    else copy(history[count].text, sizeof history[count].text, text);
    count++;
    scroll = 0;
    details = false;
    dirty = true;
}
static const char *work_status(char *line, size_t size) {
#ifdef AGENTICOS_LINUX
    if (desktop_reply_is_stopping()) return tr(T_tool_activity_stopping);
    enum ReplyQuestionPhase phase = reply_question_phase();
    if (phase != REPLY_QUESTION_NONE)
        return tr(phase == REPLY_QUESTION_SUBMITTING ? T_reply_question_saving : T_reply_question_waiting);
#endif
    if (*tool_activity) {
        copy(line, size, tr(T_tools_running));
        append(line, size, " · ");
        append(line, size, tool_activity);
        return line;
    }
    return tr(busy && status_id == T_ready ? T_working : status_id);
}
static void candidate_label(char *buf, size_t cap) {
    if (!ime || !composing[0])
        return;
#ifdef AGENTICOS_LINUX
    if (ime == IME_SMART_ZHUYIN) {
        // 游標只放在顯示文字中，提交時一律取未加標記的組字。
        size_t at=smart_edit.byte[smart_edit.cursor];
        if (composing[smart_edit.cursor] && at<length(smart_zhuyin_preview)) {
            char prefix[IME_CANDIDATE_BYTES];
            copy(prefix,sizeof prefix,smart_zhuyin_preview);
            prefix[at]=0;
            append(buf,cap,prefix);
            append(buf,cap,"│");
            append(buf,cap,smart_zhuyin_preview+at);
        } else append(buf, cap, smart_zhuyin_preview);
        return;
    }
    if (ime==IME_JAPANESE || ime==IME_KOREAN) {
        char text[IME_CANDIDATE_BYTES];
        size_t offsets[IME_CODE_MAX+1];
        ime_reading_map(ime,composing,text,sizeof text,use_katakana,offsets);
        size_t pos=smart_edit.cursor;
        while (composing[pos] && offsets[pos]==(size_t)-1) ++pos;
        if (composing[pos]) {
            char saved=text[offsets[pos]];
            text[offsets[pos]]=0;
            append(buf,cap,text);
            append(buf,cap,"│");
            text[offsets[pos]]=saved;
            append(buf,cap,text+offsets[pos]);
        } else append(buf,cap,text);
        return;
    }
    if (ime == IME_ZHUYIN) {
        const unsigned mark[] = {0, 0, 0x02ca, 0x02c7, 0x02cb, 0x02d9};
        for (const char *p = composing; *p; p++) {
            if (p==composing+smart_edit.cursor) append(buf,cap,"│");
            unsigned cp = zhuyin_symbol(*p);
            if (!cp) cp = mark[zhuyin_tone(*p)];
            if (cp) append_unicode(buf, cap, cp);
        }
    } else {
        for (const char *p=composing;*p;++p) {
            if (p==composing+smart_edit.cursor) append(buf,cap,"│");
            append_unicode(buf,cap,*p);
        }
    }
#else
    append(buf,cap,composing);
    append(buf, cap, "  ");
    for (unsigned j = 0; j < 5 && choice_page + j < choice_count; j++) {
        char digit[3] = {(char)('1' + j), '.', 0};
        append(buf, cap, digit);
        append_unicode(buf, cap, choices[choice_page + j]);
        append(buf, cap, " ");
    }
#endif
}
static void rounded_box(int x,int y,int w,int h,int r,unsigned c) {
#ifdef AGENTICOS_LINUX
    rounded(x,y,w,h,r,c);
#else
    rect(x,y+r,w,h-2*r,c);
    for (int row=0;row<r;row++) {
        int edge=r-1-row, inset=0;
        while(inset<r && (r-inset)*(r-inset)+edge*edge>r*r)inset++;
        rect(x+inset,y+row,w-inset*2,1,c);
        rect(x+inset,y+h-1-row,w-inset*2,1,c);
    }
#endif
}
enum HomeButton { HOME_MIC, HOME_SPEAKER, HOME_SETTINGS };
enum HomeAppearance { HOME_LIGHT_RIBBON, HOME_LARGE_TEXT, HOME_CLASSIC_ORB, HOME_APPEARANCES };
static const struct { const char *name; unsigned label; } home_appearances[] = {
    [HOME_LIGHT_RIBBON] = {"light-ribbon",T_home_light_ribbon},
    [HOME_LARGE_TEXT] = {"large-text",T_home_large_text},
    [HOME_CLASSIC_ORB] = {"classic-orb",T_home_classic_orb},
};
static enum HomeAppearance home_appearance=HOME_LIGHT_RIBBON;
static const enum HomeMode home_menu_modes[] = {
#ifdef AGENTICOS_LINUX
    HOME_DESKTOP,
#endif
    HOME_CONVERSATION, HOME_AGENT,
};
enum HomeMode desktop_menu_mode(unsigned row) { return home_menu_modes[row]; }
unsigned desktop_mode_label(enum HomeMode mode) {
    static const unsigned labels[] = {
        [HOME_DESKTOP]=T_home_desktop, [HOME_CONVERSATION]=T_home_simple, [HOME_AGENT]=T_home_advanced,
    };
    return labels[mode];
}
enum { HOME_BUTTON = 48, HOME_PAD = 18, HOME_GAP = 12, MODE_W = 246, MODE_ROW = 38,
       MODE_COUNT = sizeof home_menu_modes / sizeof *home_menu_modes,
       MODE_STYLE_TOP = 54 + MODE_COUNT * MODE_ROW,
       MODE_H = MODE_STYLE_TOP + HOME_APPEARANCES * MODE_ROW + 7 };
static bool home_classic(void) { return home_appearance == HOME_CLASSIC_ORB; }
static bool home_ribbon(void) { return home_appearance == HOME_LIGHT_RIBBON; }
static bool home_dark(void) { return home_classic() || home_ribbon(); }
static int home_ribbon_margin(void) { return clamp(width/56,12,32); }
static int home_ribbon_bottom(void) { return height-HOME_PAD-HOME_BUTTON-16; }
static int home_button_x(enum HomeButton button) {
    if (home_ribbon() && button == HOME_SPEAKER)
        return width-home_ribbon_margin()-2*HOME_BUTTON-12;
    if (home_dark())
        return width-HOME_PAD-HOME_BUTTON-(button == HOME_MIC ? HOME_BUTTON+HOME_GAP : 0);
    return (width-HOME_BUTTON)/2 + ((int)button-1)*(HOME_BUTTON+HOME_GAP);
}
static int home_button_y(void) { return height-HOME_PAD-HOME_BUTTON; }
#ifdef AGENTICOS_LINUX
static struct ControlRect home_question_box(void) {
    return control_quick_button(home_button_x(HOME_MIC)-HOME_GAP-CONTROL_QUICK_WIDTH,
                                home_button_y()+(HOME_BUTTON-CONTROL_QUICK_HEIGHT)/2);
}
#endif
static int home_icon_y(enum HomeButton button) {
    return home_ribbon() && button == HOME_SPEAKER ? home_ribbon_bottom()-HOME_BUTTON-4 : home_button_y();
}
static bool home_can_play(void) { return home_playing || (online && !busy && response.first); }
static void home_icon(enum HomeButton button) {
    bool dark=home_dark(), ribbon=home_ribbon(), mic=button == HOME_MIC;
    if (home_classic() && button == HOME_SPEAKER) return;
    int x=home_button_x(button), y=home_icon_y(button);
#ifdef AGENTICOS_LINUX
    if (button != HOME_SPEAKER || home_can_play()) {
        unsigned hint = mic ? (*answer_id ? T_stop_reply : recording ? T_stop : T_voice) :
                        button == HOME_SETTINGS ? T_home_mode : home_playing ? T_home_stop_speaking : T_home_replay;
        control_hint((struct ControlRect){x,y,HOME_BUTTON,HOME_BUTTON},hint);
    }
#endif
    unsigned rim=dark ? 0x465571 : 0xe7ebf3, fill=dark ? 0x182538 : 0xf0f3f9;
    unsigned ink=dark ? 0xd9e9f9 : 0x28313e;
    if (mic && !dark) {rim=0x1649e8;fill=0x1649e8;ink=0xffffff;}
    if (mic && ribbon) {rim=0x518bf5;fill=0x111e36;ink=0xffffff;}
    if (mic && recording) {rim=dark ? 0x78dedd : 0x0c56ce;fill=dark ? 0x20444e : 0x0c56ce;ink=0xffffff;}
    if (button == HOME_SPEAKER && !home_can_play()) ink=0x687384;
    if (!(ribbon && button == HOME_SPEAKER)) {
        rounded_box(x,y,HOME_BUTTON,HOME_BUTTON,24,rim);
        rounded_box(x+1,y+1,HOME_BUTTON-2,HOME_BUTTON-2,23,fill);
    }
    if ((mic && (*answer_id || recording)) || (button == HOME_SPEAKER && home_playing)) {
        rounded_box(x+17,y+17,14,14,3,ink);
        return;
    }
#ifdef AGENTICOS_LINUX
    static const enum Icon icons[] = {IC_MIC,IC_VOLUME,IC_SETTINGS};
    linux_icon(icons[button],x+12,y+12,24,ink,button == HOME_SPEAKER ? 65 : 0);
#else
    int cx=x+24, cy=y+24;
    if(mic) {
        rounded_box(cx-4,cy-11,8,15,4,ink);
        rect(cx-8,cy,2,6,ink);rect(cx+6,cy,2,6,ink);
        rounded_box(cx-7,cy+5,14,3,1,ink);rect(cx-1,cy+7,2,4,ink);rect(cx-5,cy+10,10,2,ink);
    } else if (button == HOME_SETTINGS) {
        for(int i=0;i<3;i++){int yy=cy-7+i*7;
            rect(cx-10,yy,20,2,ink);rounded_box(cx+(i==1?2:-6),yy-2,5,6,2,ink);}
    } else {
        rect(cx-10,cy-4,5,8,ink);rounded_box(cx-6,cy-8,8,16,2,ink);
        rect(cx+6,cy-5,2,10,ink);rect(cx+10,cy-8,2,16,ink);
    }
#endif
}
static int home_menu_x(void) { return clamp(home_button_x(HOME_SETTINGS)+HOME_BUTTON-MODE_W,8,width-MODE_W-8); }
static int home_menu_y(void) { return home_button_y()-9-MODE_H; }
static int home_menu_row(unsigned item) {
    return home_menu_y()+(item < MODE_COUNT ? 27+(int)item*MODE_ROW :
                           MODE_STYLE_TOP+((int)item-MODE_COUNT)*MODE_ROW);
}
static void home_menu(void) {
    int x=home_menu_x(), y=home_menu_y();
    bool dark=home_dark();
    unsigned line=dark ? 0x485671 : 0xcdd5e1, text=dark ? 0xeff6fc : 0x202832;
    unsigned dim=dark ? 0xa6b9ce : 0x515d70, accent=dark ? 0x8de7dd : 0x1649e8;
    rounded_box(x,y,MODE_W,MODE_H,14,line);
    rounded_box(x+1,y+1,MODE_W-2,MODE_H-2,13,dark ? 0x172235 : 0xfbfcff);
    label(x+15,y+7,tr(T_home_mode),dim,1,x+MODE_W-12);
    rect(x+13,y+MODE_STYLE_TOP-27,MODE_W-26,1,line);
    label(x+15,y+MODE_STYLE_TOP-20,tr(T_home_appearance),dim,1,x+MODE_W-12);
    for (unsigned i=0;i<MODE_COUNT+HOME_APPEARANCES;i++) {
        int row=home_menu_row(i);
        if (i==mode_choice) rounded_box(x+7,row,MODE_W-14,MODE_ROW-2,8,dark ? 0x2c4059 : 0xe4ecfc);
        unsigned title = i < MODE_COUNT ? desktop_mode_label(desktop_menu_mode(i)) : home_appearances[i-MODE_COUNT].label;
        label(x+17,row+10,tr(title),text,1,x+MODE_W-30);
        if ((i<MODE_COUNT && desktop_menu_mode(i)==home_mode) || i==(unsigned)(MODE_COUNT+home_appearance))
            rounded_box(x+MODE_W-23,row+15,8,8,4,accent);
    }
}
static bool home_reading(void) { return *heard || response.first; }
static int home_read_top(void) {
    if (home_ribbon()) return height/2 + height/20;
    return home_classic() ? height/4 : clamp(height/8,25,84);
}
static int home_read_bottom(void) { return home_button_y()-(home_classic() ? 10 : 16); }
enum { HOME_CLEAR_SIZE=44 };
static int home_read_left(void) { return home_ribbon() ? home_ribbon_margin() : clamp((width-932)/2,width/9,width/4); }
static int home_clear_x(void) {
    if (home_ribbon()) return width-home_ribbon_margin()-HOME_CLEAR_SIZE-9;
    return width-(home_classic() ? clamp(width/24,12,40)+4 : home_read_left())-HOME_CLEAR_SIZE;
}
static int home_clear_y(void) { return home_ribbon() ? home_ribbon_bottom()-HOME_CLEAR_SIZE-6 : home_read_top(); }
static void home_clear_icon(void) {
    int x=home_clear_x()+8,y=home_clear_y()+7;
    if (home_classic()) rounded_box(x,y,30,30,10,0x243348);
    unsigned ink = home_dark() ? 0xc5d3e1 : 0x28313e;
#ifdef AGENTICOS_LINUX
    linux_icon(IC_DELETE,x+6,y+6,18,ink,0);
    control_hint((struct ControlRect){home_clear_x(),home_clear_y(),HOME_CLEAR_SIZE,HOME_CLEAR_SIZE},
                 T_home_clear_conversation);
#else
    rect(x+9,y+11,12,2,ink);
    rect(x+12,y+8,6,2,ink);
    rect(x+10,y+15,2,8,ink);rect(x+18,y+15,2,8,ink);
    rect(x+11,y+22,8,2,ink);
#endif
}
static void home_position(int extent,int space) {
    response_scroll_max=clamp(extent-space,0,extent);
    response_scroll=clamp(response_scroll,0,response_scroll_max);
}
static void home_scroll_bar(int x,int y,int track,int total,bool dark) {
    if (track < 1 || !response_scroll_max) return;
    int thumb=clamp((int)((int64_t)track*track/total),track < 22 ? 1 : 22,track);
    int pos=(int)((int64_t)(track-thumb)*response_scroll/response_scroll_max);
    rounded_box(x,y,3,track,1,dark ? 0x28384b : 0xdce4ee);
    rounded_box(x-1,y+pos,5,thumb,2,dark ? 0x8499ab : 0x6c7e98);
}
static int home_glow_y(void) {
    if (home_ribbon()) return home_reading() ? home_read_top()/2+1 : height*43/100;
    return home_reading() ? home_read_top()/2 : height/2;
}
static int home_glow_span(void) {
    int cy = home_glow_y(), radius=home_ribbon() ? VOICE_RIBBON_HEIGHT : VOICE_ORB_HEIGHT;
    return clamp(width*(home_ribbon() ? 49 : 37)/100,1,(cy-2)*240/radius);
}
static bool home_visible(void) {
    return desktop_simple() && !apps && !console
#ifdef AGENTICOS_LINUX
        && !screen_guard_active() && !windows_desktop_showing() && window_focus()==WIN_NONE
#endif
        ;
}
static bool home_motion_reduced(void) {
#ifdef AGENTICOS_LINUX
    return display_motion_reduced();
#else
    return false;
#endif
}
static bool home_animating(void) { return !home_motion_reduced() && home_visible() && (home_dark() || recording); }
static unsigned home_visual_level(void) { return home_motion_reduced() ? 0 : envelope; }
#ifdef AGENTICOS_LINUX
unsigned desktop_animation_wait(uint64_t now, unsigned idle_ms) {
    if (!linux_screen_awake()) {
        if (!temp_until) return idle_ms;
        uint64_t current = retention_ms();
        if (current >= temp_until) return 0;
        return temp_until - current < idle_ms ? (unsigned)(temp_until - current) : idle_ms;
    }
    idle_ms = screenshot_wait(now, idle_ms);
    idle_ms = character_view_wait(now, idle_ms);
    idle_ms = calculator_wait(idle_ms);
    idle_ms = screen_idle_wait(now, idle_ms);
    if (!desktop_observed || linux_surface_busy()) return idle_ms;
    if (transcript_deadline) {
        if (now>=transcript_deadline) return 0;
        if (transcript_deadline-now<idle_ms) idle_ms=(unsigned)(transcript_deadline-now);
    }
    idle_ms=screen_saver_wait(now,idle_ms);
    unsigned paint_ms = activity_wait(now, idle_ms);
    paint_ms = input_caret_wait(now, paint_ms);
    if (dirty || moved || status_dirty || layer_refresh_pending || dma_frame_pending ||
        retained_damage.count || windows_locker_animating() ||
        terminal_repaint_pending()) paint_ms = 0;
    else if (home_animating()) {
        uint64_t orb_ms = orb_at > now ? orb_at - now : 0;
        if (orb_ms < paint_ms) paint_ms = (unsigned)orb_ms;
    }
    uint64_t gate=pointer_frame_gate(&pointer_frame,desktop_frame_at,desktop_refresh);
    uint64_t gate_ms = gate > now ? gate - now : 0;
    if (gate_ms > paint_ms) return gate_ms < idle_ms ? (unsigned)gate_ms : idle_ms;
    return paint_ms;
}
static void update_gpu_glow(void) {
    uint64_t sample = home_motion_reduced() ? 0 : orb_sample;
    struct VoicePalette colors=voice_palette(sample,orb_seed);
    gpu_orb=(struct OrbSpec){(unsigned)width/2,(unsigned)home_glow_y()+LINUX_STATUS_HEIGHT,
        (unsigned)home_glow_span(),(unsigned)(sample%28160),
        home_visual_level() | (home_ribbon() ? ORB_RIBBON : 0),colors.left,colors.middle,colors.right};
}
#endif
static void home_draw_glow(void) {
    rect(0,0,width,height,ORB_SKY);
    bool ribbon=home_ribbon();
    int span=home_glow_span(), cy=home_glow_y();
#ifdef AGENTICOS_LINUX
    if(linux_orb_available(ribbon)) {
        update_gpu_glow();
        int radius=span*(ribbon ? VOICE_RIBBON_HEIGHT : VOICE_ORB_HEIGHT)/240;
        const int stride = width, left = stride / 2 - span, columns = span * 2 + 1;
        for (int y = cy - radius; y <= cy + radius; ++y) {
            uint32_t *row = canvas + y * stride + left;
            for (int x = 0; x < columns; ++x) row[x] = GFX_ORB_PIXEL;
        }
        return;
    }
#endif
    voice_glow(canvas,width,width/2,cy,span,home_motion_reduced() ? 0 : orb_sample,
               home_visual_level(),orb_seed,display->rgb,ribbon);
}
static void home_draw_classic(void) {
    home_draw_glow();
    int margin=clamp(width/24,12,40), left=margin+16, right=width-left;
    if (home_reading()) {
        int top=home_read_top(), bottom=home_read_bottom();
        rounded_box(margin,top,width-2*margin,bottom-top,18,VOICE_SURFACE);
        int lo=top+12, hi=bottom-12, w=home_clear_x()-left-5;
        struct TextExtent question=wrapped_text(0,0,w,heard,1,0,0);
        int qh=*heard ? question.height+10 : 0;
        int total=qh+rich_message(&response,0,0,w,0,0,RICH_BODY,true);
        home_position(total,hi-lo);
        int y=lo-response_scroll;
        canvas_viewport(0,0,left,lo,right-left,hi-lo);
        if (*heard) wrapped_text(left+w-question.width,y,w,heard,lo-16,hi+16,0x9fc2ce);
        rich_message(&response,left,y+qh,w,lo,hi,RICH_BODY,true);
        canvas_viewport(0,0,0,0,0,0);
        home_clear_icon();
        int bar_top=top+HOME_CLEAR_SIZE+4;
        home_scroll_bar(right-3,bar_top,hi-bar_top,total,true);
    }
    if (busy || recording || status_id != T_ready || *tool_activity) {
        int pos = left;
#ifdef AGENTICOS_LINUX
        if ((busy || *tool_activity) && !recording) {
            linux_activity(pos, height-47, ON_DARK_ACCENT);
            pos += ACTIVITY_SIZE + ACTIVITY_GAP;
        }
#endif
        int status_limit = home_button_x(HOME_MIC)-15;
#ifdef AGENTICOS_LINUX
        if (reply_question_can_reveal()) status_limit = home_question_box().x-8;
#endif
        char progress[192];
        label(pos,height-44,recording ? tr(T_home_listening) :
              work_status(progress, sizeof progress),0xb7d5dc,1,status_limit);
    }
}
static void home_wave(int x,int y,unsigned level,unsigned ink) {
    static const int shape[] = {6,14,22,17,9};
    for (unsigned i=0;i<5;i++) {
        int h=shape[i]+shape[i]*(int)level/180;
        rounded_box(x+(int)i*7,y-h/2,3,h,1,ink);
    }
}
static void home_draw_ribbon(void) {
    home_draw_glow();
    int margin=home_ribbon_margin(), right=width-margin, bottom=home_ribbon_bottom();
    int left=margin+clamp(width/42,14,28), status_x=left;
    int status_y=home_icon_y(HOME_SPEAKER)+14;
    int status_limit=home_button_x(HOME_SPEAKER)-8;
    if (home_reading()) {
        int top=home_read_top(), lo=top+14, hi=home_icon_y(HOME_SPEAKER)-4;
        int font=clamp(width/38,20,36), question_font=clamp(width/58,16,23);
        int text_width=right-left-24;
        int question_height=*heard ? wrapped_text_size(0,0,text_width,heard,1,0,0,question_font).height+10 : 0;
        int total=question_height+rich_message(&response,0,0,text_width,0,0,font,true);
        home_position(total,hi-lo);
        rounded_box(margin,top,right-margin,bottom-top,18,VOICE_EDGE);
        rounded_box(margin+1,top+1,right-margin-2,bottom-top-2,17,VOICE_SURFACE);
        canvas_viewport(0,0,left,lo,text_width,hi-lo);
        int y=lo-response_scroll;
        if (*heard) wrapped_text_size(left,y,text_width,heard,lo-question_font,hi+question_font,
                                      VOICE_TEXT,question_font);
        rich_message(&response,left,y+question_height,text_width,lo,hi,font,true);
        canvas_viewport(0,0,0,0,0,0);
        home_scroll_bar(right-14,lo,hi-lo,total,true);
        home_clear_icon();
        rect(home_clear_x()-6,home_clear_y()+9,1,HOME_CLEAR_SIZE-16,VOICE_EDGE);
        home_icon(HOME_SPEAKER);
    } else {
        status_y=home_glow_y()+home_glow_span()*VOICE_RIBBON_HEIGHT/240+8;
        status_limit=right;
    }
    char progress[192];
    const char *status=NULL;
    if (recording) status=tr(T_home_listening);
    else if (busy || *tool_activity || status_id != T_ready) status=work_status(progress,sizeof progress);
    else if (home_playing) status=tr(T_home_playing);
    else if (!home_reading()) status=tr(T_home_start);
    if (!status) return;
    bool wave=home_reading() && (home_playing || recording);
    if (!home_reading()) status_x=clamp((width-text_width(status))/2,left,right);
    if (wave) {
        home_wave(status_x,status_y+8,recording ? home_visual_level() : 0,ON_DARK_ACCENT);
        status_x+=43;
    }
#ifdef AGENTICOS_LINUX
    if (busy && !recording) {
        linux_activity(status_x,status_y-2,ON_DARK_ACCENT);
        status_x+=ACTIVITY_SIZE+ACTIVITY_GAP;
    }
#endif
    label(status_x,status_y,status,VOICE_TEXT,1,status_limit);
}
static void home_draw_large_text(void) {
    int left=home_read_left(), right=width-left, bottom=home_read_bottom();
    rect(0,0,width,height,NAV);
    rounded_box(left-10,home_read_top()-14,right-left+20,bottom-home_read_top()+26,24,BG);
    int status_x=left, status_y=bottom-20;
    if (home_reading()) {
        int top=home_read_top(), lo=top+HOME_CLEAR_SIZE+4, hi=bottom-31;
        int font=clamp(width/27,22,42), question_font=clamp(width/48,16,26);
        int reply_left=left+40, reply_width=right-reply_left-17;
        int question_width=(right-left)*3/4-28;
        struct TextExtent q=wrapped_text_size(0,0,question_width,heard,1,0,0,question_font);
        int question_height=*heard ? q.height+18 : 0;
        int reply_height=rich_message(&response,0,0,reply_width,0,0,font,false);
        int gap=question_height && reply_height ? 20 : 0;
        int total=question_height+gap+reply_height;
        home_position(total,hi-lo);
        int y=lo-response_scroll;
        rect(left,top+HOME_CLEAR_SIZE/2,right-left-HOME_CLEAR_SIZE-8,1,LINE);
        home_clear_icon();
        canvas_viewport(0,0,left,lo,right-left,hi-lo);
        if (*heard) {
            int bubble=right-q.width-29;
            rounded_box(bubble,y,q.width+24,question_height,16,TINT);
            wrapped_text_size(bubble+12,y+10,question_width,heard,lo-question_font,hi+question_font,INK,question_font);
        }
        y+=question_height+gap;
        if (reply_height) {
#ifdef AGENTICOS_LINUX
            linux_icon(IC_CHAT,left+2,y+5,27,ACCENT,0);
#else
            rounded_box(left+2,y+5,26,20,8,0x1649e8);
#endif
            rich_message(&response,reply_left,y,reply_width,lo,hi,font,false);
        }
        canvas_viewport(0,0,0,0,0,0);
        home_scroll_bar(right-4,lo,hi-lo,total,false);
        status_x=reply_left;
        status_y=clamp(y+reply_height+10,lo,bottom-23);
    } else {
        status_y=height/2+12;
        home_wave(width/2-15,status_y-26,recording ? home_visual_level() : 0,ACCENT);
    }
    char progress[192];
    const char *status=NULL;
    if (recording) status=tr(T_home_listening);
    else if (busy || *tool_activity || status_id != T_ready) status=work_status(progress,sizeof progress);
    else if (home_playing) status=tr(T_home_playing);
    else if (!home_reading()) status=tr(T_home_start);
    if (status) {
        if (!home_reading()) status_x=clamp((width-text_width(status))/2,left,right);
        else if (home_playing || recording) {
            home_wave(status_x,status_y+8,recording ? home_visual_level() : 0,ACCENT);
            status_x+=44;
        }
#ifdef AGENTICOS_LINUX
        if (busy && !recording) {
            linux_activity(status_x,status_y-2,ACCENT);
            status_x+=ACTIVITY_SIZE+ACTIVITY_GAP;
        }
#endif
        label(status_x,status_y,status,DIM,1,right-8);
    }
    int x=home_button_x(HOME_MIC)-12,y=home_button_y()-8;
    rounded_box(x,y,HOME_BUTTON*3+2*HOME_GAP+24,HOME_BUTTON+16,32,PAPER);
}
static void home_draw(void) {
    if (home_classic()) home_draw_classic();
    else if (home_ribbon()) home_draw_ribbon();
    else home_draw_large_text();
    home_icon(HOME_MIC);
    if (!home_dark()) home_icon(HOME_SPEAKER);
#ifdef AGENTICOS_LINUX
    if (reply_question_can_reveal()) control_icon_action(home_question_box(),IC_CHAT,T_reply_question_title,false);
#endif
}
#ifdef AGENTICOS_LINUX
static char agent_input[DRAFT];
static bool agent_focused(void) {
    return desktop_official_agent() && window_focus()==WIN_NONE && !windows_desktop_showing();
}
static void agent_flush_input(void) {
    if (!*agent_input) return;
    terminal_agent_text(agent_input,false);
    agent_input[0]=0;
}
#endif
static char *editor(void) {
#ifdef AGENTICOS_LINUX
    if (agent_focused()) return agent_input;
    if (window_focus()==WIN_MEMORY && memory_view_editor()) return memory_view_editor();
    if (window_focus()==WIN_DESKTOP_NAME) return shell_desktop_name_editor();
    if (window_focus()==WIN_THREAD_OPTIONS && thread_options_editor()) return thread_options_editor();
    if (window_focus()==WIN_QUICK_LAUNCH) return quick_launch_editor();
    if (window_focus()==WIN_INPUT && linux_keyboard_editor()) return linux_keyboard_editor();
    if (window_focus()==WIN_CLIPBOARD_HISTORY && clipboard_view_editor()) return clipboard_view_editor();
    if (window_focus()==WIN_CHARACTERS) return character_view_query();
    if (window_focus()==WIN_FILES && files_editor()) return files_editor();
    if (window_focus()==WIN_VIDEO && video_view_editor()) return video_view_editor();
    if (window_focus()==WIN_MEDIA && media_view_editor()) return media_view_editor();
    if (window_focus()==WIN_FILE_PICKER && file_picker_editor()) return file_picker_editor();
    if (window_focus()==WIN_PLANS && plan_editor()) return plan_editor();
    if (window_focus()==WIN_FOLLOWUPS) return followup_view.input;
    if (window_focus()==WIN_REPLY_QUESTION && reply_question_editor()) return reply_question_editor();
    if (window_focus()==WIN_TIME && clock_timer_editor()) return clock_timer_editor();
    if (window_focus()==WIN_MONITOR && monitor_search_editor()) return monitor_search_editor();
    if (window_focus()==WIN_GIT_STATUS && git_view_editor()) return git_view_editor();
    if (window_focus()==WIN_HARDWARE && hardware_search_editor()) return hardware_search_editor();
    if (window_focus()==WIN_WIFI && linux_network_name_editor()) return linux_network_name_editor();
    if (window_focus()==WIN_TOOL_LOG && tool_log_editor()) return tool_log_editor();
    if (window_focus()==WIN_APPS && app_search_editor()) return app_search_editor();
    if (window_focus()==WIN_TERMINAL && terminal_input_editor()) return terminal_input_editor();
#endif
#ifdef AGENTICOS_LINUX
    if (linux_edit_target() == 2)
        return console_input();
    if (linux_edit_target() == 1 && app_opened())
        return app_input();
#endif
    return console ? console_input() : (apps && app_opened() ? app_input() : draft);
}
#ifdef AGENTICOS_LINUX
static bool chat_branch_available(void) {
    return chat_branch.revision && !chat_branch.pending && online && !busy && !recording &&
           !mode_menu && !*deleting_id && desktop_conversation_search_allowed();
}
static void chat_page_request(enum ChatPageDirection direction) {
    if (!chat_branch_available() || chat_paging.pending ||
        windows_adjusting() || shell_menu_active() || linux_context_menu_active()) return;
    if (direction == CHAT_PAGE_LATEST && chat_history_page && !chat_paging.newer) {
        send_frame(APP_LAUNCHER_FRAME,"chat-latest");
    } else {
        if (direction == CHAT_PAGE_OLDER ? !chat_paging.older : !chat_paging.newer) return;
        static const char *const directions[] = {"older","newer","latest"};
        char request[sizeof active+44];
        snprintf(request,sizeof request,"chat-page\t%s\t%u\t%s",active,chat_branch.revision,directions[direction]);
        send_frame(APP_LAUNCHER_FRAME,request);
    }
    chat_paging.pending = chat_branch.revision;
    chat_paging.sent = hal.millis();
    dirty = true;
}

static bool chat_is_framed(struct DockWorkspace area) {
    return desktop_agent() && !apps && !console && area.w >= 720 && area.h >= 440;
}
bool desktop_chat_framed(void) { return chat_is_framed(shell_dock_workspace(width,height)); }
struct DockWorkspace desktop_chat_workspace(int w,int h) {
    struct DockWorkspace area = shell_dock_workspace(w,h);
    if (chat_is_framed(area)) {
        int inset = area.w<1000 ? 8 : (area.w-clamp(area.w*91/100,900,1520))/2;
        int top = area.h<560 ? 6 : clamp(area.h/30,16,38);
        area = windows_chat_area((struct DockWorkspace){
            area.x+inset-2,area.y+top,area.w-2*inset+4,area.h-2*top+4
        });
    }
    return area;
}
int agent_sidebar_width(int w) {
    return apps || console ? SIDE : clamp(w*27/100,SIDE,400);
}
static bool chat_stacked_header(int w) { return w-agent_sidebar_width(w) < 530; }
static int chat_header_height(int w) { return CHAT_TOOL_ROW_HEIGHT+(chat_stacked_header(w) ? CHAT_STATUS_ROW_HEIGHT : 0); }
static struct ControlRect chat_right_tool(int right,int slot) {
    return control_quick_button(right-CONTROL_QUICK_WIDTH-slot*(CONTROL_QUICK_WIDTH+CONTROL_QUICK_GAP),
                                chat_header_height(right+24)-CHAT_TOOL_INSET_Y-CONTROL_QUICK_HEIGHT);
}
enum ChatTool { CHAT_EXPORT, CHAT_BRANCH, CHAT_DOWN, CHAT_UP, CHAT_STRENGTH, CHAT_VOICE, CHAT_TOOL_COUNT, CHAT_SIZE, CHAT_EFFORT };
struct ChatToolbar { struct ControlRect box[CHAT_TOOL_COUNT]; int left, strength; };
static bool chat_export_visible(void);
static int chat_image_strength(const char **description);
static const char *chat_image_ratio(void);
static int chat_keep_flags(void);
static const char *const effort_keys[] = {"auto","none","on","low","medium","high","xhigh"};
static const unsigned effort_titles[] = {T_display_text_auto,T_chat_effort_none,T_chat_effort_on,
    T_chat_effort_low,T_chat_effort_medium,T_chat_effort_high,T_chat_effort_xhigh};
static int effort_rows[sizeof effort_keys/sizeof *effort_keys], effort_count=1, effort_selection;
int chat_effort_count(void) { return effort_count; }
unsigned chat_effort_caption(int row) {
    return row>=0 && row<effort_count ? effort_titles[effort_rows[row]] : T_display_text_auto;
}
bool chat_effort_selected(int row) { return row==effort_selection; }
void chat_effort_choose(int row) {
    if (row>=0 && row<effort_count) effort_selection=row;
}
static void chat_efforts(const char *list) {
    linux_close_chat_choices();
    int previous=effort_rows[effort_selection];
    effort_count=1;
    effort_selection=0;
    for (unsigned i=1;i<sizeof effort_keys/sizeof *effort_keys;++i) {
        for (const char *p=list;*p=='\t';) {
            ++p;
            size_t len=strcspn(p,"\t");
            if (strlen(effort_keys[i])==len && !memcmp(p,effort_keys[i],len)) {
                if ((int)i==previous) effort_selection=effort_count;
                effort_rows[effort_count++]=(int)i;
                break;
            }
            p+=len;
        }
    }
}
struct ChatModel {
    char name[64],efforts[64];
    bool edit_only,auto_edit;
};
struct ModelList {
    struct ChatModel items[CHAT_CHOICE_LIMIT-1];
    int count;
};
static struct ModelList dialogue_models,picture_models;
static char picture_default[64],dialogue_target[64],default_efforts[64];
static void chat_model_list(struct ModelList *list,const char *text) {
    linux_close_chat_choices();
    list->count=0;
    while (*text=='\t' && list->count<CHAT_CHOICE_LIMIT-1) {
        ++text;
        size_t len=strcspn(text,"\t"), n=strcspn(text,",\t");
        if (n && n<sizeof list->items[0].name && len-n<sizeof list->items[0].efforts) {
            struct ChatModel *m=&list->items[list->count++];
            memcpy(m->name,text,n);
            m->name[n]=0;
            memcpy(m->efforts,text+n,len-n);
            m->efforts[len-n]=0;
            m->auto_edit=same(m->efforts,",edit-auto");
            m->edit_only=m->auto_edit || same(m->efforts,",edit");
            for (char *p=m->efforts;*p;++p) if (*p==',') *p='\t';
        }
        text+=len;
    }
    if (list==&dialogue_models && *dialogue_target) {
        for (int i=0;i<list->count;++i) {
            if (!same(list->items[i].name,dialogue_target)) continue;
            chat_efforts(list->items[i].efforts);
            return;
        }
        dialogue_target[0]=0;
        chat_efforts(default_efforts);
    }
}
static const char *chat_picture_model(void);
static bool chat_instruction_edit(void);
static void chat_model_menu(int x,int y);
static bool chat_image_prompt(const char *s);
static struct ChatToolbar chat_toolbar(int right) {
    bool image = online && !busy && !recording && !*answer_id && !*deleting_id && !chat_branch.pending;
    struct ChatToolbar result = {.left=right};
    if (image && !*composing) result.strength = chat_image_strength(NULL);
    const bool visible[] = {chat_export_visible(),count && (chat_branch_available() || chat_branch.pending),
                            chat_history_overflow,chat_history_overflow,
                            result.strength>0 && !chat_instruction_edit(),
                            image};
    for (int i=0; i<CHAT_TOOL_COUNT; ++i) {
        if (!visible[i]) continue;
        struct ControlRect box = chat_right_tool(right,0);
        if (i == CHAT_STRENGTH) box.w = 64;
        box.x = result.left-box.w-(result.left==right ? 0 : CONTROL_QUICK_GAP);
        if (i >= CHAT_STRENGTH) {
            int w = right+24;
            int left = agent_sidebar_width(w)+24+(chat_stacked_header(w) ? 0 : 138);
            if (box.x < left) continue;
        }
        result.box[i] = box;
        result.left = result.box[i].x;
    }
    return result;
}
static struct ControlRect chat_branch_button(int right) { return chat_toolbar(right).box[CHAT_BRANCH]; }
static struct ControlRect chat_scroll_button(int right,bool down) { return chat_toolbar(right).box[down ? CHAT_DOWN : CHAT_UP]; }
static bool reply_queue_supported;
enum { REPLY_QUEUE_WIDTH = 36 };
struct ReplyControls {
    struct ControlRect resume, queue, trace;
    struct ControlRect history[CHAT_PAGE_DIRECTIONS];
    size_t message;
    int status_end;
};
static struct ReplyControls chat_reply_controls(int left,int right,int bottom) {
    struct ReplyControls controls = {0};
    bool pending_reply = reply_queue_visible();
    bool older = chat_branch.revision && chat_paging.older;
    bool newer = chat_branch.revision && chat_paging.newer;
    int pages = (older+newer)*(REPLY_QUEUE_WIDTH+CONTROL_QUICK_GAP);
    if (pending_reply && count && history[count-1].role == 'u' &&
        chat_branch.trace[count-1] && chat_branch_available())
        controls.message = chat_branch.index[count-1];
    bool latest = chat_history_page && !details;
    if (resume_available() || latest) {
        int additional = pages + ((pending_reply && reply_queue_supported) + (controls.message != 0)) *
                         (REPLY_QUEUE_WIDTH+CONTROL_QUICK_GAP);
        int w = right-left < RESUME_WIDTH+additional+24 ? REPLY_QUEUE_WIDTH : RESUME_WIDTH;
        struct ControlRect box = {right-w,bottom-2,w,32};
        if (latest) controls.history[CHAT_PAGE_LATEST] = box;
        else controls.resume = box;
        right = box.x-CONTROL_QUICK_GAP;
    }
    if (pending_reply && reply_queue_supported) {
        controls.queue = (struct ControlRect){right-REPLY_QUEUE_WIDTH,bottom-2,REPLY_QUEUE_WIDTH,32};
        right = controls.queue.x-CONTROL_QUICK_GAP;
    }
    if (controls.message) {
        controls.trace = (struct ControlRect){right-REPLY_QUEUE_WIDTH,bottom-2,REPLY_QUEUE_WIDTH,32};
        right = controls.trace.x-CONTROL_QUICK_GAP;
    }
    for (int i=CHAT_PAGE_NEWER; i>=CHAT_PAGE_OLDER; --i) {
        if (i == CHAT_PAGE_OLDER ? !older : !newer) continue;
        right -= REPLY_QUEUE_WIDTH;
        controls.history[i] = (struct ControlRect){right,bottom-2,REPLY_QUEUE_WIDTH,32};
        right -= CONTROL_QUICK_GAP;
    }
    controls.status_end = right;
    return controls;
}
static const RichMessage *chat_copyable_reply(void) {
    if (!desktop_agent() || apps || console || details || busy || stream || *deleting_id || !*active)
        return NULL;
    for (int index = count-1; index >= 0; --index)
        if (history[index].role == 'a' && history[index].reply.first)
            return &history[index].reply;
    return NULL;
}
static bool chat_copy_rich(const RichMessage *reply,const char *success) {
    if (!reply || reply->incomplete) { set_status("chat_copy_unavailable"); return false; }
    char text[CLIPBOARD_CAPACITY];
    size_t used = 0;
    for (const RichBlock *block = reply->first; block; block = block->next) {
        if ((size_t)block->used >= sizeof text-used) {
            set_status("chat_copy_too_long");
            memset(text,0,used);
            return false;
        }
        memcpy(text+used,block->text,(size_t)block->used);
        used += (size_t)block->used;
    }
    text[used] = 0;
    bool ok=clipboard_copy(text);
    set_status(ok ? success : "chat_copy_unavailable");
    memset(text,0,used);
    return ok;
}
static void chat_copy_reply(void) {
    chat_copy_rich(chat_copyable_reply(),"chat_copy_done");
}
static bool chat_can_copy_message(int i) {
    if (!desktop_agent() || apps || console || details || *deleting_id || !*active || i<0 || i>=count) return false;
    if (history[i].role=='u') return history[i].text[0]!=0;
    return history[i].role=='a' && !(stream && i==count-1) && history[i].reply.first && !history[i].reply.incomplete;
}
static const char *chat_image_body(const char *s,bool *edit);
static const char *chat_prompt_text(const char *message);
static const char *chat_image_response(int i) {
    if (history[i].role!='a' || !chat_branch.revision || chat_branch.images[i].parts!=CHAT_IMAGE_PARTS)
        return NULL;
    bool edit=false;
    if (i>0 && history[i-1].role=='u') chat_image_body(history[i-1].text,&edit);
    if (strstr(history[i].text," · edit-check=color_unconfirmed · ")) return tr(T_chat_color_unconfirmed);
    if (strstr(history[i].text," · face-mask=0 · PNG")) {
        static const char *notice[]={"Edited without a mask. No face detected.",
            "已完成改圖。未偵測到臉部，未套用遮罩。","顔を検出できず、マスクなしで編集しました。","얼굴을 감지하지 못해 마스크 없이 편집했습니다."};
        return notice[lang];
    }
    return tr(edit ? T_chat_edited : T_chat_generated);
}
static bool chat_copy_message(int i) {
    if (!chat_can_copy_message(i)) return false;
    const char *plain=history[i].role=='u' ? chat_prompt_text(history[i].text) : chat_image_response(i);
    if (!plain) return chat_copy_rich(&history[i].reply,"chat_message_copied");
    bool ok=clipboard_copy(plain);
    set_status(ok ? "chat_message_copied" : "chat_copy_unavailable");
    return ok;
}
#include "../linux/chat-web/transcript.inc"
static struct ControlRect chat_origin_button(int left,int bottom) {
    return (struct ControlRect){left,bottom-2,text_width(tr(T_chat_branch_origin))+28,32};
}
static void chat_branch_request(const char *action,size_t message) {
    bool origin = same(action,"origin");
    if (!chat_branch_available() || chat_paging.pending || (origin ? !chat_branch.origin : !count)) return;
    if (!++thread_edit_nonce) ++thread_edit_nonce;
    chat_branch.pending = thread_edit_nonce;
    chat_branch.sent = hal.millis();
    char request[100];
    if (message) {
        snprintf(request,sizeof request,"%u\t%s\t%s\t%u:%zu",chat_branch.pending,active,action,
                 chat_branch.revision,message);
    } else {
        snprintf(request,sizeof request,"%u\t%s\t%s\t%u",chat_branch.pending,active,
                 action,chat_branch.revision);
    }
    set_status("chat_branch_waiting");
    send_frame(CONVERSATION_EDIT_FRAME,request);
}
enum { FILE_CHIP_H = 34, FILE_CHIP_GAP = 6 };
static void draw_file_chip(struct ChatFileChip *chip,int x,int y,int right) {
    char more[32] = "";
    if (chip->total > 1) snprintf(more,sizeof more,"+%zu",chip->total-1);
    int more_width = *more ? text_width(more)+10 : 0;
    int minimum = more_width+48;
    if (right-x < minimum) return;
    int width = clamp(text_width(chip->name)+more_width+46,minimum,right-x);
    chip->hit = (struct ControlRect){x,y,width,FILE_CHIP_H};
    control_row(x,y,width,FILE_CHIP_H,false);
    linux_icon(IC_FILE,x+9,y+8,18,ACCENT,0);
    row_label(x+34,y,width-more_width-44,FILE_CHIP_H,chip->name,INK,1,false);
    if (more_width) row_label(x+width-more_width-8,y,more_width,FILE_CHIP_H,more,DIM,1,true);
    control_hint(chip->hit,T_chat_outputs);
}
#endif
#ifdef AGENTICOS_LINUX
static void chat_avatar(int x,int y,int size,bool user);
#endif
static void draw_history(int left, int top, int right, int bottom) {
    enum { PAD_X = 12, PAD_Y = 6, MESSAGE_GAP = 14, COPY_SIZE = 26 };
    struct TextExtent body[HISTORY];
    const char *plain[HISTORY];
    int pane_width = right - left;
    int user_limit = pane_width * 3 / 4 - 2 * PAD_X;
    int avatar_space = 0, agent_padding = 0, agent_trailing = 0;
    int body_font = RICH_BODY;
#ifdef AGENTICOS_LINUX
    body_font = 18;
#endif
    int font = body_font;
#ifdef AGENTICOS_LINUX
    font = linux_font_pixels(body_font);
    bool message_actions = chat_branch_available();
    avatar_space = pane_width >= 300 ? 38 : 0;
    agent_padding = PAD_X;
    agent_trailing = pane_width >= 480 ? pane_width/10 : 0;
    user_limit = clamp(user_limit-avatar_space,48,pane_width-2*PAD_X);
#endif
    int agent_width = pane_width-avatar_space-2*agent_padding-agent_trailing;
    int role_height = (font > RICH_BODY ? font : RICH_BODY)+7;
    bool cache_user_size = false;
#ifdef AGENTICOS_LINUX
    cache_user_size = linux_host_fullscreen_supported();
#endif
    int total = 0;
    for (int i = 0; i < count; i++) {
        bool user = history[i].role == 'u';
        int limit = user ? user_limit : agent_width;
        plain[i] = user ? history[i].text : NULL;
#ifdef AGENTICOS_LINUX
        plain[i] = user ? chat_prompt_text(history[i].text) : chat_image_response(i);
#endif
        /* 已送出的提問內容固定。只保留尺寸，避免歷史紀錄搬移時留下文字指標。 */
        if ((user && !cache_user_size) || history[i].measured_plain != (plain[i]!=NULL) || history[i].measured_width != limit ||
            history[i].measured_lang != lang || history[i].measured_font != font || limit <= 0) {
            if (plain[i]) {
                struct TextExtent size = wrapped_text_size(0,0,limit,plain[i],1,0,INK,body_font);
                history[i].measured_text_width = size.width;
                history[i].measured_height = size.height;
            } else {
                history[i].measured_height = rich_message(&history[i].reply,0,0,limit,0,0,body_font,false);
            }
            history[i].measured_plain = plain[i]!=NULL;
            history[i].measured_width = limit;
            history[i].measured_lang = lang;
            history[i].measured_font = font;
        }
        body[i] = (struct TextExtent){.width = user ? history[i].measured_text_width : pane_width,
                                      .height = history[i].measured_height};
        total += role_height + body[i].height + (user || agent_padding ? 2 * PAD_Y : 0) + MESSAGE_GAP;
#ifdef AGENTICOS_LINUX
        if (chat_can_copy_message(i)) total += COPY_SIZE-MESSAGE_GAP+4;
        if (!user && chat_branch.revision && chat_branch.images[i].parts == CHAT_IMAGE_PARTS)
            total += CHAT_IMAGE_SIDE + FILE_CHIP_GAP;
        if (!user && chat_branch.revision && chat_branch.outputs[i].total) total += FILE_CHIP_H+FILE_CHIP_GAP;
#endif
    }
    bool show_preview = incomplete_reply.text.first && !busy && !chat_history_page;
    if (show_preview) {
        if (incomplete_reply.width != pane_width || incomplete_reply.language != lang ||
            incomplete_reply.font != font) {
            incomplete_reply.height = rich_message(&incomplete_reply.text,0,0,pane_width,0,0,body_font,false);
            incomplete_reply.width = pane_width;
            incomplete_reply.language = lang;
            incomplete_reply.font = font;
        }
        total += role_height+incomplete_reply.height+MESSAGE_GAP;
        if (incomplete_reply.truncated) total += role_height;
    }
    int excess = clamp(total - (bottom - top), 0, total);
#ifdef AGENTICOS_LINUX
    /* 往上翻閱時保持閱讀位置，串流新增的行數只改變離底端的距離。 */
    if (scroll > 0 && excess > chat_scroll_max)
        scroll += excess - chat_scroll_max;
    chat_scroll_max = excess;
    chat_scroll_top = top;
    chat_scroll_bottom = bottom;
    if (chat_paging.top) {
        scroll = excess;
        chat_paging.top = false;
    }
#endif
    scroll = clamp(scroll, 0, excess);
    int y = top - excess + scroll;
    canvas_viewport(0, 0, left, top, pane_width, bottom - top);
    for (int i = 0; i < count; i++) {
        bool user = history[i].role == 'u';
        int box_y = y + role_height;
        int box_h = body[i].height + (user || agent_padding ? 2 * PAD_Y : 0);
        if (y < bottom && box_y + box_h > top) {
            int text_x = left, text_y = box_y;
            int box_w = user ? body[i].width+2*PAD_X : agent_width+2*agent_padding;
#ifdef AGENTICOS_LINUX
            if (user) box_w = clamp(box_w,text_width(tr(T_you))+2*PAD_X,pane_width-avatar_space);
#endif
            int box_x = user ? right-avatar_space-box_w : left+avatar_space;
#ifdef AGENTICOS_LINUX
            /* 角色標示跟著對話卡片捲動，點擊範圍只包含這一則訊息。 */
            if (avatar_space)
                chat_avatar(user ? right-30 : left,y+2,30,user);
            int radius = theme_drawing_spec(theme_drawing()).window_radius;
            int card_height = role_height + box_h;
            if (linux_host_fullscreen_supported()) {
                /* 內層會填滿直邊之間的內容區，底層只需畫邊框並保留四角的混色。 */
                struct ControlRect opaque = {box_x+1,y+radius,box_w-2,card_height-2*radius};
                rounded_behind(box_x,y,box_w,card_height,radius,LINE,&opaque);
            } else {
                rounded_box(box_x,y,box_w,card_height,radius,LINE);
            }
            rounded_box(box_x+1,y+1,box_w-2,card_height-2,radius-1,user ? CHAT_USER_SURFACE : PAPER);
            text_x = box_x+PAD_X;
            text_y = box_y+PAD_Y;
            int role_x = user ? box_x+box_w-PAD_X-text_width(tr(T_you)) : text_x;
            row_label(role_x,y+4,box_x+box_w-PAD_X-role_x,role_height,tr(user ? T_you : T_agent),user ? DIM : ACCENT,1,false);
            if (chat_read.unread && chat_read.first && chat_read.first == chat_branch.index[i]) {
                const char *unread = tr(T_chat_unread);
                int extent = text_width(unread);
                if (box_w > 2*PAD_X+extent+text_width(tr(T_agent))+20)
                    row_label(user ? text_x : box_x+box_w-PAD_X-extent,y+4,extent,role_height,unread,ACCENT,1,false);
            }
            if (message_actions && chat_branch.index[i]) {
                int first = y > top ? y : top;
                int last = box_y+box_h < bottom ? box_y+box_h : bottom;
                chat_branch.message_region[i] = (struct ControlRect){box_x,first,box_w,last-first};
            }
#else
            if (user) {
                right_label(left,y,right,tr(T_you),ACCENT);
                rounded_box(box_x,box_y,box_w,box_h,12,TINT);
                text_x = box_x+PAD_X;
                text_y += PAD_Y;
            } else label(left,y,tr(T_agent),ACCENT,1,right);
#endif
            if (plain[i])
                wrapped_text_size(text_x,text_y,user ? user_limit : agent_width,plain[i],top-20,bottom+20,INK,body_font);
            else
                rich_message(&history[i].reply,text_x,text_y,agent_width,top,bottom,body_font,false);
        }
        y = box_y + box_h;
#ifdef AGENTICOS_LINUX
        struct ChatImage *picture = &chat_branch.images[i];
        if (!user && chat_branch.revision && picture->parts == CHAT_IMAGE_PARTS) {
            y += FILE_CHIP_GAP;
            int start = y < top ? top-y : 0;
            int stop = y+CHAT_IMAGE_SIDE > bottom ? bottom-y : CHAT_IMAGE_SIDE;
            int span = agent_width < CHAT_IMAGE_SIDE ? agent_width : CHAT_IMAGE_SIDE;
            if (stop > start && span > 0 && message_actions && picture->path[0]) {
                picture->hit = (struct ControlRect){left+avatar_space+agent_padding,y+start,span,stop-start};
                control_hint(picture->hit,T_files_open_with_preview);
                if (agent_width >= span+8+CONTROL_QUICK_WIDTH && stop-start >= CONTROL_QUICK_HEIGHT) {
                    picture->edit = control_quick_button(picture->hit.x+span+8,y+stop-CONTROL_QUICK_HEIGHT);
                    control_icon_action(picture->edit,IC_IMAGE,T_chat_start_edit_image,false);
                }
            }
            if (stop > start && span > 0)
                linux_image_blit_region(left+avatar_space+agent_padding,y+start,span,stop-start,
                    picture->pixels,CHAT_IMAGE_SIDE*CHAT_IMAGE_SIDE,start*CHAT_IMAGE_SIDE,CHAT_IMAGE_SIDE,false);
            y += CHAT_IMAGE_SIDE;
        }
        struct ChatFileChip *chip = &chat_branch.outputs[i];
        if (!user && chat_branch.revision && chip->total) {
            y += FILE_CHIP_GAP;
            if (message_actions && y >= top && y+FILE_CHIP_H <= bottom) draw_file_chip(chip,left+avatar_space,y,right-agent_trailing);
            y += FILE_CHIP_H;
        }
        if (chat_can_copy_message(i)) {
            int edge = right-(user ? avatar_space : agent_trailing);
            if (y+1>=top && y+1+COPY_SIZE<=bottom && edge-COPY_SIZE>=left) {
                struct ControlRect hit = {edge-COPY_SIZE,y+1,COPY_SIZE,COPY_SIZE};
                chat_branch.copy_region[i] = hit;
                control_hint(hit,T_chat_copy_message);
                linux_icon(IC_COPY,hit.x+5,hit.y+5,16,DIM,0);
            }
            y += COPY_SIZE-MESSAGE_GAP+4;
        }
#endif
        y += MESSAGE_GAP;
    }
    if (show_preview) {
        label(left,y,tr(T_reply_preview),DIM,1,right);
        y += role_height;
        if (incomplete_reply.truncated) {
            label(left,y,tr(T_reply_preview_limit),DIM,1,right);
            y += role_height;
        }
        rich_message(&incomplete_reply.text,left,y,pane_width,top,bottom,body_font,false);
    }
    canvas_viewport(0, 0, 0, 0, 0, 0);
    chat_history_overflow = excess > 0;
    if (chat_history_overflow) {
#ifdef AGENTICOS_LINUX
        int track = bottom - top;
        chat_bar = scroll_bar((struct ControlRect){right,top,18,track},total,
                              track > 0 ? (size_t)track : 0,excess-scroll);
        if (chat_bar.last) {
            struct ControlRect thumb = chat_bar.thumb;
            rounded_box(thumb.x+6,thumb.y,6,thumb.h,3,chat_bar_input.dragging ? ACCENT : 0x828e9e);
        }
#else
        button(right - 76, 12, 32, "^", false);
        button(right - 38, 12, 32, "v", false);
#endif
    }
}
#ifdef AGENTICOS_LINUX
/* 狀態列的透色只取桌面底色。浮動視窗、選單與 Dock 在取樣後繪製。 */
static uint32_t status_backdrop[MAX_W];
static void capture_status_backdrop(void) {
    static uint32_t previous[MAX_W];
    static int previous_width;
    const uint32_t *row = canvas;
    if (width <= 0) return;
    status_video_backdrop = linux_layer_dma() && wallpaper_video_owns_dma();
    if (status_video_backdrop) {
        previous_width = 0;
        return;
    }
    if (linux_host_fullscreen_supported()) {
        if (previous_width == width && same_pixels(previous,row,(unsigned)width)) return;
        // 圖層像素可在索引不變時更新。只重用完全由直接色值組成的背景列。
        previous_width = 0;
        if (layer_prefix(row,(unsigned)width,GFX_LAYER_INDEX_COUNT) == (unsigned)width) {
            memcpy(previous,row,(size_t)width*sizeof(*row));
            previous_width = width;
        }
    } else previous_width = 0;
    bool remember = layer && layer == wallpaper_samples.pixels;
    for (int x=0; x<width; ++x) {
        uint32_t a = resolve_layer_color(row[clamp(x-5,0,width-1)],remember);
        uint32_t b = resolve_layer_color(row[clamp(x+5,0,width-1)],remember);
        status_backdrop[x] = (a & b)+(((a ^ b) & 0xfefefe) >> 1);
    }
}
void linux_status_background(int left,int right,unsigned rgb,uint8_t alpha) {
    left = clamp(left,0,width);
    right = clamp(right,left,width);
    if (left == right) return;
    uint32_t tint = color(rgb);
    if (status_video_backdrop) {
        uint32_t value = blend_color(0,tint,alpha);
        for (int x=left; x<right; ++x) canvas[x] = value;
    } else {
        for (int x=left; x<right; ++x)
            canvas[x] = blend_color(0xff000000u|status_backdrop[x],tint,alpha);
    }
    for (unsigned y=1; y<LINUX_STATUS_HEIGHT; ++y)
        memcpy(canvas+(size_t)y*display->stride+left,canvas+left,(size_t)(right-left)*sizeof(*canvas));
}
static void paint_status_bar(unsigned parts) {
    uint32_t *saved_canvas = canvas;
    drawing_bar = true;
    canvas = display->pixels;
    linux_status_draw(width,parts);
    drawing_bar = false;
    canvas = saved_canvas;
    status_edge_end = edge_count;
}
static void draw_status_bar(void) {
    status_edge_first = edge_count;
    paint_status_bar(STATUS_ALL);
}

static unsigned status_bar_updates(void) {
    unsigned parts = status_dirty;
    status_dirty = 0;
    if (!parts || dirty || !desktop_bar_height || window_fullscreen_id() != WIN_NONE ||
        screen_guard_active() || power_waiting()) return 0;
    /* 偶爾有局部視窗重繪在狀態列之後加入輪廓，這時重新建立整份索引。 */
    if (edge_count != status_edge_end) {
        dirty = true;
        return 0;
    }
    return parts;
}

static bool status_edge_changes(unsigned x,const struct DamageRegions *areas) {
    for (unsigned i=0; i<areas->count; ++i) {
        const struct Region *area = &areas->areas[i];
        if (x >= area->x && x-area->x < area->w) return true;
    }
    return false;
}

static unsigned status_edge_split(unsigned parts,const struct DamageRegions *areas) {
    if (parts & STATUS_ALL) return status_edge_first;
    /* 將待重畫的輪廓移至尾端，保留其他圖示和工作區的輪廓。 */
    unsigned first = status_edge_first, end = status_edge_end;
    while (first < end) {
        if (!status_edge_changes(edges[first].x,areas)) { ++first; continue; }
        if (status_edge_changes(edges[end-1].x,areas)) { --end; continue; }
        --end;
        struct EdgePixel a = edges[first], b = edges[end];
        uint32_t *a_slot = edge_slot(a.x,a.y,false), *b_slot = edge_slot(b.x,b.y,false);
        if (a_slot && *a_slot == first+1) *a_slot = end+1;
        if (b_slot && *b_slot == end+1) *b_slot = first+1;
        edges[first++] = b;
        edges[end] = a;
    }
    return first;
}

static void refresh_status_bar(unsigned parts,const struct DamageRegions *areas,unsigned first) {
    drawing_bar = true;
    for (unsigned i=0; i<areas->count; ++i) {
        const struct Region *area = &areas->areas[i];
        forget_edges(area->x,0,area->x+area->w,LINUX_STATUS_HEIGHT);
    }
    drawing_bar = false;
    edge_count = first;
    paint_status_bar(parts);
}

static bool chat_export_visible(void) {
    return desktop_agent() && !apps && !console && online && *active && count;
}

static bool chat_export_current(void) {
    return same(chat_export.thread,active);
}

static struct ControlRect chat_export_folder_box(int height) {
    return control_quick_button(14,height-CONVERSATION_EXPORT_BOTTOM);
}

static void chat_export_draw(int right,int height) {
    if (!chat_export_visible()) return;
    struct ControlRect export = chat_right_tool(right,0);
    struct ControlRect folder = chat_export_folder_box(height);
    bool current = chat_export_current();
    if (chat_export.waiting) {
        control_face(export.x,export.y,export.w,export.h,false);
        linux_activity(export.x+(export.w-ACTIVITY_SIZE)/2,export.y+(export.h-ACTIVITY_SIZE)/2,ACCENT);
        control_hint(export,T_plan_report_saving);
    } else control_icon_action(export,IC_UPLOAD,T_conversation_export,false);
    if (current && *chat_export.folder) {
        control_icon_action(folder,IC_FOLDER,T_plan_report_folder,false);
        label(16,folder.y+41,tr(T_conversation_export_saved),DIM,1,SIDE-12);
    } else if (current && chat_export.failed) {
        label(16,folder.y+41,tr(T_conversation_export_failed),DIM,1,SIDE-12);
    }
}

static bool chat_export_tap(int x,int y,int right,int height) {
    if (!chat_export_visible()) return false;
    if (control_contains(chat_export_folder_box(height),x,y) && chat_export_current() && *chat_export.folder) {
        files_open_directory(chat_export.folder);
        return true;
    }
    if (!control_contains(chat_right_tool(right,0),x,y)) return false;
    if (chat_export.waiting || busy) return true;
    if (!++chat_export.nonce) ++chat_export.nonce;
    copy(chat_export.thread,sizeof chat_export.thread,active);
    chat_export.folder[0] = 0;
    chat_export.failed = false;
    chat_export.sent = hal.millis();
    chat_export.waiting = true;
    char request[sizeof active+16];
    snprintf(request,sizeof request,"%u\t%s",chat_export.nonce,active);
    send_frame(CONVERSATION_EXPORT_FRAME,request);
    return true;
}

static void chat_export_frame(const char *text) {
    unsigned nonce;
    int used = 0;
    if (!chat_export.waiting || sscanf(text,"%u%n",&nonce,&used) != 1 ||
        nonce != chat_export.nonce || text[used] != '\t')
        return;
    const char *reply = text+used+1;
    chat_export.waiting = false;
    chat_export.failed = true;
    if (reply[0] != 's' || reply[1] != '\t' || reply[2] != '/') return;
    const char *path = reply+2, *last = strrchr(path,'/');
    if (!last || last == path || !last[1] || strpbrk(path,"\r\n\t") ||
        (size_t)(last-path) >= sizeof chat_export.folder)
        return;
    memcpy(chat_export.folder,path,(size_t)(last-path));
    chat_export.folder[last-path] = 0;
    chat_export.failed = false;
}

static int thread_row_at(int x,int y,int width,int height) {
    if (x < 10 || x >= agent_sidebar_width(width)-10 || y < THREAD_LIST_Y || y >= height-SIDE_BOTTOM) return -1;
    int row = (y-THREAD_LIST_Y)/THREAD_PITCH;
    return row < thread_count && THREAD_LIST_Y+THREAD_PITCH*(row+1) <= height-SIDE_BOTTOM ? row : -1;
}
void thread_options_close(void) {
    memset(&thread_options,0,sizeof thread_options);
}
static struct ControlRect thread_options_box(int side,int y);
static bool open_thread_menu(int row,bool quick) {
    if (thread_options.pending) return false;
    if (row < 0 || row >= thread_count || !thread_edit_available || !online || busy || !desktop_agent()) return false;
    desktop_commit_input();
    desktop_discard_input();
    thread_options_close();
    copy(thread_options.id,sizeof thread_options.id,threads[row].id);
    copy(thread_options.title,sizeof thread_options.title,threads[row].title);
    thread_options.pinned = threads[row].pinned;
    thread_options.read = threads[row].read;
    // 選單開啟時固定動作順序，避免背景回報能力後按到別的項目。
    thread_options.archive = archive_search_available;
    thread_options.compact = context_compaction_available;
    thread_options.auto_known = threads[row].auto_known;
    thread_options.auto_context = threads[row].auto_context;
    struct DockWorkspace area = desktop_chat_workspace(width,height);
    struct ControlRect box = thread_options_box(agent_sidebar_width(area.w),THREAD_LIST_Y+row*THREAD_PITCH);
    thread_options.quick = quick;
    return linux_thread_menu(area.x+box.x+(quick ? box.w : 0),area.y+box.y+box.h+4,width,height);
}
static bool open_thread_options(int row) {
    return open_thread_menu(row,false);
}
bool thread_menu_quick(void) {
    return thread_options.quick;
}
char *thread_options_editor(void) {
    return thread_options.renaming && !thread_options.pending ? thread_options.input : NULL;
}
static struct ControlRect thread_title_field(int w) { return (struct ControlRect){16,45,w-32,36}; }
static struct ControlRect thread_title_clear(int w) { return (struct ControlRect){w-53,45,37,36}; }
static struct ControlRect thread_option_row(int w,unsigned option) {
    return (struct ControlRect){16,46+(int)option*38,w-32,32};
}
enum ThreadAction { THREAD_RENAME, THREAD_PIN, THREAD_READ, THREAD_ARCHIVE, THREAD_COMPACT, THREAD_RESET_CONTEXT, THREAD_AUTO_CONTEXT, THREAD_DELETE,
                    THREAD_ACTIONS };
static unsigned thread_actions(enum ThreadAction actions[THREAD_ACTIONS]) {
    unsigned count = 0;
    actions[count++] = THREAD_RENAME;
    if (thread_options.quick) {
        actions[count++] = THREAD_DELETE;
        return count;
    }
    actions[count++] = THREAD_PIN;
    if (thread_options.read.known) actions[count++] = THREAD_READ;
    if (thread_options.archive) actions[count++] = THREAD_ARCHIVE;
    if (thread_options.compact) {
        actions[count++] = THREAD_COMPACT;
        actions[count++] = THREAD_RESET_CONTEXT;
        if (thread_options.auto_known) actions[count++] = THREAD_AUTO_CONTEXT;
    }
    actions[count++] = THREAD_DELETE;
    return count;
}
static struct ControlRect thread_title_action(int w,bool save) {
    return (struct ControlRect){save ? w-138 : 16,108,122,36};
}
bool thread_options_field_hit(int x,int y,int w) {
    return thread_options_editor() && control_contains(thread_title_field(w),x,y) &&
           (!*thread_options.input || !control_contains(thread_title_clear(w),x,y));
}
static void thread_options_submit(const char *op,const char *value) {
    if (!*thread_options.id || thread_options.pending || !online || busy) return;
    char request[208];
    if (!++thread_edit_nonce) ++thread_edit_nonce;
    thread_options.pending = thread_edit_nonce;
    thread_options.notice = 0;
    thread_options.sent = hal.millis();
    snprintf(request,sizeof request,"%u\t%s\t%s\t%s",thread_options.pending,thread_options.id,op,value);
    send_frame(CONVERSATION_EDIT_FRAME,request);
    dirty = true;
}
void thread_options_accept(void) {
    if (!thread_options_editor()) return;
    if (desktop_commit_input()) return;
    if (length(thread_options.input) > 128 || !thread_options.input[strspn(thread_options.input," ")]) {
        thread_options.notice = T_thread_title_invalid;
        dirty = true;
        return;
    }
    thread_options_submit("rename",thread_options.input);
}
static void thread_options_pick(unsigned option) {
    if (thread_options.pending) return;
    enum ThreadAction actions[THREAD_ACTIONS];
    if (option >= thread_actions(actions)) return;
    switch (actions[option]) {
    case THREAD_RENAME:
        thread_options.renaming = true;
        thread_options.notice = 0;
        copy(thread_options.input,sizeof thread_options.input,thread_options.title);
        input_caret_reset();
        break;
    case THREAD_PIN:
        thread_options_submit("pin",thread_options.pinned ? "0" : "1");
        break;
    case THREAD_READ: {
        char revision[16];
        snprintf(revision,sizeof revision,"%u",thread_options.read.revision);
        thread_options_submit(thread_options.read.unread ? "mark-read" : "mark-unread",revision);
        break;
    }
    case THREAD_ARCHIVE:
        thread_options_submit("archive","");
        break;
    case THREAD_COMPACT:
        thread_options_submit("compact","");
        break;
    case THREAD_RESET_CONTEXT:
        thread_options_submit("reset-context","");
        break;
    case THREAD_AUTO_CONTEXT:
        thread_options_submit("auto-context",thread_options.auto_context ? "0" : "1");
        break;
    case THREAD_DELETE:
        if (!online || busy) return;
        confirm_thread_delete(thread_options.id,thread_options.title);
        window_close(WIN_THREAD_OPTIONS);
        break;
    case THREAD_ACTIONS: break;
    }
    dirty = true;
}
int thread_menu_count(void) {
    enum ThreadAction actions[THREAD_ACTIONS];
    return (int)thread_actions(actions);
}
static enum ThreadAction thread_menu_action(unsigned row) {
    enum ThreadAction actions[THREAD_ACTIONS];
    return row < thread_actions(actions) ? actions[row] : THREAD_ACTIONS;
}
unsigned thread_menu_caption(int row) {
    const unsigned captions[] = {T_thread_rename,thread_options.pinned ? T_thread_unpin : T_thread_pin,
        thread_options.read.unread ? T_chat_mark_read : T_chat_mark_unread,
        T_thread_archive,T_context_compact,T_context_compact_clear,
        thread_options.auto_context ? T_context_auto_disable : T_context_auto_enable,T_delete_action,T_thread_options};
    if (thread_options.quick && !row) return T_chat_quick_rename;
    return captions[thread_menu_action(row)];
}
unsigned thread_menu_icon(int row) {
    const enum Icon icons[] = {IC_NEW,IC_PIN,thread_options.read.unread ? IC_CHECK : IC_CHAT,
                              IC_ARCHIVE,IC_LIST_VIEW,IC_RELOAD,thread_options.auto_context ? IC_CHECK : IC_CHAT,IC_DELETE,IC_CHAT};
    return icons[thread_menu_action(row)];
}
bool thread_menu_available(void) {
    if (!online || busy || !desktop_agent() || thread_options.pending || !thread_edit_available) return false;
    for (int i=0;i<thread_count;++i)
        if (same(threads[i].id,thread_options.id)) return true;
    return false;
}
void thread_menu_activate(int row) {
    if (!thread_menu_available() || thread_menu_action(row)==THREAD_ACTIONS) return;
    thread_options.selection = row;
    if (thread_menu_action(row)==THREAD_RENAME) window_open(WIN_THREAD_OPTIONS);
    thread_options_pick(row);
}
void thread_options_draw(int w,int h) {
    if (thread_options.renaming) {
        struct ControlRect field = thread_title_field(w), clear = thread_title_clear(w);
        bool focused = thread_options_editor() && window_focus() == WIN_THREAD_OPTIONS;
        label(16,17,tr(T_thread_title),DIM,1,w-16);
        control_field(field.x,field.y,field.w,field.h,focused);
        input_draw_line(field.x+9,field.y+10,*thread_options.input ? clear.x : field.x+field.w-8,
                        thread_options.input,tr(T_thread_title),focused);
        if (*thread_options.input && !thread_options.pending) {
            linux_icon(IC_CLOSE,clear.x+10,clear.y+10,16,DIM,0);
            control_hint(clear,T_hint_reset_field);
        }
        struct ControlRect back = thread_title_action(w,false), save = thread_title_action(w,true);
        button(back.x,back.y,back.w,tr(T_cancel_action),false);
        if (!thread_options.pending) button(save.x,save.y,save.w,tr(T_files_confirm),true);
    } else {
        label(16,17,*thread_options.title ? thread_options.title : tr(T_newchat),INK,1,w-16);
        enum ThreadAction actions[THREAD_ACTIONS];
        unsigned count = thread_actions(actions);
        for (unsigned i=0;i<count;++i) {
            struct ControlRect row = thread_option_row(w,i);
            bool selected = !thread_options.pending && i == thread_options.selection;
            control_row(row.x,row.y,row.w,row.h,selected);
            linux_icon(thread_menu_icon(i),row.x+10,row.y+(row.h-20)/2,20,selected ? ACCENT : DIM,0);
            row_label(row.x+40,row.y,row.w-49,row.h,tr(thread_menu_caption(i)),INK,1,false);
        }
    }
    int y = h-32;
    if (thread_options.pending) {
        linux_activity(16,y,ACCENT);
        label(42,y+3,tr(T_thread_saving),DIM,1,w-16);
    } else if (thread_options.notice) {
        label(16,y+3,tr(thread_options.notice),DIM,1,w-16);
    }
}
static void close_thread_rename(void) {
    desktop_discard_input();
    window_close(WIN_THREAD_OPTIONS);
}
void thread_options_tap(int x,int y,int w) {
    if (thread_options.pending) return;
    if (thread_options.renaming) {
        if (*thread_options.input && control_contains(thread_title_clear(w),x,y)) {
            thread_options.input[0] = 0;
            thread_options.notice = 0;
            desktop_discard_input();
        } else if (control_contains(thread_title_action(w,true),x,y)) thread_options_accept();
        else if (control_contains(thread_title_action(w,false),x,y)) close_thread_rename();
    } else {
        enum ThreadAction actions[THREAD_ACTIONS];
        unsigned count = thread_actions(actions);
        for (unsigned i=0;i<count;++i) {
            if (!control_contains(thread_option_row(w,i),x,y)) continue;
            thread_options.selection = i;
            thread_options_pick(i);
            break;
        }
    }
}
bool thread_options_key(unsigned key,bool down,bool reverse) {
    if (!down || thread_options.pending) return true;
    if (key == KEY_ESCAPE) {
        if (thread_options.renaming) close_thread_rename();
        else window_close(WIN_THREAD_OPTIONS);
    } else if (key == KEY_ENTER || key == KEY_KP_ENTER) {
        if (thread_options.renaming) thread_options_accept();
        else thread_options_pick(thread_options.selection);
    } else if (thread_options.renaming) {
        return key != KEY_BACKSPACE && key != KEY_TAB && text_key(key,false) < 32;
    } else if (key == KEY_UP || key == KEY_DOWN || key == KEY_TAB) {
        bool back = key == KEY_UP || (key == KEY_TAB && reverse);
        enum ThreadAction actions[THREAD_ACTIONS];
        unsigned count = thread_actions(actions);
        thread_options.selection = (thread_options.selection+(back ? count-1 : 1))%count;
        dirty = true;
    }
    return true;
}
static void thread_read_frame(const char *text,bool delivered) {
    const char *fields = strchr(text,'\t');
    size_t len = fields ? (size_t)(fields-text) : 0;
    if (!len || len >= sizeof active) return;
    char *end;
    if (fields[1] < '0' || fields[1] > '9') return;
    unsigned long revision = strtoul(fields+1,&end,10);
    if (*end != '\t' || revision > UINT32_MAX) return;
    const char *position = end+1;
    struct ChatReadState state = {.revision=(unsigned)revision,.known=true,.unread=!same(position,"-")};
    if (state.unread) {
        if (*position < '0' || *position > '9') return;
        unsigned long long index = strtoull(position,&end,10);
        if (*end || index > SIZE_MAX) return;
        state.first = (size_t)index;
    }
    bool current = strlen(active) == len && !memcmp(active,text,len);
    if (delivered) {
        if (current && state.unread && state.first && state.revision) delivered_read = state;
        return;
    }
    if (current) chat_read = state;
    for (int i=0;i<thread_count;++i)
        if (strlen(threads[i].id) == len && !memcmp(threads[i].id,text,len)) threads[i].read = state;
}

static void acknowledge_drawn_reply(void) {
    if (!delivered_read.known || !host_display_visible || !desktop_agent() ||
        window_focus() != WIN_NONE || screen_guard_active() || power_waiting() ||
        *deleting_id || !online || busy || count <= 0 || chat_branch.message_region[count-1].h <= 0) return;
    struct ChatReadState delivered = delivered_read;
    delivered_read = (struct ChatReadState){0};
    if (!chat_read.unread || chat_read.revision != delivered.revision || chat_read.first != delivered.first ||
        chat_branch.index[count-1] != delivered.first || history[count-1].role != 'a') return;
    char request[96];
    snprintf(request,sizeof request,"seen-reply\t%s\t%u\t%zu",active,delivered.revision,delivered.first);
    send_frame(CONVERSATION_EDIT_FRAME,request);
}

static void thread_options_frame(const char *text) {
    if (same(text,"ready")) {
        thread_edit_available = true;
        if (!dialogue_models.count && *dialogue_target) {
            dialogue_target[0]=0;
            chat_efforts(default_efforts);
        }
        return;
    }
    if (same(text,"parked-search")) { parked_reply_search_available = true; return; }
    if (same(text,"resume-search")) { pending_reply_search_available = true; return; }
    if (same(text,"archive-search")) { archive_search_available = true; return; }
    if (same(text,"context-compaction")) { context_compaction_available = true; return; }
    if (same(text,"reply-queue")) { reply_queue_supported = true; return; }
    if (!strncmp(text,"read-state\t",11)) { thread_read_frame(text+11,false); return; }
    if (!strncmp(text,"read-delivered\t",15)) { thread_read_frame(text+15,true); return; }
    bool automatic = same(text,"auto-context") || !strncmp(text,"auto-context\t",13);
    if (automatic || !strncmp(text,"pins\t",5)) {
        if (automatic) {
            for (int i=0;i<thread_count;++i) {
                threads[i].auto_known = true;
                threads[i].auto_context = false;
            }
        }
        const char *list = strchr(text,'\t');
        if (!list) return;
        for (const char *id=list+1; *id;) {
            size_t len = strcspn(id,"\t");
            for (int i=0;i<thread_count;++i)
                if (strlen(threads[i].id) == len && !strncmp(threads[i].id,id,len)) {
                    if (automatic) threads[i].auto_context = true;
                    else threads[i].pinned = true;
                }
            id += len;
            if (*id) ++id;
        }
        return;
    }
    unsigned nonce;
    int used = 0;
    if (!thread_options.pending || strncmp(text,"done\t",5) || sscanf(text+5,"%u%n",&nonce,&used) != 1 ||
        nonce != thread_options.pending || text[5+used] != '\t') return;
    const char *result = text+6+used;
    thread_options.pending = 0;
    if (same(result,"ok")) window_close(WIN_THREAD_OPTIONS);
    else thread_options.notice = same(result,"invalid") ? T_thread_title_invalid :
                                 same(result,"missing") || same(result,"chat_search_missing") ? T_chat_search_missing :
                                 same(result,"context_compact_empty") ? T_context_compact_empty :
                                 same(result,"context_compact_busy") ? T_context_compact_busy :
                                 same(result,"chat_read_conflict") ? T_chat_read_conflict :
                                 same(result,"needs_login") ? T_needs_login : T_thread_save_failed;
    if (thread_options.notice && !window_get(WIN_THREAD_OPTIONS)->open && desktop_agent())
        window_open(WIN_THREAD_OPTIONS);
}
static void chat_files_frame(const char *text) {
    char id[sizeof active];
    unsigned revision;
    int used = 0;
    if (sscanf(text,"%23[^\t]\t%u%n",id,&revision,&used) != 2 || text[used] != '\n' ||
        !same(id,active) || !revision || revision != chat_branch.revision) return;
    struct ChatFileChip chips[HISTORY] = {0};
    int row = 0;
    for (const char *entry=text+used+1; *entry;) {
        size_t index, total;
        if (sscanf(entry,"%zu%n",&index,&used) != 1 || entry[used] != '\t') return;
        entry += used+1;
        if (sscanf(entry,"%zu%n",&total,&used) != 1 || entry[used] != '\t' || !total) return;
        const char *name = entry+used+1, *end = strchr(name,'\n');
        if (!end || end == name || (size_t)(end-name) >= sizeof chips[0].name) return;
        for (const char *p=name; p<end; ++p)
            if ((unsigned char)*p<32 || (unsigned char)*p==127 || *p=='/' || *p=='\\') return;
        while (row < count && chat_branch.index[row] < index) ++row;
        if (row >= count || chat_branch.index[row] != index || history[row].role != 'a') return;
        memcpy(chips[row].name,name,(size_t)(end-name));
        chips[row++].total = total;
        entry = end+1;
    }
    for (int i=0;i<count;i++) {
        struct ChatFileChip *old=&chat_branch.outputs[i];
        if (old->total==chips[i].total && same(old->name,chips[i].name)) continue;
        *old=chips[i];
        transcript.assets_dirty=true;
        if (!transcript.shown || transcript.epoch!=chat_epoch) dirty=true;
    }
}
static int chat_image_digit(unsigned char ch) {
    if (ch >= 'A' && ch <= 'Z') return ch-'A';
    if (ch >= 'a' && ch <= 'z') return ch-'a'+26;
    if (ch >= '0' && ch <= '9') return ch-'0'+52;
    return ch == '+' ? 62 : ch == '/' ? 63 : -1;
}
static void chat_image_clear(struct ChatImage *image) {
    if (image->pixels) {
        linux_image_detach(image->pixels);
        release_pages(image->pixels);
    }
    *image=(struct ChatImage){.generation=image->generation};
}
static void chat_images_clear(void) {
    for (int row=0;row<HISTORY;row++) chat_image_clear(&chat_branch.images[row]);
}
static void chat_image_frame(const char *text) {
    char id[sizeof active];
    size_t index;
    unsigned revision, part;
    int used = 0;
    if (sscanf(text,"%23[^\t]\t%u\t%zu\t%u%n",id,&revision,&index,&part,&used) != 4 ||
        text[used] != '\t' || !same(id,active) || !revision || revision != chat_branch.revision ||
        part >= CHAT_IMAGE_PARTS) return;
    int row = 0;
    while (row < count && chat_branch.index[row] != index) ++row;
    if (row >= count || history[row].role != 'a') return;
    struct ChatImage *picture = &chat_branch.images[row];
    const char *data = text+used+1;
    enum { PIXELS = CHAT_IMAGE_WIRE_SIDE*CHAT_IMAGE_ROWS, ROWS = CHAT_IMAGE_SIDE/CHAT_IMAGE_PARTS };
    // 保留既有快取與傳輸格式。每收到一段，以兩列緩衝做 5:4 雙線性縮圖。
    _Static_assert(CHAT_IMAGE_SIDE*5==CHAT_IMAGE_WIRE_SIDE*4 && ROWS*5==CHAT_IMAGE_ROWS*4,"preview ratio");
    uint32_t lines[2][CHAT_IMAGE_WIRE_SIDE];
    unsigned out=0;
    if (part != picture->parts) return;
    if (!part) {
        const char *end = strchr(data,'\t');
        if (!end || *data != '/' || (size_t)(end-data) >= sizeof picture->path) return;
        memcpy(picture->path,data,(size_t)(end-data));
        picture->path[end-data] = 0;
        data = end+1;
    }
    if (strlen(data) != PIXELS*4) return;
    if (!part) {
        size_t bytes=CHAT_IMAGE_SIDE*CHAT_IMAGE_SIDE*sizeof *picture->pixels;
        picture->pixels=allocate_pages((bytes+4095)/4096);
        if (!picture->pixels) return;
    }
    for (unsigned i = 0; i < PIXELS; ++i) {
        uint32_t rgb = 0;
        for (unsigned j = 0; j < 4; ++j) {
            int digit = chat_image_digit(*data++);
            if (digit < 0) {
                if (!part) chat_image_clear(picture);
                return;
            }
            rgb = (rgb << 6) | (unsigned)digit;
        }
        unsigned y=i/CHAT_IMAGE_WIRE_SIDE, x=i%CHAT_IMAGE_WIRE_SIDE;
        lines[y%2][x]=rgb;
        unsigned sy=out*10+1;
        if (x+1!=CHAT_IMAGE_WIRE_SIDE || y!=sy/8+1) continue;
        const uint32_t *a=lines[(y-1)%2], *b=lines[y%2];
        for (unsigned col=0;col<CHAT_IMAGE_SIDE;++col) {
            unsigned sx=col*10+1, j=sx/8, fx=sx%8, fy=sy%8;
            uint32_t value=0;
            for (unsigned shift=0;shift<24;shift+=8) {
                unsigned top=((a[j]>>shift)&255)*(8-fx)+((a[j+1]>>shift)&255)*fx;
                unsigned bottom=((b[j]>>shift)&255)*(8-fx)+((b[j+1]>>shift)&255)*fx;
                value |= ((top*(8-fy)+bottom*fy+32)/64)<<shift;
            }
            picture->pixels[(part*ROWS+out)*CHAT_IMAGE_SIDE+col]=value;
        }
        ++out;
    }
    if (++picture->parts==CHAT_IMAGE_PARTS) {
        ++picture->generation;
        transcript.assets_dirty=true;
        if (!transcript.shown || transcript.epoch!=chat_epoch) dirty=true;
    }
}
static void chat_choose_mode(int row);
static char agent_provider[24];
static bool agent_client(void) {
    return same(agent_provider,"codex") || same(agent_provider,"claudecode") ||
           same(agent_provider,"antigravity");
}
bool desktop_official_agent(void) {
    return desktop_agent() && !apps && !console && agent_client();
}
static const char *chat_agent_caption(void) {
    if (same(agent_provider,"codex")) return "OpenAI Codex";
    if (same(agent_provider,"claudecode")) return "Claude Code";
    if (same(agent_provider,"antigravity")) return "Google Antigravity";
    if (same(agent_provider,"openai")) return "OpenAI";
    if (same(agent_provider,"claude")) return "Claude";
    if (same(agent_provider,"custom")) return tr(T_provider_custom);
    if (same(agent_provider,"local")) return tr(T_provider_local_llm);
    return tr(T_assistant_name);
}
const char *desktop_provider_name(void) {
    return *agent_provider ? chat_agent_caption() : tr(T_provider_unset);
}
static enum { HARNESS_UNKNOWN, HARNESS_STANDARD, HARNESS_FREE_HAND } chat_harness;
static const char *chat_window_title(void) {
    static char title[160];
    const char *caption=chat_agent_caption();
    if (!same(agent_provider,"local") || chat_harness==HARNESS_UNKNOWN) return caption;
    snprintf(title,sizeof title,"%s · %s",caption,
             provider_harness_label(desktop_locale(),chat_harness==HARNESS_FREE_HAND));
    return title;
}
static void chat_edit_frame(const char *text) {
    if (same(text,"desktop-harness\tstandard") || same(text,"desktop-harness\tfree-hand")) {
        chat_harness=same(text,"desktop-harness\tfree-hand") ? HARNESS_FREE_HAND : HARNESS_STANDARD;
        dirty=true;
        return;
    }
    if (same(text,"desktop-provider-host")) {
        linux_host_provider_settings=true;
        return;
    }
    if (!strncmp(text,"desktop-provider\t",17)) {
        if (!same(agent_provider,text+17)) {
            if (*agent_provider && chat_image_prompt(draft)) chat_choose_mode(0);
            if (agent_client()) terminal_agent_close();
            agent_input[0]=0;
            copy(agent_provider,sizeof agent_provider,text+17);
            if (agent_focused()) desktop_discard_input();
            dialogue_target[0]=0;
            chat_efforts(default_efforts);
            linux_close_chat_choices();
            dirty=true;
        }
        return;
    }
    if (!strncmp(text,"desktop-models",14) && (!text[14] || text[14]=='\t')) {
        chat_model_list(&dialogue_models,text+14);
        dirty=true;
        return;
    }
    if (!strncmp(text,"desktop-images\t",15)) {
        const char *name=text+15;
        size_t n=strcspn(name,"\t");
        if (n>=sizeof picture_default) return;
        memcpy(picture_default,name,n);
        picture_default[n]=0;
        chat_model_list(&picture_models,name+n);
        dirty=true;
        return;
    }
    if (!strncmp(text,"desktop-efforts",15) && (!text[15] || text[15]=='\t')) {
        copy(default_efforts,sizeof default_efforts,text+15);
        if (!*dialogue_target) chat_efforts(default_efforts);
        dirty=true;
        return;
    }
    const char *seed = skip_prefix(text,"fork-draft\t");
    if (seed) {
        const char *prompt = *active ? skip_prefix(seed,active) : NULL;
        if (!conversation_draft_enabled() || !prompt || *prompt++ != '\t' || !*prompt || strlen(prompt) >= sizeof draft) return;
        if (!*draft && !*composing && !*chat_file) {
            copy(draft,sizeof draft,prompt);
            input_caret_reset();
        }
        save_conversation_draft();
        if (*draft && !draft_save_failed) {
            char request[64];
            snprintf(request,sizeof request,"fork-draft-saved\t%s",active);
            send_frame(CONVERSATION_EDIT_FRAME,request);
        }
        return;
    }
    const char *outcome = skip_prefix(text,"reply-outcome\t");
    if (outcome) {
        const char *thread = skip_prefix(outcome,active);
        if (!*active || !*resume_run || !thread || *thread != '\t') return;
        const char *run = skip_prefix(thread+1,resume_run);
        if (!run || *run++ != '\t') return;
        if (same(run,"interrupted")) reply_outcome_status = T_reply_outcome_interrupted;
        else if (same(run,"failed")) reply_outcome_status = T_reply_outcome_failed;
        else if (same(run,"recovered")) reply_outcome_status = T_reply_outcome_recovered;
        else if (same(run,"steered")) reply_outcome_status = T_reply_outcome_steered;
        return;
    }
    if (!strncmp(text,"history-page\t",13)) {
        char id[sizeof active], extra;
        unsigned revision, older, newer, top;
        if (sscanf(text+13,"%23[^\t]\t%u\t%u\t%u\t%u%c",id,&revision,&older,&newer,&top,&extra) != 5 ||
            !same(id,active) || !revision || revision != chat_branch.revision ||
            older > 1 || newer > 1 || top > 1) return;
        chat_paging.older = older;
        chat_paging.newer = chat_history_page = newer;
        chat_paging.top = chat_page_top = top;
        return;
    }
    if (!strncmp(text,"history-rejected\t",17)) {
        char id[sizeof active], extra;
        unsigned revision;
        if (sscanf(text+17,"%23[^\t]\t%u%c",id,&revision,&extra) == 2 &&
            same(id,active) && revision && revision == chat_paging.pending) {
            chat_paging.pending = 0;
            set_status("chat_history_failed");
        }
        return;
    }
    if (!strncmp(text, "draft-deleted\t", 14)) {
        if (!conversation_draft_enabled()) return;
        const char *id = text + 14;
        if (same(active, id)) draft[0] = composing[0] = saved_draft[0] = parked_image_prefix[0] = chat_file[0] = 0;
        conversation_draft_save(id, "");
        conversation_images_remove(id);
        return;
    }
    if (!strncmp(text,"trace-page\t",11)) {
        char id[sizeof active];
        unsigned revision;
        int used = 0;
        if (sscanf(text+11,"%23[^\t]\t%u\t%n",id,&revision,&used) != 2 || !used ||
            !same(id,active) || !revision || revision != chat_branch.revision) return;
        const char *flags = text+11+used;
        if (strlen(flags) != (size_t)count || strspn(flags,"01") != (size_t)count) return;
        for (int i=0; i<count; ++i) chat_branch.trace[i] = flags[i] == '1';
        return;
    }
    if (same(text,"reveal-branch") || same(text,"reveal-conversation")) {
        if (desktop_agent()) windows_reveal_conversation();
        return;
    }
    if (!strncmp(text,"time-page\t",10)) {
        char id[sizeof active];
        unsigned revision;
        int used=0;
        if (sscanf(text+10,"%23[^\t]\t%u%n",id,&revision,&used)!=2 ||
            !same(id,active) || !revision || revision!=chat_branch.revision) return;
        const char *rest=text+10+used;
        unsigned long long times[HISTORY];
        for (int i=0;i<count;i++) {
            if (*rest!='\t' || sscanf(rest+1,"%llu%n",&times[i],&used)!=1) return;
            rest+=used+1;
        }
        if (*rest) return;
        for (int i=0;i<count;i++) history[i].timestamp_ms=times[i];
        transcript.reset_page=true;
        chat_serial++;
        dirty=true;
        return;
    }
    if (!strncmp(text,"branch-page\t",12)) {
        char id[sizeof active];
        unsigned revision, origin;
        int used = 0;
        if (sscanf(text+12,"%23[^\t]\t%u\t%u%n",id,&revision,&origin,&used) != 3 ||
            !same(id,active) || !revision || origin > 1) return;
        size_t indices[HISTORY] = {0}, previous = 0;
        const char *rest = text+12+used;
        for (int i = 0; i < count; ++i) {
            if (*rest != '\t' || sscanf(rest+1,"%zu%n",&indices[i],&used) != 1 || indices[i] <= previous)
                return;
            previous = indices[i];
            rest += used+1;
        }
        if (*rest) return;
        memset(chat_branch.trace,0,sizeof chat_branch.trace);
        memset(chat_branch.message_region,0,sizeof chat_branch.message_region);
        memset(chat_branch.outputs,0,sizeof chat_branch.outputs);
        chat_images_clear();
        memcpy(chat_branch.index,indices,sizeof indices);
        chat_branch.revision = revision;
        transcript.assets_dirty=true;
        chat_branch.origin = origin;
        return;
    }
    unsigned nonce;
    int used = 0;
    if (chat_branch.pending && !strncmp(text,"done\t",5) &&
        sscanf(text+5,"%u%n",&nonce,&used) == 1 && nonce == chat_branch.pending && text[5+used] == '\t') {
        const char *status = text+6+used;
        chat_branch.pending = 0;
        set_status(same(status,"ok") ? "ready" : same(status,"missing") ? "chat_branch_missing" :
                   same(status,"archived") ? "chat_branch_archived" :
                   same(status,"chat_branch_edit_unavailable") ? status :
                   same(status,"stale") ? "chat_branch_stale" : "chat_branch_failed");
        return;
    }
    thread_options_frame(text);
}
#endif
#ifdef AGENTICOS_LINUX
static struct ControlRect sidebar_action(int side,bool create) {
    int inset = 16, gap = 8, room = side-2*inset-gap;
    int search = room/2;
    return (struct ControlRect){create ? inset+search+gap : inset,CHAT_TOOL_INSET_Y,create ? room-search : search,CONTROL_QUICK_HEIGHT};
}
static struct ControlRect thread_page_box(int side,bool next) {
    return (struct ControlRect){side-(next || !threads_next ? 42 : 78),THREAD_LABEL_Y-8,30,32};
}
static struct ControlRect thread_options_box(int side,int y) {
    return (struct ControlRect){side-47,y+12,32,32};
}
/* 輸入欄與按鈕共用同一個工作區座標。展開的草稿仍保留候選字列。 */
enum { CHAT_MODE_ROW=54, CHAT_FILE_ROW=38, CHAT_IMAGE_ROW=52 };
static const char *chat_visible_prompt(void);
static void chat_size_caption(char *label,size_t capacity,int index);
static int chat_size_index(const char **start,const char **end);
static const char *chat_image_source(void);
static bool chat_image_row(void) { return !*chat_file && chat_image_prompt(draft) && chat_image_ratio(); }
#include "../linux/chat-web/attachment.inc"
static bool chat_mode_enabled(void) {
    return online && !busy && !recording && !*answer_id && !*reply_instruction_pending &&
           !*deleting_id && !chat_branch.pending && !chat_paging.pending && !apps && !console && !details;
}
static struct ControlRect chat_mode_box(int w,int h) {
    int left=agent_sidebar_width(w)+38;
    int room=w-36-left;
    if (!chat_mode_enabled() || room<198) return (struct ControlRect){0};
    int target=text_width_pixels(tr(T_chat_mode_image),linux_font_pixels(16))+42;
    int width=clamp(target,106,room>=460 ? 174 : 106);
    return (struct ControlRect){left,h-70,width,42};
}
static struct ControlRect chat_attach_box(int w,int h) {
    struct ControlRect mode=chat_mode_box(w,h);
    if (!mode.w) return (struct ControlRect){0};
    return (struct ControlRect){mode.x+mode.w+8,h-70,42,42};
}
static struct ControlRect chat_compose_box(int w,int h,bool secondary) {
    struct ControlRect plus=chat_attach_box(w,h);
    if (plus.w && !secondary) {
        int span=w-36-plus.x-plus.w;
        int button=span>=182 ? 77 : 42;
        return (struct ControlRect){w-36-button,h-70,button,42};
    }
    return (struct ControlRect){w-71-(secondary ? 44 : 0),h-61,38,36};
}
static int chat_keep_width(int row) {
    return CONTROL_SWITCH_WIDTH+9+text_width_pixels(tr(row ? T_chat_keep_pose : T_chat_keep_face),linux_font_pixels(14));
}
static int chat_keep_extra(int w,int h) {
    struct ControlRect plus=chat_attach_box(w,h);
    if (!plus.w || !chat_image_row()) return 0;
    int room=chat_compose_box(w,h,false).x-plus.x-plus.w;
    return room<chat_keep_width(0)+chat_keep_width(1)+36 ? 38 : 0;
}
static struct ControlRect chat_compose_field(int w,int h) {
    int left = agent_sidebar_width(w)+26, width = w-24-left;
    int available = width-126-48*(reply_question_can_reveal()+followup_offer());
    if (chat_attach_box(w,h).w) {
        int rows=CHAT_MODE_ROW+24+clamp(2*(linux_font_pixels(RICH_BODY)+8)+10,62,110);
        rows+=chat_attachment_row(width,h)+chat_keep_extra(w,h);
        return (struct ControlRect){left,h-16-rows,width,rows};
    }
    bool multiline = *draft && (strchr(draft,'\n') || text_width(draft) > available);
    int rows = multiline ? 2 : 1;
    int line = linux_font_pixels(RICH_BODY)+8;
    int field_h = clamp(rows*line+24,54,112);
    if (*chat_file) field_h+=CHAT_FILE_ROW;
    return (struct ControlRect){left,h-16-field_h,width,field_h};
}
static struct ControlRect chat_file_remove_box(struct ControlRect field) {
    return (struct ControlRect){field.x+field.w-48,field.y+7,34,32};
}
static int chat_status_y(int w,int h) { return chat_compose_field(w,h).y-37-(followups.count ? 28 : 0); }
static int chat_standard_size(void);
static bool chat_source_error(void) {
    return status_id==T_chat_source_access || status_id==T_chat_source_invalid ||
           status_id==T_chat_paste_image_error;
}
// 錯誤列與原有的歷史、續答按鈕共用可用寬度。換圖或降解析度都只修改草稿。
static struct ControlRect chat_recovery_box(int left,int right,int bottom) {
    if ((!chat_source_error() && status_id!=T_chat_image_memory) ||
        !chat_mode_enabled() || !chat_image_prompt(draft) || *composing || draft_save_failed ||
        screen_share_receiving_attachment() || reply_parked || *tool_activity ||
        desktop_waiting("NO<z")) return (struct ControlRect){0};
    if (status_id==T_chat_image_memory && chat_standard_size()<0) return (struct ControlRect){0};
    if (chat_branch.origin && chat_branch_available()) left+=chat_origin_button(left,bottom).w+12;
    int title=chat_source_error() ? T_chat_image_replace : T_chat_image_smaller;
    int w=text_width(tr(title))+28;
    if (right-left<w+128) return (struct ControlRect){0};
    return (struct ControlRect){right-w,bottom-2,w,32};
}
static struct ControlRect chat_choice_box(int w,int h) {
    struct ControlRect plus=chat_attach_box(w,h);
    if (!plus.w) return (struct ControlRect){0};
    if (chat_image_row()) {
        struct ControlRect field=chat_compose_field(w,h);
        int width=clamp(field.w-146,110,208);
        return (struct ControlRect){field.x+field.w-12-width,field.y+12,width,42};
    }
    struct ControlRect send=chat_compose_box(w,h,false);
    int room=send.x-12-(plus.x+plus.w+8);
    if (room<44) return (struct ControlRect){0};
    int width=clamp(text_width_pixels(tr(chat_effort_caption(effort_selection)),linux_font_pixels(15))+36,70,108);
    if (width>room) width=room;
    return (struct ControlRect){send.x-12-width,send.y,width,42};
}
static struct ControlRect chat_keep_box(int w,int h,int row) {
    struct ControlRect send=chat_compose_box(w,h,false);
    int extra=chat_keep_extra(w,h);
    int right=extra ? send.x+send.w : send.x-12;
    int limit=(right-chat_mode_box(w,h).x-12)/2;
    int width=clamp(chat_keep_width(row),0,limit);
    if (!row) right-=clamp(chat_keep_width(1),0,limit)+12;
    return (struct ControlRect){right-width,send.y-extra,width,extra ? extra : send.h};
}
static struct ControlRect chat_source_remove_box(struct ControlRect choice) {
    return (struct ControlRect){choice.x-39,choice.y+4,34,34};
}
static struct ControlRect chat_text_box(int w,int h) {
    struct ControlRect field=chat_compose_field(w,h);
    int inset=12+chat_attachment_row(field.w,h);
    return (struct ControlRect){field.x+12,field.y+inset,field.w-24,field.h-inset-12-CHAT_MODE_ROW-chat_keep_extra(w,h)};
}
static struct ControlRect chat_question_box(int w,int h) {
    struct ControlRect box = chat_compose_box(w,h,true);
    box.x -= CONTROL_QUICK_WIDTH+CONTROL_QUICK_GAP;
    return box;
}

static struct ControlRect chat_followup_box(int w,int h) {
    struct ControlRect box = reply_question_can_reveal() ? chat_question_box(w,h) : chat_compose_box(w,h,true);
    box.x -= CONTROL_QUICK_WIDTH+CONTROL_QUICK_GAP;
    return box;
}

static struct ControlRect chat_followup_remove_box(int w,int h) {
    return (struct ControlRect){w-64,chat_compose_field(w,h).y-31,40,26};
}

static int chat_text_right(int w,int h) {
    if (chat_attach_box(w,h).w) return w-42;
    if (followup_offer()) return chat_followup_box(w,h).x-9;
    return (reply_question_can_reveal() ? chat_question_box(w,h) : chat_compose_box(w,h,true)).x-9;
}
static void chat_avatar(int x,int y,int size,bool user) {
    int glyph = size*2/3;
    rounded(x,y,size,size,size/2,user ? LINE : VOICE_EDGE);
    rounded(x+1,y+1,size-2,size-2,(size-2)/2,user ? ROW_SURFACE : VOICE_SURFACE);
    linux_icon(user ? IC_ACCOUNT : IC_ASSISTANT,x+(size-glyph)/2,y+(size-glyph)/2,
               glyph,user ? DIM : ON_DARK_ACCENT,0);
}

struct ControlHint { struct ControlRect target; unsigned title; enum WinId owner; bool text; };
static struct ControlHint *control_hints, visible_hint;
static size_t control_hint_count, control_hint_capacity;
static int hint_surface_height;
static enum WinId hint_owner = WIN_NONE;
static bool collecting_hints;

void control_hint_owner(enum WinId owner) { hint_owner = owner; }
static void register_control(struct ControlRect target,unsigned title,bool text) {
    if (!collecting_hints) return;
    int left = target.x+tx, top = target.y+ty;
    int right = left+target.w, bottom = top+target.h;
    int limit_x = cw > 0 ? clamp(cx+cw,0,width) : width;
    int limit_y = ch > 0 ? clamp(cy+ch,0,height) : height;
    struct ControlRect hit = {clamp(left,cw > 0 ? clamp(cx,0,limit_x) : 0,limit_x),
                              clamp(top,ch > 0 ? clamp(cy,0,limit_y) : 0,limit_y),0,0};
    hit.w = clamp(right,hit.x,limit_x)-hit.x;
    hit.h = clamp(bottom,hit.y,limit_y)-hit.y;
    if (hit.w <= 0 || hit.h <= 0) return;
    if (control_hint_count == control_hint_capacity) {
        if (control_hint_capacity > SIZE_MAX/2/sizeof *control_hints) return;
        size_t capacity = control_hint_capacity ? control_hint_capacity*2 : 128;
        struct ControlHint *next = realloc(control_hints,capacity*sizeof *next);
        if (!next) return;
        control_hints = next;
        control_hint_capacity = capacity;
    }
    control_hints[control_hint_count++] = (struct ControlHint){hit,title,hint_owner,text};
}
void control_hint(struct ControlRect target,unsigned title) {
    register_control(target,title,false);
}
// 與按鈕共用裁切、圖層順序和視窗歸屬。移動指標時不呼叫會改變焦點的輸入處理。
static void text_pointer_area(int x,int top,int right,int bottom) {
    if (right>x && bottom>top) register_control((struct ControlRect){x,top,right-x,bottom-top},0,true);
}
static struct ControlHint pointer_target(void) {
    int x = pointer_x, y = pointer_y-(int)desktop_bar_height;
    if (pointer_visible && !held && y < hint_surface_height &&
        !mode_menu && !*deleting_id && !power_waiting() && !screen_guard_active() &&
        !screenshot_pending() && !color_meter_selecting()) {
        struct ControlRect cancel;
        if (screenshot_overlay_hit(x,y,width,&cancel)) {
            unsigned title = control_contains(cancel,x,y) ? T_cancel_action : 0;
            return (struct ControlHint){cancel,title,WIN_NONE,false};
        }
        if (screenshot_selecting()) return (struct ControlHint){0};
        if (linux_control_hints_blocked(x,y,width,hint_surface_height)) {
            struct ControlRect target = {0};
            unsigned title = linux_overlay_control_hint(x,y,width,hint_surface_height,&target);
            return (struct ControlHint){target,title,WIN_NONE,false};
        }
        if (y < 0) {
            struct ControlRect target = {0};
            unsigned title = shell_bar_hint(x,width,&target);
            return (struct ControlHint){target,title,WIN_NONE,false};
        }
        enum WinId owner = window_fullscreen_id();
        if (owner == WIN_NONE) {
            struct ControlRect target;
            enum WinId minimized = windows_minimized_at(x,y,&target);
            if (minimized != WIN_NONE) return (struct ControlHint){target,T_window_restore,minimized,false};
            owner = window_at(x,y);
        }
        bool modal_child = file_picker_belongs_to(owner);
        for (size_t i = control_hint_count; i > 0; --i)
            if (control_hints[i-1].owner == owner && (!modal_child || control_hints[i-1].title == T_window_close) &&
                control_contains(control_hints[i-1].target,x,y))
                return control_hints[i-1];
    }
    return (struct ControlHint){0};
}
static struct ControlHint hovered_control(void) {
    struct ControlHint hit = pointer_target();
    // 純指標切換不顯示提示，也不讓底下的桌面重繪。
    return hit.text ? (struct ControlHint){0} : hit;
}
enum { AGENT_BAR=52, AGENT_PREFS, AGENT_KEYBOARD, AGENT_RESTART };
// 所有組字窗和候選清單都從插入點右側開始，靠近右緣時切到左側。
enum { COMPOSITION_GAP=8, COMPOSITION_HEIGHT=40, COMPOSITION_EDGE=0xe44554 };
static void composition_face(struct ControlRect box) {
    linux_protect_retained_rect(box.x+tx,box.y+ty,box.w,box.h);
    rounded_box(box.x,box.y,box.w,box.h,9,COMPOSITION_EDGE);
    rounded_box(box.x+1,box.y+1,box.w-2,box.h-2,8,PAPER);
}
static int composition_x(int caret,int span,int left,int right) {
    if (caret+COMPOSITION_GAP+span<=right) return caret+COMPOSITION_GAP;
    return clamp(caret-COMPOSITION_GAP-span,left,right-span);
}
static struct ControlRect composition_window(int caret_x,int caret_y,int cell,struct ControlRect area,bool paint) {
    char preview[IME_CANDIDATE_BYTES+128]={0};
    candidate_label(preview,sizeof preview);
    if (!*preview || area.w<64 || area.h<48) return (struct ControlRect){0};
    int span=clamp(text_width_pixels(preview,16)+28,44,area.w-20);
    int x=composition_x(caret_x,span,area.x+10,area.x+area.w-10);
    int y=caret_y+(cell-COMPOSITION_HEIGHT)/2;
    // 長字串左右都放不下才換到上、下方，以免蓋住游標。
    if (x<caret_x+COMPOSITION_GAP && x+span>caret_x-COMPOSITION_GAP)
        y=caret_y>=area.y+48 ? caret_y-44 : caret_y+cell+4;
    y=clamp(y,area.y+4,area.y+area.h-44);
    struct ControlRect box={x,y,span,COMPOSITION_HEIGHT};
    if (paint) {
        composition_face(box);
        control_fit_caption((struct ControlRect){x+10,y,span-20,box.h},preview,INK,16,false);
    }
    return box;
}
static bool chat_composition_visible(void) {
    return chat_composition.w && caret_drawn && *composing && ime && !keyboard_visible() &&
        window_focus()==WIN_NONE && !mode_menu && !*deleting_id && !shell_menu_active() &&
        !linux_context_menu_active() && !windows_switcher_active() && !windows_adjusting();
}
// 以文字插入點定位，單列高度與點擊範圍共用。螢幕鍵盤已有候選列。
struct SmartPanel {
    struct ControlRect box;
    int step;
    unsigned rows;
};
static struct SmartPanel smart_panel(void) {
    if (!choice_count || !*composing || keyboard_visible() ||
        screen_guard_active() || power_waiting() || *deleting_id || mode_menu ||
        shell_menu_active() || linux_context_menu_active() || windows_switcher_active() ||
        windows_adjusting() || window_fullscreen_id()!=WIN_NONE || width<128 || height<164)
        return (struct SmartPanel){0};
    unsigned rows=desktop_keyboard_candidates();
    if (!rows) return (struct SmartPanel){0};
    int x=caret_drawn ? caret_last_x : width/2-58;
    int y=caret_drawn ? caret_last_y : height-56;
    int cell=CARET_HEIGHT;
    struct ControlRect preview={0};
    if (agent_focused()) {
        struct DockWorkspace a=desktop_chat_workspace(width,height);
        if (terminal_agent_cursor(&x,&y,&cell)) {
            x+=a.x;
            y+=a.y+AGENT_BAR;
            preview=composition_window(x,y,cell,(struct ControlRect){a.x,a.y+AGENT_BAR,a.w,a.h-AGENT_BAR},false);
        }
    } else if (chat_composition_visible()) preview=chat_composition;
    if (preview.w) {
        int end=preview.y+preview.h>y+cell ? preview.y+preview.h : y+cell;
        if (preview.y<y) y=preview.y;
        cell=end-y;
    }
    // 末頁候選不足時仍固定翻頁按鈕位置。
    int slots=choice_count<SMART_PAGE ? (int)choice_count : SMART_PAGE;
    int step=clamp((height-52)/slots,16,34);
    if (chat_composition_visible()) {
        // 優先在組字窗上方完整列出候選，避免遮住生圖設定或輸入區。
        int fit=(y-52)/slots;
        if (fit>=20 && fit<step) step=fit;
    }
    int h=step*slots+40, w=112;
    int below=y+cell+6, above=y-h-6;
    int top=below+h<=height-6 ? below : above;
    int caret=x;
    x=composition_x(caret,w,6,width-6);
    if (top<6 && below+h>height-6 && preview.w) {
        int right=preview.x+preview.w+COMPOSITION_GAP;
        int left=preview.x-w-COMPOSITION_GAP;
        if (right>=caret+COMPOSITION_GAP && right+w<=width-6) x=right;
        else if (left>=6 && left+w<=caret-COMPOSITION_GAP) x=left;
        else {
            // 狹小畫面縮短候選列，保持選單與組字窗的點擊區分離。
            int space=(height-below>y-6 ? height-below : y-6)-6;
            if (space>=slots*16+40) {
                step=(space-40)/slots;
                h=step*slots+40;
                top=below+h<=height-6 ? below : y-h-6;
            }
        }
    }
    return (struct SmartPanel){{x,clamp(top,6,height-h-6),w,h},step,rows};
}
static void draw_smart_panel(void) {
    if (chat_composition_visible()) {
        struct DockWorkspace a=chat_viewport;
        chat_composition=composition_window(caret_last_x,caret_last_y,CARET_HEIGHT,
            (struct ControlRect){a.x+agent_sidebar_width(a.w),a.y,a.w-agent_sidebar_width(a.w),a.h},true);
    }
    struct SmartPanel panel=smart_panel();
    if (!panel.rows) return;
    struct ControlRect b=panel.box;
    composition_face(b);
    for (unsigned i=0;i<panel.rows;++i) {
        const int y=b.y+5+(int)i*panel.step;
        bool selected=choice_page+i==smart_choice;
        char number[]={(char)('1'+i),0}, word[8]={0};
        desktop_keyboard_candidate(i,word,sizeof word);
        if (selected) {
            control_row(b.x+5,y,b.w-10,panel.step,true);
            linux_icon(IC_FORWARD,b.x+34,y+(panel.step-14)/2,14,ACCENT,0);
        }
        control_fit_caption((struct ControlRect){b.x+8,y,24,panel.step},number,DIM,14,true);
        control_fit_caption((struct ControlRect){b.x+48,y,48,panel.step},word,selected ? ACCENT : INK,20,true);
    }
    int y=b.y+b.h-32;
    rect(b.x+8,y,b.w-16,1,LINE);
    unsigned page=choice_page/SMART_PAGE+1, pages=(choice_count+SMART_PAGE-1)/SMART_PAGE;
    char info[24];
    snprintf(info,sizeof info,"%u / %u",page,pages);
    control_fit_caption((struct ControlRect){b.x+25,y,b.w-50,30},info,DIM,13,true);
    linux_icon(IC_BACK,b.x+9,y+8,14,page>1 ? ACCENT : LINE,0);
    linux_icon(IC_FORWARD,b.x+b.w-23,y+8,14,page<pages ? ACCENT : LINE,0);
}
static bool smart_panel_hit(int x,int y,bool activate) {
    struct SmartPanel panel=smart_panel();
    struct ControlRect b=panel.box;
    if (!panel.rows || !control_contains(b,x,y)) return false;
    if (activate) {
        int offset=y-b.y-5;
        if (offset>=0 && offset<(int)panel.rows*panel.step)
            desktop_choose_candidate((unsigned)(offset/panel.step));
        else if (y>=b.y+b.h-32 && (x<b.x+30 || x>=b.x+b.w-30))
            desktop_page_candidates(x<b.x+30);
    }
    return true;
}
static enum CursorShape desktop_pointer_shape(void) {
    if (screenshot_selecting()) return POINTER_CROSS;
    enum CursorShape shape=windows_drag_cursor();
    int y=pointer_y-(int)desktop_bar_height;
    if (shape==POINTER_ARROW && smart_panel_hit(pointer_x,y,false)) return POINTER_HAND;
    if (shape==POINTER_ARROW && y>=0 && window_fullscreen_id()==WIN_NONE &&
        !linux_control_hints_blocked(pointer_x,y,width,height)) {
        shape=windows_cursor_shape(pointer_x,y);
        if (shape==POINTER_ARROW && desktop_official_agent() && !windows_desktop_showing() &&
            window_at(pointer_x,y)==WIN_NONE) {
            struct DockWorkspace a=desktop_chat_workspace(width,height);
            if (terminal_agent_link_at(pointer_x-a.x,y-a.y-AGENT_BAR,false)) return POINTER_HAND;
        }
    }
    if (shape!=POINTER_ARROW) return shape;
    struct ControlHint hit=pointer_target();
    return hit.text ? POINTER_TEXT : hit.title ? POINTER_HAND : POINTER_ARROW;
}
static void draw_control_hint(void) {
    visible_hint = hovered_control();
    if (!visible_hint.title) return;
    const char *title = tr(visible_hint.title);
    struct ControlRect target = visible_hint.target;
    int w = clamp(text_width(title)+22,30,width-12);
    int x = clamp(target.x+(target.w-w)/2,6,width-w-6), y = target.y+target.h+5;
    int bottom = height;

    if (y+30 > bottom-4) y = target.y-35;
    y = clamp(y,4,bottom-34);
    linux_protect_retained_rect(x,y,w,30);
    control_hint_label(x,y,w,title);
}
#endif
#ifdef AGENTICOS_LINUX
/* 外框與內容座標獨立，Dock 換邊後繪圖和命中測試仍共用同一工作區。 */
static void draw_chat_frame(struct DockWorkspace inner,bool framed) {
    unsigned sky = theme_resolve(WORKSPACE_SKY), horizon = theme_resolve(WORKSPACE_HORIZON);
    if (!framed) {
        if (inner.x) rect(0,0,inner.x,height,BG);
        if (inner.y) rect(0,0,width,inner.y,BG);
        if (inner.x+inner.w<width) rect(inner.x+inner.w,0,width-inner.x-inner.w,height,BG);
        if (inner.y+inner.h<height) rect(0,inner.y+inner.h,width,height-inner.y-inner.h,BG);
        return;
    }
    int cap = CHAT_CAPTION_HEIGHT;
    bool batch = linux_host_fullscreen_supported();
    for (int y=0; y<height;) {
        unsigned tint = blend_color(sky,horizon,(unsigned)(y*255/height));
        int end = y+1;
        bool inside = y >= inner.y && y < inner.y+inner.h;
        if (batch) {
            int limit = y < inner.y ? inner.y : inside ? inner.y+inner.h : height;
            if (limit > height) limit = height;
            while (end < limit && blend_color(sky,horizon,(unsigned)(end*255/height)) == tint) ++end;
        }
        if (inside) {
            rect(0,y,inner.x,end-y,tint);
            rect(inner.x+inner.w,y,width-inner.x-inner.w,end-y,tint);
        } else rect(0,y,width,end-y,tint);
        y=end;
    }
    linux_draw_behind_chat();
    linux_protect_retained_rect(inner.x-3,inner.y-cap-1,inner.w+6,inner.h+cap+6);
    int r = theme_drawing_spec(theme_drawing()).window_radius;
    int x=inner.x-2, y=inner.y-cap, w=inner.w+4, h=inner.h+cap+4;
    theme_shadow(x,y,w,h,r);
    if (batch) {
        /* 對話內容接著會不透明地填滿 inner。四角和標題仍以原始順序繪製。 */
        struct ControlRect content = {inner.x,inner.y,inner.w,inner.h};
        rounded_behind(x,y,w,h,r,CONTROL_BOUNDARY,&content);
        rounded_behind(x+1,y+1,w-2,h-2,r-1,TITLE_SURFACE,&content);
    } else {
        rounded(x,y,w,h,r,CONTROL_BOUNDARY);
        rounded(x+1,y+1,w-2,h-2,r-1,TITLE_SURFACE);
    }
    rect(inner.x,inner.y-1,inner.w,1,LINE);
    row_label_pixels(inner.x+84,y+1,inner.w-168,cap-2,chat_window_title(),INK,linux_font_pixels(15),true);
    windows_chat_controls();
}
static const struct { enum Icon icon; unsigned label, prompt; } chat_starters[] = {
    {IC_FILE,T_chat_start_summary,T_chat_prompt_summary}, {IC_PLAN,T_chat_start_plan,T_chat_prompt_plan},
    {IC_IMAGE,T_chat_start_image,T_chat_prompt_image}, {IC_IMAGE,T_chat_start_edit_image,T_chat_prompt_edit_image}
};
enum { CHAT_STARTERS = sizeof chat_starters / sizeof chat_starters[0] };
static struct ControlRect chat_welcome_box(int w,int h) {
    int left = agent_sidebar_width(w)+26, top = chat_header_height(w)+18;
    int room = chat_status_y(w,h)-top-8;
    int span = clamp(w-left-24,1,720);
    return (struct ControlRect){left,top+clamp((room-192)/5,0,64),span,clamp(room,0,192)};
}
static struct ControlRect chat_starter_box(struct ControlRect welcome,int i) {
    if (welcome.h < 144 || welcome.w < 280) return (struct ControlRect){0};
    int columns = welcome.w >= 654 ? CHAT_STARTERS : 2;
    int left=welcome.x+50, span=clamp((welcome.w-50-8*(columns-1))/columns,1,194);
    int offset=104+48*(i/columns);
    if (offset+40 > welcome.h) return (struct ControlRect){0};
    return (struct ControlRect){left+(span+8)*(i%columns),welcome.y+offset,span,40};
}
static void draw_chat_welcome(int w,int h) {
    struct ControlRect r=chat_welcome_box(w,h);
    if (r.h < 40) return;
    bool client=provider_agent_badge(agent_provider,r.x,r.y+4,38);
    bool login=client && provider_agent_login_needed(agent_provider);
    if (!client) chat_avatar(r.x,r.y+4,38,false);
    int x=r.x+50, span=r.w-50;
    int card_h=clamp(r.h,36,92);
    control_card(x,r.y,span,card_h);
    row_label_pixels(x+18,r.y+5,span-36,card_h < 54 ? card_h-8 : 46,client ? chat_agent_caption() : tr(T_welcome),INK,linux_font_pixels(24),false);
    if (card_h >= 78) row_label_pixels(x+18,r.y+51,span-36,30,tr(login ? T_agent_signed_out : T_intro),DIM,linux_font_pixels(16),false);
    if (login && !*draft && !*composing && !*chat_file) {
        struct ControlRect b=chat_starter_box(r,0);
        if (b.w) control_action(b.x,b.y,b.w,IC_ACCOUNT,tr(T_signin),true);
        return;
    }
    if (!*draft && !*composing && !*chat_file) for (int i=0; i<CHAT_STARTERS; ++i) {
        struct ControlRect b=chat_starter_box(r,i);
        if (!b.w) continue;
        control_face(b.x,b.y,b.w,b.h,false);
        linux_icon(chat_starters[i].icon,b.x+12,b.y+10,20,ACCENT,0);
        row_label(b.x+41,b.y,b.w-50,b.h,tr(chat_starters[i].label),INK,1,false);
        control_hint(b,chat_starters[i].label);
    }
}
static struct ControlRect chat_files_box(int left,struct ChatToolbar tools,int w) {
    int span = clamp(text_width(tr(T_files_title))+48,82,172);
    if (chat_stacked_header(w) || tools.left-span-left < 210) return (struct ControlRect){0};
    return (struct ControlRect){tools.left-span-8,CHAT_TOOL_INSET_Y,span,CONTROL_QUICK_HEIGHT};
}
static struct ControlRect chat_model_box(int x,int end,int w,struct ChatToolbar tools) {
    if (!chat_mode_enabled() || *composing ||
        !(chat_image_prompt(draft) ? picture_models.count : dialogue_models.count))
        return (struct ControlRect){0};
    bool stacked=chat_stacked_header(w);
    struct ControlRect files=chat_files_box(x,tools,w);
    int room=(stacked ? end : files.w ? files.x : tools.left)-x-25;
    if (room<72) return (struct ControlRect){0};
    return (struct ControlRect){x+15,stacked ? 3 : CHAT_TOOL_INSET_Y,room<284 ? room : 284,
                                stacked ? CHAT_STATUS_ROW_HEIGHT+2 : CONTROL_QUICK_HEIGHT};
}
static void draw_chat_header(int x,int end,int width,int height) {
    struct ChatToolbar tools = chat_toolbar(end);
    struct ControlRect files = chat_files_box(x,tools,width);
    if (files.w) control_action(files.x,files.y,files.w,IC_FOLDER,tr(T_files_title),false);
    bool stacked = chat_stacked_header(width);
    int status_end = stacked ? end : (files.w ? files.x : tools.left)-10;
    int status_height = stacked ? CHAT_STATUS_ROW_HEIGHT+CHAT_TOOL_INSET_Y : CHAT_TOOL_ROW_HEIGHT;
    rounded(x,(status_height-8)/2,8,8,4,online ? SUCCESS_INK : DIM);
    bool image=chat_image_prompt(draft);
    const char *model=image ? chat_picture_model() : *dialogue_target ? dialogue_target : linux_usage_model();
    const char *status=online && *model ? model : tr(online ? T_connected : T_disconnected);
    char provider_status[384];
    if (!image && online && *agent_provider) {
        const char *agent=chat_agent_caption();
        if (*model && !same(agent,model)) snprintf(provider_status,sizeof provider_status,"%s · %s",agent,model);
        else copy(provider_status,sizeof provider_status,agent);
        status=provider_status;
    }
    struct ControlRect selector=chat_model_box(x,end,width,tools);
    if (selector.w) {
        struct ControlRect b=selector;
        control_face(b.x,b.y,b.w,b.h,false);
        row_label_pixels(b.x+6,b.y,b.w-30,b.h,status==provider_status ? status : (*model ? model : tr(T_display_text_auto)),INK,linux_font_pixels(15),false);
        linux_icon(IC_DOWN,b.x+b.w-21,b.y+(b.h-14)/2,14,DIM,0);
        control_hint(b,image ? T_chat_model_image : T_chat_model_chat);
    } else row_label(x+15,0,status_end-x-15,status_height,status,DIM,1,false);
    if (chat_branch.pending && tools.box[CHAT_BRANCH].w) {
        struct ControlRect b = tools.box[CHAT_BRANCH];
        control_face(b.x,b.y,b.w,b.h,false);
        linux_activity(b.x+(b.w-ACTIVITY_SIZE)/2,b.y+(b.h-ACTIVITY_SIZE)/2,ACCENT);
    } else if (tools.box[CHAT_BRANCH].w)
        control_icon_action(tools.box[CHAT_BRANCH],IC_BRANCH,T_chat_branch_action,false);
    chat_export_draw(end,height);
    if (tools.box[CHAT_VOICE].w)
        control_icon_action(tools.box[CHAT_VOICE],IC_MIC,T_voice,false);
    if (tools.box[CHAT_STRENGTH].w) {
        struct ControlRect b = tools.box[CHAT_STRENGTH];
        char label[16];
        snprintf(label,sizeof label,"%d%%",tools.strength);
        control_face(b.x,b.y,b.w,b.h,false);
        row_label_pixels(b.x,b.y,b.w,b.h,label,ACCENT,linux_font_pixels(15),true);
        control_hint(b,T_chat_image_strength);
    }
    if (tools.box[CHAT_UP].w) {
        control_icon_action(tools.box[CHAT_UP],IC_UP,T_hint_scroll_up,false);
        control_icon_action(tools.box[CHAT_DOWN],IC_DOWN,T_hint_scroll_down,false);
    }
}
#endif
#ifdef AGENTICOS_LINUX
static struct ControlRect agent_tool(int w,int part) {
    return (struct ControlRect){w-46-(part-AGENT_PREFS)*44,8,36,36};
}
static void draw_official_agent(int w,int h) {
    agent_flush_input();
    bool running=terminal_agent_draw(agent_provider,w,h,AGENT_BAR);
    rect(0,0,w,AGENT_BAR,PAPER);
    provider_agent_badge(agent_provider,12,9,34);
    char line[512]={0};
    bool link=running && terminal_agent_copy_link(false);
    if (running && *composing && agent_focused() && w>64 && h>AGENT_BAR+48) {
        // 組字跟隨官方終端游標，不讓上方標題或底部輸入提示遮住候選字。
        int x,y,cell;
        if (terminal_agent_cursor(&x,&y,&cell))
            composition_window(x,y+AGENT_BAR,cell,(struct ControlRect){0,AGENT_BAR,w,h-AGENT_BAR},true);
    }
    if (running && terminal_agent_notice())
        snprintf(line,sizeof line,"%s · %s",chat_agent_caption(),tr(terminal_agent_notice()));
    else snprintf(line,sizeof line,"%s%s%s",chat_agent_caption(),running ? "" : " · ",
                  running ? "" : tr(T_terminal_ended));
    if (terminal_agent_root()) append(line,sizeof line," · ROOT");
    control_fit_caption((struct ControlRect){56,6,w-(running && !link ? 158 : 202),40},line,
                        terminal_agent_root() ? DANGER_INK : INK,16,false);
    control_icon_action(agent_tool(w,AGENT_PREFS),IC_SETTINGS,T_provider_title,false);
    control_icon_action(agent_tool(w,AGENT_KEYBOARD),IC_KEYBOARD,T_show_keyboard,false);
    if (link) control_icon_action(agent_tool(w,AGENT_RESTART),terminal_agent_copied() ? IC_CHECK : IC_COPY,T_clipboard_copy,false);
    if (!running) control_icon_action(agent_tool(w,AGENT_RESTART),IC_RELOAD,T_hardware_refresh,false);
}

/* 移動標題列不改變桌面佈局。只快取 GPU 桌布上方的圖示與小工具，
   保留圖層索引及其輸入，桌布與每扇視窗仍可逐幀更新。 */
static struct {
    uint32_t *pixels;
    size_t capacity, hints;
    int w, h;
    unsigned layer_pixels, words, outputs, count, glass;
    struct GraphicsVideoEffect items[GFX_VIDEO_EFFECT_MAX];
    struct DamageRegions areas, overlay;
    uint64_t created;
    bool valid;
} drag_background;

static void discard_drag_background(void) {
    free(drag_background.pixels);
    drag_background.pixels = NULL;
    drag_background.capacity = 0;
    drag_background.valid = false;
}

static void include_drag_region(int x,int y,int w,int h) {
    graphics_overlay_add(&drag_background.overlay,width,height,x,y,w,h);
}

static void draw_desktop_contents(bool moving) {
    const size_t limit = 3*1024*1024; /* 桌面物件與特效輸入合計最多 12 MiB。 */
    bool eligible = moving && average_coverage && !edge_count &&
                    video_layer_effects() && !dma_needs_pixels && !video_effects.count &&
                    !control_hint_count && !video_effects.previews;
    uint64_t now = eligible ? hal.millis() : 0;
    if (eligible && drag_background.valid && drag_background.w == width && drag_background.h == height &&
        drag_background.layer_pixels == layer_count && now-drag_background.created < 250 &&
        drag_background.words <= video_effects.capacity && drag_background.hints <= control_hint_capacity) {
        const size_t size = graphics_overlay_pixels(&drag_background.overlay);
        graphics_overlay_copy(&drag_background.overlay,canvas,width,drag_background.pixels,true);
        video_effects.count = drag_background.count;
        video_effects.glass = drag_background.glass;
        video_effects.words = drag_background.words;
        video_effects.outputs = drag_background.outputs;
        memcpy(video_effects.items,drag_background.items,video_effects.count*sizeof *video_effects.items);
        if (video_effects.words)
            memcpy(video_effects.input,drag_background.pixels+size,video_effects.words*sizeof *video_effects.input);
        dma_layer_areas = drag_background.areas;
        /* 桌面提示位於陣列開頭，後續視窗從上一輪的相同位置接續寫入。 */
        control_hint_count = drag_background.hints;
        return;
    }
    drag_background.valid = false;
    shell_draw_desktop(width,height);
    if (!eligible || !video_layer_effects() || dma_needs_pixels || video_effects.previews ||
        video_effects.words > limit || edge_count || layer_blended) {
        if (drag_background.pixels) discard_drag_background();
        return;
    }
    drag_background.overlay.count = 0;
    desktop_design_regions(include_drag_region);
    const size_t size = graphics_overlay_pixels(&drag_background.overlay);
    if (!size || size > limit-video_effects.words) {
        discard_drag_background();
        return;
    }
    if (size+video_effects.words > drag_background.capacity) {
        uint32_t *next = realloc(drag_background.pixels,(size+video_effects.words)*sizeof *canvas);
        if (!next) return;
        drag_background.pixels = next;
        drag_background.capacity = size+video_effects.words;
    }
    graphics_overlay_copy(&drag_background.overlay,canvas,width,drag_background.pixels,false);
    if (video_effects.words)
        memcpy(drag_background.pixels+size,video_effects.input,video_effects.words*sizeof *video_effects.input);
    memcpy(drag_background.items,video_effects.items,video_effects.count*sizeof *video_effects.items);
    drag_background.areas = dma_layer_areas;
    drag_background.hints = control_hint_count;
    drag_background.layer_pixels = layer_count;
    drag_background.w = width;
    drag_background.h = height;
    drag_background.words = video_effects.words;
    drag_background.outputs = video_effects.outputs;
    drag_background.count = video_effects.count;
    drag_background.glass = video_effects.glass;
    drag_background.created = now;
    drag_background.valid = true;
}
#endif
static void draw(void) {
    uint32_t *destination = desktop_pixels;
    chat_history_overflow = false;
#ifdef AGENTICOS_LINUX
    transcript.visible=transcript.shown=false;
    bool saving=screen_saver_active();
    bool fullscreen = saving || window_fullscreen_id() != WIN_NONE;
    screen_saver_begin_frame();
    uint32_t *normal_canvas = canvas;
    if (fullscreen) destination = display->pixels;
    desktop_bar_height = fullscreen ? 0 : LINUX_STATUS_HEIGHT;
    hint_surface_height = height+(fullscreen ? LINUX_STATUS_HEIGHT : 0);
    control_hint_count = 0;
    collecting_hints = true;
    control_hint_owner(WIN_NONE);
    input_caret_frame();
    memset(chat_branch.copy_region,0,sizeof chat_branch.copy_region);
    memset(chat_branch.message_region,0,sizeof chat_branch.message_region);
    for (int i=0; i<count; ++i) {
        chat_branch.outputs[i].hit = (struct ControlRect){0};
        chat_branch.images[i].hit = (struct ControlRect){0};
        chat_branch.images[i].edit = (struct ControlRect){0};
    }
    activity_begin(hal.millis(),display_motion_reduced(),linux_ui_refresh_millihertz());
    begin_edges();
    layer=NULL;layer_count=layer_rgba=0;
    wallpaper_samples.pixels = NULL;
    layer_update = (struct LayerUpdate){0};
    layer_blended = false;
    dma_needs_pixels = false;
    dma_layer_areas.count = 0;
    video_effects.count = video_effects.words = video_effects.outputs = 0;
    video_effects.glass = video_effects.previews = 0;
    video_effects.changed = true;
    status_video_backdrop = false;
    linux_protect_retained_regions();
    gpu_orb=(struct OrbSpec){0};
    bool desktop_available = !fullscreen && !power_waiting() && !screen_guard_active();
    bool show_desktop = desktop_available && (home_mode == HOME_DESKTOP || windows_desktop_showing());
    bool translating = show_desktop && home_mode == HOME_DESKTOP && windows_translating() &&
                       !screen_saver_wallpaper();
    if (!translating && drag_background.pixels) discard_drag_background();
    bool preview_wallpaper = desktop_available && linux_wallpaper_settings_visible();
    wallpaper_prepare(width,height,show_desktop,preview_wallpaper);
    /* 共享的動態桌布仍會透過玻璃顯示，跨越半屏時保留同一個合成圖層。 */
    bool live_glass = (wallpaper_has_video() || graphics_supports_theme_share()) &&
                      theme_effect(THEME_GLASS) && graphics_supports_video_effects();
    bool visible_wallpaper = (show_desktop && (live_glass || !windows_cover_half(width,height))) ||
                             (preview_wallpaper && wallpaper_has_video());
    bool aquarium=screen_saver_wallpaper();
    wallpaper_set_active(!aquarium && visible_wallpaper,width,height);
    if (fullscreen) {
        height += LINUX_STATUS_HEIGHT;
        if (canvas == desktop_pixels) canvas = display->pixels;
        linux_viewport(0,0,0,0,width,height);
        if(saving)screen_saver_draw(width,height,true,true);
        else linux_fullscreen_draw(width,height);
        linux_viewport(0,0,0,0,0,0);
        if(!saving)linux_draw_volume_feedback(width);
        goto finish_linux;
    }
    if (power_waiting()) {
        rect(0,0,width,height,ORB_SKY);
        capture_status_backdrop();
        windows_draw_power_wait(width,height);
        goto finish_linux;
    }
    if (screen_guard_active()) { screen_guard_draw(width, height); capture_status_backdrop(); goto finish_linux; }
    if (show_desktop) {
        linux_viewport(0,0,0,0,width,height);
        if(aquarium)screen_saver_draw(width,height,false,visible_wallpaper && wallpaper_animation_enabled());
        else wallpaper_draw(width,height);
        capture_status_backdrop();
        if (home_mode == HOME_DESKTOP) draw_desktop_contents(translating);
        goto present;
    }
#endif
    if (desktop_simple() && !apps && !console) {
        home_draw();
#ifdef AGENTICOS_LINUX
        capture_status_backdrop();
#endif
        goto present;
    }
#ifdef AGENTICOS_LINUX
    windows_size(width,height);
    chat_viewport = desktop_chat_workspace(width,height);
    chat_thumb_sync(!desktop_official_agent() && chat_attach_box(chat_viewport.w,chat_viewport.h).w);
    announce_visible_rows(chat_viewport.h);
    draw_chat_frame(chat_viewport,chat_is_framed(shell_dock_workspace(width,height)));
    capture_status_backdrop();
    chat_viewport_active = true;
    canvas_viewport(0,0,0,0,0,0);
    {
    int width = chat_viewport.w, height = chat_viewport.h;
    if (desktop_official_agent()) {
        draw_official_agent(width,height);
        goto present;
    }
#endif
    rect(0, 0, width, height, BG);
#ifdef AGENTICOS_LINUX
    int side = agent_sidebar_width(width);
    rect(0,0,side,height,NAV);
    rect(side-1,0,1,height,LINE);
    rect(0,CHAT_TOOL_ROW_HEIGHT-1,side-1,1,LINE);
    struct ControlRect search = sidebar_action(side,false), create = sidebar_action(side,true);
    const char *search_text = tr(T_chat_search_title);
    if (text_width(search_text)+34>search.w) search_text=tr(T_files_search);
    const char *new_text = tr(T_newchat);
    if (text_width(new_text)+34>create.w) new_text=tr(T_chat_new_short);
    control_action(search.x,search.y,search.w,IC_SEARCH,search_text,false);
    control_hint(search,T_chat_search_title);
    control_action(create.x,create.y,create.w,IC_ADD,new_text,false);
    control_hint(create,T_newchat);
    label(17,THREAD_LABEL_Y,tr(T_threads),DIM,1,side-84);
    if (threads_prev) control_icon_action(thread_page_box(side,false),IC_BACK,T_previous,false);
    if (threads_next) control_icon_action(thread_page_box(side,true),IC_FORWARD,T_next,false);
#else
    int side = SIDE;
    rect(0,0,side,height,NAV);
    button(14,19,side-28,tr(T_home_simple),false);
    button(14, NEW_CHAT_Y, SIDE - 28, tr(T_newchat), true);
    label(20, THREAD_LABEL_Y, tr(T_threads), DIM, 1, SIDE);
    if(threads_prev)button(SIDE-78,THREAD_LABEL_Y-8,30,"<",false);
    if(threads_next)button(SIDE-42,THREAD_LABEL_Y-8,30,">",false);
#endif
    for (int i = 0; i < thread_count && THREAD_LIST_Y + THREAD_PITCH*(i+1) <= height-SIDE_BOTTOM; i++) {
        int y = THREAD_LIST_Y+THREAD_PITCH*i;
        bool current = same(active,threads[i].id);
#ifdef AGENTICOS_LINUX
        bool options = thread_edit_available || current;
        if (current) {
            rounded(10,y,side-20,THREAD_PITCH-4,9,CONTROL_BOUNDARY);
            rounded(11,y+1,side-22,THREAD_PITCH-6,8,TINT);
        }
        linux_icon(threads[i].pinned ? IC_PIN : IC_CHAT,21,y+18,20,current ? ACCENT : DIM,0);
        if (threads[i].read.unread) rounded(36,y+14,8,8,4,ACCENT);
        int room = (options ? side-49 : side-16)-51;
        row_label_pixels(51,y+(current ? 4 : 0),room,current ? 27 : 54,
                         threads[i].title[0] ? threads[i].title : tr(T_newchat),INK,linux_font_pixels(17),false);
        if (current)
            row_label_pixels(51,y+29,room,22,tr(threads[i].read.unread ? T_chat_unread : T_chat_current),DIM,linux_font_pixels(13),false);
        if (options) {
            struct ControlRect box = thread_options_box(side,y);
            linux_icon(thread_edit_available ? IC_MORE : IC_DELETE,box.x+8,box.y+8,16,DIM,0);
            control_hint(box,thread_edit_available ? T_thread_options : T_delete_action);
        }
#else
        if (current) rounded_box(10,y,side-20,THREAD_PITCH-3,9,TINT);
        label(20, y + 7, threads[i].title[0] ? threads[i].title : tr(T_newchat), INK, 1, current ? SIDE - 51 : SIDE - 15);
        if (current) {
            rect(SIDE-37,y+9,15,2,DIM);rect(SIDE-32,y+6,5,2,DIM);
            rect(SIDE-35,y+13,11,10,DIM);rect(SIDE-33,y+13,7,8,TINT);
        }
#endif
    }
#ifndef AGENTICOS_LINUX
    rect(14, height - 178, SIDE - 28, 1, LINE);
    button(14, height - 164, SIDE - 28, desktop_locale_name((lang + 1) % UI_LANGUAGE_COUNT), false);
    button(14, height - 124, SIDE - 28, tr(bound ? T_signout : T_account), false);
    if (bound)
        button(14, height - 84, SIDE - 28, tr(T_usage), false);
    label(18, height - 35, bound ? account : hal.arch, DIM, 1, SIDE - 9);
#endif
    int x = side+26, end = width-24;
#ifdef AGENTICOS_LINUX
    linux_draw_desktop_toolbar(side,height);
    int header = chat_header_height(width);
    rect(side,0,width-side,header,TITLE_SURFACE);
    if (chat_viewport.y == 0) capture_status_backdrop();
#else
    button(x, 12, 129, tr(T_conversation), !apps && !console);
    button(x + 136, 12, 96, tr(T_apps), apps);
    button(x + 239, 12, 100, tr(T_console), console);
#endif
#ifndef AGENTICOS_LINUX
    label(end - 202, 24, tr(online ? T_connected : T_disconnected), DIM, 1, end);
#endif
#ifndef AGENTICOS_LINUX
    int header = 59;
#endif
    rect(side,header-1,width-side,1,LINE);
    if (apps || console) {
#ifdef AGENTICOS_LINUX
        draw_chat_header(x,end,width,height);
#endif
        char candidates_line[160] = "";
        candidate_label(candidates_line, sizeof candidates_line);
        if (console)
            console_draw(width, height, candidates_line);
        else
            app_draw(width, height, tr(status_id), candidates_line);
        goto present;
    }
#ifdef AGENTICOS_LINUX
    int bottom = chat_status_y(width,height);
#else
    int bottom = height-180;
#endif
    if (details) {
        label(x, 90, tr(T_inspect), INK, 2, end);
        label(x, 154, tr(T_system), DIM, 1, end);
        label(x, 176, hal.arch, ACCENT, 1, end);
        label(x, 199, hal.keyboard, DIM, 1, end);
        button(x, 234, 130, tr(T_back), false);
    } else if (!count) {
#ifdef AGENTICOS_LINUX
        draw_chat_welcome(width,height);
#else
        int y = height/3-22;
        label(x,y,tr(T_welcome),INK,2,end);
        label(x,y+50,tr(T_intro),DIM,1,end);
#endif
    } else {
#ifdef AGENTICOS_LINUX
        // 短視窗保留縮圖與按鈕的完整高度，原生備援仍使用原來的留白。
        bool compact_transcript=bottom-header<180;
        if (!transcript_draw(x,header+(compact_transcript ? 3 : 14),end,bottom-(compact_transcript ? 2 : 6)))
#endif
            draw_history(x,header+14,end,bottom-6);
    }
    int status_x = x;
#ifdef AGENTICOS_LINUX
    draw_chat_header(x,end,width,height);
    if (chat_branch.origin && chat_branch_available()) {
        struct ControlRect origin = chat_origin_button(x,bottom);
        button(origin.x,origin.y,origin.w,tr(T_chat_branch_origin),false);
        status_x += origin.w + 12;
    }
    if (((busy || *tool_activity) && !recording) || desktop_waiting("NO<z") || chat_branch.pending || chat_paging.pending) {
        linux_activity(status_x, bottom + 1, ACCENT);
        status_x += ACTIVITY_SIZE + ACTIVITY_GAP;
    }
#endif
    char progress[192];
    const char *status = work_status(progress, sizeof progress);
#ifdef AGENTICOS_LINUX
    if (status_id == T_ready && resume_available() && reply_outcome_status)
        status = tr(reply_outcome_status);
    struct ReplyControls reply = chat_reply_controls(x,end,bottom);
    if (reply.queue.w) {
        control_icon_action(reply.queue,reply_parked ? IC_BACK : IC_ARCHIVE,
                            reply_parked ? T_reply_queue_restore : T_reply_queue_park,false);
        if (reply_parked) status = tr(T_reply_queue_parked);
    }
    if (reply.trace.w) control_icon_action(reply.trace,IC_TOOL_LOG,T_reply_tool_history,false);
    if (reply.history[CHAT_PAGE_OLDER].w)
        control_icon_action(reply.history[CHAT_PAGE_OLDER],IC_BACK,T_chat_history_older,false);
    if (reply.history[CHAT_PAGE_NEWER].w)
        control_icon_action(reply.history[CHAT_PAGE_NEWER],IC_FORWARD,T_chat_history_newer,false);
    struct ControlRect latest = reply.history[CHAT_PAGE_LATEST];
    if (latest.w == REPLY_QUEUE_WIDTH)
        control_icon_action(latest,IC_DOWN,T_chat_search_latest,false);
    else if (latest.w)
        button(latest.x,latest.y,latest.w,tr(T_chat_search_latest),false);
    if (reply.resume.w == REPLY_QUEUE_WIDTH)
        control_icon_action(reply.resume,IC_PLAY,T_resume_reply,false);
    else if (reply.resume.w)
        button(reply.resume.x,reply.resume.y,reply.resume.w,tr(T_resume_reply),false);
    struct ControlRect recovery=chat_recovery_box(x,reply.status_end,bottom);
    if (recovery.w) {
        button(recovery.x,recovery.y,recovery.w,tr(chat_source_error() ? T_chat_image_replace : T_chat_image_smaller),false);
        reply.status_end=recovery.x-CONTROL_QUICK_GAP;
    }
    if (draft_save_failed && !busy) status = tr(T_chat_draft_save_failed);
    bool receiving=chat_mode_enabled() && screen_share_receiving_attachment();
    if (receiving) status=tr(T_chat_receiving_attachment);
    if (receiving || status_id != T_ready || busy || *tool_activity || draft_save_failed || reply_queue_visible() || chat_branch.pending)
    {
        bool warning=!receiving && !busy && !draft_save_failed && status==tr(status_id) &&
            (chat_source_error() || status_id==T_chat_image_memory || status_id==T_chat_image_failed);
        label(status_x,bottom+4,status,warning ? DANGER_INK : DIM,1,reply.status_end);
        if (warning && reply.status_end>status_x && text_width(status)>reply.status_end-status_x)
            control_hint((struct ControlRect){status_x,bottom,reply.status_end-status_x,28},status_id);
    }
#else
    bool resume = resume_available(), latest = chat_history_page && !details;
    int status_end = (resume || latest) ? end-RESUME_WIDTH-10 : end;
    label(status_x,bottom+4,status,DIM,1,status_end);
    if (resume || latest)
        button(end-RESUME_WIDTH,bottom-2,RESUME_WIDTH,tr(latest ? T_chat_search_latest : T_resume_reply),false);
#endif
#ifdef AGENTICOS_LINUX
    bool focused = draft_focused && (!busy || reply_instruction_editable()) && !*deleting_id && window_focus() == WIN_NONE;
    struct ControlRect field = chat_compose_field(width,height);
    int input_x = field.x+18, input_y = field.y+13;
    int text_end = chat_text_right(width,height);
    int input_bottom = field.y+field.h-9;
    struct ControlRect mode=chat_mode_box(width,height),attach=chat_attach_box(width,height);
    if (attach.w) input_bottom-=CHAT_MODE_ROW;
    int radius = attach.w ? 18 : field.h < 80 ? field.h/2 : 24;
    rounded(field.x,field.y,field.w,field.h,radius,attach.w ? LINE : focused ? ACCENT : CONTROL_BOUNDARY);
    rounded(field.x+1,field.y+1,field.w-2,field.h-2,radius-1,PAPER);
    const char *visible=chat_image_row() ? chat_visible_prompt() : draft;
    if (attach.w) {
        bool image=chat_image_row();
        struct ControlRect choice=chat_choice_box(width,height);
        struct ControlRect input=chat_text_box(width,height);
        rounded(input.x,input.y,input.w,input.h,8,focused ? ACCENT : CONTROL_BOUNDARY);
        rounded(input.x+1,input.y+1,input.w-2,input.h-2,7,PAPER);
        input_x=input.x+9;
        input_y=input.y+6;
        input_bottom=input.y+input.h-4;
        text_end=input.x+input.w-9;
        control_face(mode.x,mode.y,mode.w,mode.h,false);
        row_label_pixels(mode.x+6,mode.y,mode.w-28,mode.h,tr(chat_image_prompt(draft) ? T_chat_mode_image : T_chat_mode_text),INK,linux_font_pixels(16),true);
        linux_icon(IC_DOWN,mode.x+mode.w-21,mode.y+14,14,INK,0);
        control_hint(mode,T_chat_mode);
        control_face(attach.x,attach.y,attach.w,attach.h,false);
        linux_icon(IC_ADD,attach.x+10,attach.y+10,22,ACCENT,0);
        control_hint(attach,image ? T_chat_pick_image : T_chat_add_file);
        if (choice.w) {
            char caption[96];
            if (image) {
                const char *source=chat_image_source();
                int right=choice.x-8;
                if (source && !chat_has_thumb()) {
                    struct ControlRect remove=chat_source_remove_box(choice);
                    linux_icon(IC_CLOSE,remove.x+9,remove.y+9,16,DIM,0);
                    control_hint(remove,T_chat_drop_file);
                    right=remove.x;
                }
                if (!chat_has_thumb())
                    row_label_pixels_weight(input.x,choice.y,right-input.x,choice.h,source ? source : tr(T_chat_image_help),INK,linux_font_pixels(14),false,true);
                int flags=chat_image_strength(NULL) ? chat_keep_flags() : pending_keep;
                for (int row=0;row<2;++row) {
                    struct ControlRect box=chat_keep_box(width,height,row);
                    int title=row ? T_chat_keep_pose : T_chat_keep_face;
                    control_switch((struct ControlRect){box.x,box.y,CONTROL_SWITCH_WIDTH,box.h},
                                   flags>0 && (flags&(1<<row)),false);
                    int pad=CONTROL_SWITCH_WIDTH+7;
                    row_label_pixels(box.x+pad,box.y,box.w-pad,box.h,tr(title),INK,linux_font_pixels(14),false);
                }
                chat_size_caption(caption,sizeof caption,chat_size_index(NULL,NULL));
            } else {
                int span=text_width_pixels(tr(T_chat_effort),linux_font_pixels(14))+4;
                if (choice.x-span-8>attach.x+attach.w+6)
                    row_label_pixels_weight(choice.x-span-8,choice.y,span,choice.h,tr(T_chat_effort),INK,linux_font_pixels(14),false,true);
                copy(caption,sizeof caption,tr(chat_effort_caption(effort_selection)));
            }
            control_face(choice.x,choice.y,choice.w,choice.h,false);
            if (choice.w>56)
                row_label_pixels(choice.x+6,choice.y,choice.w-28,choice.h,caption,INK,linux_font_pixels(15),true);
            linux_icon(IC_DOWN,choice.x+(choice.w>56 ? choice.w-21 : (choice.w-14)/2),choice.y+14,14,INK,0);
            control_hint(choice,image ? T_chat_image_size : T_chat_effort);
        }
    }
    if (attach.w && chat_has_thumb()) {
        chat_thumb_draw(chat_thumb_box(field,height));
    } else if (*chat_file) {
        struct ControlRect remove=chat_file_remove_box(field);
        const char *name=strrchr(chat_file,'/');
        rounded(field.x+12,remove.y,field.w-24,remove.h,9,ROW_SURFACE);
        linux_icon(IC_FILE,field.x+20,remove.y+7,18,ACCENT,0);
        row_label_pixels(field.x+44,remove.y,remove.x-field.x-48,remove.h,name ? name+1 : chat_file,INK,linux_font_pixels(15),false);
        if (chat_mode_enabled()) {
            linux_icon(IC_CLOSE,remove.x+9,remove.y+8,16,DIM,0);
            control_hint(remove,T_chat_drop_file);
        }
        if (!attach.w) input_y+=CHAT_FILE_ROW;
    }
    if (*visible) wrap_input_at(input_x,input_y,text_end,visible,input_y-2,input_bottom,focused,draft_offset(visible));
    else input_draw_line(input_x,input_y+3,text_end,visible,
                         tr(reply_instruction_editable() ? T_reply_instruction_draft :
                            attach.w ? chat_image_row() ? T_chat_image_prompt : T_chat_text_prompt : T_draft),focused);
    if (focused && caret_drawn && *composing)
        chat_composition=(struct ControlRect){caret_last_x,caret_last_y,1,CARET_HEIGHT};
#else
    rect(x,bottom+31,end-x,99,LINE);
    rect(x+1,bottom+32,end-x-2,97,PAPER);
    if (*draft) {
        int lines = wrap(x+12,0,end-10,draft,1,0,INK);
        wrap(x+12,bottom+42-(lines > 40 ? lines-40 : 0),end-10,draft,bottom+40,bottom+85,INK);
    } else label(x+12,bottom+44,tr(T_draft),DIM,1,end-8);
    if (ime && composing[0]) {
        char buf[160] = "";
        candidate_label(buf,sizeof buf);
        label(x+12,bottom+100,buf,ACCENT,1,end);
    }
#endif
#ifdef AGENTICOS_LINUX
    struct ControlRect secondary = chat_compose_box(width,height,true);
    bool instructing = reply_instruction_editable();
    if (reply_question_can_reveal())
        control_icon_action(chat_question_box(width,height),IC_CHAT,T_reply_question_title,false);
    if (followup_offer()) {
        struct ControlRect next = chat_followup_box(width,height);
        if (followups.pending && *followups.pending_draft) {
            linux_activity(next.x+10,next.y+9,ACCENT);
        } else {
            control_icon_action(next,IC_TIME,T_reply_followup_add,false);
        }
    }
    if (followups.count) {
        struct ControlRect cancel = chat_followup_remove_box(width,height);
        char queued[300];
        snprintf(queued,sizeof queued,"%s  %s",tr(T_reply_followup_next),followups.preview);
        label(field.x+12,cancel.y+4,queued,DIM,1,cancel.x-12);
        char number[4];
        snprintf(number,sizeof number,"%u",followups.count);
        control_face(cancel.x,cancel.y,cancel.w,cancel.h,false);
        linux_icon(followups.manage ? IC_LIST_VIEW : IC_DELETE,cancel.x+5,cancel.y+5,16,DIM,0);
        label(cancel.x+23,cancel.y+4,number,DIM,1,cancel.x+cancel.w);
        control_hint(cancel,followups.manage ? T_reply_followup_manage : T_reply_followup_remove);
    }
    if (attach.w) {
        struct ControlRect send=chat_compose_box(width,height,false);
        if (receiving) {
            rounded(send.x,send.y,send.w,send.h,10,ROW_SURFACE);
            unsigned progress=screen_share_attachment_percent();
            char percent[12];
            snprintf(percent,sizeof percent,"%u%%",progress);
            row_label_pixels_weight(send.x,send.y-2,send.w,send.h,percent,ACCENT,linux_font_pixels(13),true,true);
            int track=send.w-16;
            rounded(send.x+8,send.y+send.h-9,track,3,1,LINE);
            int filled=track*(int)progress/100;
            if (filled>=2) rounded(send.x+8,send.y+send.h-9,filled,3,1,ACCENT);
            control_hint(send,T_chat_receiving_attachment);
        } else {
            rounded(send.x,send.y,send.w,send.h,10,ACCENT);
            if (send.w>48) row_label_pixels_weight(send.x+6,send.y,send.w-28,send.h,tr(T_send),ON_ACCENT,linux_font_pixels(15),true,true);
            linux_icon(IC_PATH_UP,send.x+(send.w>48 ? send.w-25 : 12),send.y+12,18,ON_ACCENT,0);
            control_hint(send,T_send);
        }
    } else {
        if (*reply_instruction_pending || desktop_open_steer_pending()) {
            control_face(secondary.x,secondary.y,secondary.w,secondary.h,false);
            linux_activity(secondary.x+(secondary.w-ACTIVITY_SIZE)/2,secondary.y+(secondary.h-ACTIVITY_SIZE)/2,ACCENT);
            control_hint(secondary,T_reply_instruction_wait);
        } else {
            linux_icon(instructing ? IC_NEW : recording ? IC_STOP : IC_MIC,secondary.x+8,secondary.y+7,22,
                       recording ? DANGER_INK : DIM,0);
            control_hint(secondary,instructing ? T_reply_instruction_send : recording ? T_stop : T_voice);
        }
        struct ControlRect send = chat_compose_box(width,height,false);
        bool actionable = !receiving && (*answer_id || *draft || *composing);
        rounded(send.x+2,send.y,send.h,send.h,send.h/2,actionable ? ACCENT : ROW_SURFACE);
        linux_icon(*answer_id ? IC_STOP : IC_SEND,send.x+9,send.y+8,20,actionable ? ON_ACCENT : DIM,0);
        control_hint(send,*answer_id ? T_stop_reply : T_send);
    }
    }
#else
    int y = height - 42;
    button(x, y, 112, tr(ime ? T_ime_zh : T_ime_en), false);
    button(x + 117, y, 140, desktop_voice_follows_system() ? tr(T_follow_system) : desktop_locale_name(voice_lang), false);
    int send_width = *answer_id ? STOP_REPLY_WIDTH : SEND_WIDTH;
    unsigned secondary = *reply_instruction_pending ? T_reply_instruction_wait :
                         reply_instruction_editable() ? T_reply_instruction_send :
                         recording ? T_stop : T_voice;
    button(end - send_width - 106, y, 99, tr(secondary), false);
    button(end - send_width, y, send_width, tr(*answer_id ? T_stop_reply : T_send), true);
#endif
present:
    if (desktop_simple() && !apps && !console
#ifdef AGENTICOS_LINUX
        && !show_desktop
#endif
    ) { home_icon(HOME_SETTINGS); if(mode_menu)home_menu(); }
#ifdef AGENTICOS_LINUX
    chat_viewport_active = false;
    canvas_viewport(0,0,0,0,0,0);
    linux_surface_draw(width, height);
    draw_smart_panel();
    linux_draw_volume_feedback(width);
#endif
    if (*deleting_id) {
#ifdef AGENTICOS_LINUX
        linux_protect_retained_regions();
#endif
        int px=(width-344)/2, py=(height-148)/2;
        rounded_box(px-1,py-1,346,150,14,LINE);
        rounded_box(px,py,344,148,14,PAPER);
        label(px+20,py+15,tr(T_delete_thread),INK,1,px+324);
        label(px+20,py+43,deleting_title,ACCENT,1,px+324);
        label(px+20,py+68,tr(T_delete_permanent),DIM,1,px+324);
        button(px+42,py+102,120,tr(T_cancel_action),!delete_selected);
        button(px+182,py+102,120,tr(T_delete_action),delete_selected);
    }
#ifdef AGENTICOS_LINUX
finish_linux:
    transcript_visibility(hal.millis());
    screen_saver_end_frame();
    collecting_hints = false;
    input_caret_finish();
    if (!saving && !screen_guard_active() && !power_waiting()) {
        screenshot_draw_overlay(width);
        color_meter_overlay(width,height);
    }
    if(!saving)draw_control_hint();
    activity_finish(canvas, width);
#endif
    if (canvas != destination) {
        for (int yy = 0; yy < height; yy++)
            for (int xx = 0; xx < width; xx++)
                destination[yy * display->stride + xx] = canvas[yy * width + xx];
    }
#ifdef AGENTICOS_LINUX
    if (fullscreen) {
        canvas = normal_canvas;
        height -= LINUX_STATUS_HEIGHT;
    } else draw_status_bar();
    if (layer != browser_layer.pixels) release_browser_layer();
#endif
    dirty = false;
    moved = true;
}
#ifdef AGENTICOS_LINUX
/* 提交期間疊上游標，提交後取回原像素。底圖可直接保留圖層索引及狀態列透明度。 */
static struct Region pointer_region(void) {
    const struct PointerMask *mask=pointer_mask(pointer_shape);
    int x=pointer_x-cursor_hot_x(pointer_shape), y=pointer_y-cursor_hot_y(pointer_shape);
    int left=clamp(x+mask->left,0,width), right=clamp(x+mask->right,0,width);
    int top=clamp(y+mask->top,0,display->height), bottom=clamp(y+mask->bottom,0,display->height);
    if (right<=left || bottom<=top) return (struct Region){0};
    return (struct Region){left,top,right-left,bottom-top};
}
static void cursor_overlay(uint32_t saved[CURSOR_HEIGHT][CURSOR_WIDTH], bool restore) {
    cursor_on_surface=!restore;
    const struct PointerMask *mask=pointer_mask(pointer_shape);
    int left=pointer_x-cursor_hot_x(pointer_shape),top=pointer_y-cursor_hot_y(pointer_shape);
    for (int y = top+mask->top<0 ? -top : mask->top; y<mask->bottom && top+y<height+LINUX_STATUS_HEIGHT; y++) {
        uint32_t *row=display->pixels+(size_t)(top+y)*display->stride;
        for (int x = left+mask->left<0 ? -left : mask->left; x<mask->right && left+x<width; x++) {
            unsigned pixel=mask->pixels[y][x];
            if (!pixel) continue;
            if (restore) row[left+x]=saved[y][x];
            else {
                saved[y][x]=row[left+x];
                row[left+x]=((unsigned)(top+y)<desktop_bar_height ? 0xff000000u : 0u) |
                            color(pixel==1 ? PAPER : INK);
            }
        }
    }
}

/* 兩種不同輪廓可能有相同的平均色。只有完整重畫且面板會顯示四象限時，
   暫存上一幀可見輪廓；面板既有邏輯像素歷史仍負責一般顏色異動。 */
struct SavedEdge { uint16_t x,y; uint32_t quad[4]; };
struct EdgeSnapshot { struct SavedEdge *list; unsigned count, first; bool status_only; };
static struct EdgeSnapshot save_edges(struct Region cursor,unsigned first,bool status_only) {
    struct EdgeSnapshot old={.first=first,.status_only=status_only};
    unsigned count=edge_count-old.first;
    if (!count) return old;
    old.list=malloc((size_t)count*sizeof *old.list);
    if (!old.list) {old.count=count;return old;}
    for (unsigned i=old.first;i<edge_count;i++) {
        const struct EdgePixel *e=&edges[i];
        if (linux_edge_visible(i) && !(cursor.w && pointer_pixel(e->x,e->y,true))) {
            struct SavedEdge *p=&old.list[old.count++];
            p->x=e->x; p->y=e->y;
            __builtin_memcpy(p->quad,e->quad,sizeof p->quad);
        }
    }
    return old;
}
static void add_edge_change(struct DamageRegions *out,const uint32_t *baseline,unsigned x,unsigned y) {
    if (baseline[(size_t)y*width+x]==display->pixels[(size_t)y*display->stride+x])
        graphics_add_region(out,(struct Region){x,y,1,1});
}
/* 同一頁重畫時通常依相同順序產生可見輪廓，不必建立配對索引。 */
static bool compare_ordered_edges(struct EdgeSnapshot old,const uint32_t *baseline,struct DamageRegions *changed) {
    unsigned n=0;
    for (unsigned i=old.first;i<edge_count;i++) {
        if (!linux_edge_visible(i)) continue;
        const struct EdgePixel *e=&edges[i];
        if (n==old.count || old.list[n].x!=e->x || old.list[n].y!=e->y) return false;
        if (!same_pixels(old.list[n].quad,e->quad,4))
            add_edge_change(changed,baseline,e->x,e->y);
        n++;
    }
    return n==old.count;
}
static void compare_edges(struct EdgeSnapshot old,const uint32_t *baseline) {
    struct DamageRegions changed={0};
    if ((!old.count || old.list) && compare_ordered_edges(old,baseline,&changed)) {
        free(old.list);
        linux_surface_edge_damage(&changed);
        return;
    }
    unsigned count=edge_count-old.first;
    uint8_t *seen=old.list && old.count && count ? calloc(((size_t)count+7)/8,1) : NULL;
    if ((old.count && !old.list) || (old.count && count && !seen)) {
        unsigned rows=old.status_only ? LINUX_STATUS_HEIGHT : display->height;
        graphics_add_region(&changed,(struct Region){0,0,width,rows});
    } else {
        for (unsigned i=0;i<old.count;i++) {
            const struct SavedEdge *p=&old.list[i];
            const struct EdgePixel *e=linux_edge_at(p->x,p->y);
            if (e) {
                unsigned n=(unsigned)(e-edges)-old.first;
                seen[n/8]|=1u<<(n%8);
                if (same_pixels(p->quad,e->quad,4)) continue;
            }
            add_edge_change(&changed,baseline,p->x,p->y);
        }
        for (unsigned i=0;i<count;i++) {
            unsigned index=old.first+i;
            if ((!seen || !(seen[i/8] & (1u<<(i%8)))) && linux_edge_visible(index))
                add_edge_change(&changed,baseline,edges[index].x,edges[index].y);
        }
    }
    free(seen);
    free(old.list);
    linux_surface_edge_damage(&changed);
}
/* 游標移動時幾何本身未變，只檢查進入或離開游標圖形的輪廓。 */
static void cursor_edge_changes(struct Region from,struct Region to,const uint32_t *baseline) {
    struct DamageRegions changed={0};
    const struct Region areas[]={from,to};
    for(unsigned i=0;i<2;i++) {
        struct Region a=areas[i], b=areas[1-i];
        for(unsigned dy=0;dy<a.h && a.y+dy<display->height;dy++) {
            for(unsigned dx=0;dx<a.w && a.x+dx<(unsigned)width;dx++) {
                unsigned x=a.x+dx,y=a.y+dy;
                unsigned pixel=pointer_pixel(x,y,i==0);
                if(!pixel || (b.w && pointer_pixel(x,y,i!=0)))continue;
                const struct EdgePixel *edge=linux_edge_at(x,y);
                if(!edge)continue;
                uint32_t next=i ? ((y<desktop_bar_height?0xff000000u:0)|
                    color(pixel==1?PAPER:INK)) : edge->expected;
                if(baseline[(size_t)y*width+x]==next)
                    graphics_add_region(&changed,(struct Region){x,y,1,1});
            }
        }
    }
    linux_surface_edge_damage(&changed);
}
#else
static int last_x, last_y;
#ifdef DESKTOP_DAMAGE_ROWS
static void damage_screen(void) { DESKTOP_DAMAGE_ROWS(0, display->height); }
#endif
static void cursor(void) {
#ifdef DESKTOP_DAMAGE_ROWS
    DESKTOP_DAMAGE_ROWS(last_y, 18);
    DESKTOP_DAMAGE_ROWS(my, 16);
#endif
    for (int y = 0; y < 18 && y + last_y < height; y++)
        for (int x = 0; x < 13 && x + last_x < width; x++)
            desktop_pixels[(last_y + y) * display->stride + last_x + x] =
                canvas[(last_y + y) * width + last_x + x];
    for (int y = 0; y < 16 && my + y < height; y++)
        for (int x = 0; x <= y / 2 && mx + x < width; x++)
            desktop_pixels[(my + y) * display->stride + mx + x] =
                color(!x || x == y / 2 ? PAPER : INK);
    last_x = mx;
    last_y = my;
    moved = false;
}
#endif
#ifdef AGENTICOS_LINUX
// 游標停在兩個音節之間，選字作用於左側音節；行首則選第一字。
static unsigned smart_start(void) {
    unsigned pos=smart_edit.cursor;
    if (pos) --pos;
    while (pos && !zhuyin_tone(composing[pos-1])) --pos;
    return pos;
}
static unsigned smart_end(unsigned start) {
    while (composing[start] && !zhuyin_tone(composing[start])) ++start;
    return start + (composing[start]!=0);
}
static unsigned smart_options(unsigned *out,unsigned capacity) {
    unsigned start=smart_start();
    unsigned end=smart_edit.cursor ? smart_edit.cursor : smart_end(0);
    char keys[IME_CODE_MAX+1];
    memcpy(keys,composing+start,end-start);
    keys[end-start]=0;
    return zhuyin_candidates(keys,out,capacity);
}
static void smart_preview(bool finalize) {
    unsigned start=smart_start(), saved=smart_edit.locked[start];
    if (choice_count) smart_edit.locked[start]=choices[smart_choice];
    zhuyin_render(composing,smart_zhuyin_preview,sizeof smart_zhuyin_preview,finalize,&smart_edit);
    smart_edit.locked[start]=saved;
}
static void smart_insert(char key) {
    if (length(composing)>=IME_CODE_MAX) return;
    unsigned pos=smart_edit.cursor;
    size_t tail=length(composing+pos);
    memmove(composing+pos+1,composing+pos,tail+1);
    memmove(smart_edit.locked+pos+1,smart_edit.locked+pos,tail*sizeof(unsigned));
    smart_edit.locked[pos]=0;
    composing[pos]=key;
    smart_edit.cursor++;
}
static void smart_finish_reading(void) {
    if (smart_edit.cursor && !zhuyin_tone(composing[smart_edit.cursor-1]) && length(composing)<IME_CODE_MAX)
        smart_insert(' ');
}
static void smart_remove(unsigned start,unsigned end) {
    size_t tail=length(composing+end);
    memmove(composing+start,composing+end,tail+1);
    memmove(smart_edit.locked+start,smart_edit.locked+end,tail*sizeof(unsigned));
    memset(smart_edit.locked+start+tail,0,(end-start)*sizeof(unsigned));
    smart_edit.cursor=start;
}
#endif
static void candidates(void) {
    choice_count = choice_page = 0;
#ifdef AGENTICOS_LINUX
    zhuyin_paged = false;
    smart_choice = 0;
    if (!*composing) smart_edit=(struct ZhuyinEdit){0};
    if (ime == IME_SMART_ZHUYIN) {
        smart_preview(false);
        return;
    }
    if (ime == IME_ZHUYIN) {
        choice_count = zhuyin_candidates(composing, choices, sizeof choices / sizeof choices[0]);
        return;
    }
    if (ime != IME_CANGJIE) return;
#endif
    uint32_t key = 0;
    for (const char *p = composing; *p; p++)
        key = key * 27 + (*p - 'a' + 1);
    size_t lo = 0, hi = ((uintptr_t)cj_end - (uintptr_t)cj_table) / sizeof(Entry);
    size_t end = hi;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (cj_table[mid].key < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    while (lo < end && cj_table[lo].key == key && choice_count < 64)
        choices[choice_count++] = cj_table[lo++].code;
}
#ifdef AGENTICOS_LINUX
static bool draft_remove_selection(void) {
    const char *text=chat_image_row() ? chat_visible_prompt() : draft;
    size_t lo,hi;
    if (!draft_range(text,&lo,&hi)) return false;
    draft_tail=strlen(text)-hi;
    char *start=draft+(text-draft)+lo;
    memmove(start,text+hi,draft_tail+1);
    draft_mark.selected=draft_mark.dragging=false;
    return true;
}
static void editor_insert(char *out,const char *text) {
    if (out==draft && *text) draft_remove_selection();
    if (out!=draft || !draft_tail) { clipboard_append(out,DRAFT,text); return; }
    size_t at=draft_offset(out);
    char added[DRAFT]="";
    clipboard_append(added,DRAFT-at-draft_tail,text);
    size_t bytes=strlen(added);
    memmove(out+at+bytes,out+at,draft_tail+1);
    memcpy(out+at,added,bytes);
}
#endif
static void commit_index(unsigned n) {
#ifdef AGENTICOS_LINUX
    if (ime == IME_JAPANESE || ime == IME_KOREAN || ime == IME_SMART_ZHUYIN) {
        char text[IME_CANDIDATE_BYTES];
        if (ime == IME_JAPANESE) japanese_reading(composing, text, sizeof text, use_katakana);
        else if (ime == IME_KOREAN) korean_reading(composing, text, sizeof text);
        else {
            smart_preview(true);
            copy(text,sizeof text,smart_zhuyin_preview);
        }
        if (window_focus() == WIN_TEXT_EDITOR) text_editor_insert(text);
        else if (window_focus() == WIN_FOLLOWUPS) {
            if (desktop_followup_editor()) followup_insert(text);
        }
        else if (agent_focused()) terminal_agent_text(text,false);
        else editor_insert(editor(),text);
        composing[0] = 0;
        choice_count = choice_page = smart_choice = 0;
        smart_edit=(struct ZhuyinEdit){0};
        return;
    }
#endif
    if (choice_page + n >= choice_count)
        return;
#ifdef AGENTICOS_LINUX
    if (agent_focused() || window_focus() == WIN_TEXT_EDITOR || window_focus() == WIN_FOLLOWUPS) {
        char text[5] = "";
        append_unicode(text, sizeof text, choices[choice_page + n]);
        if (agent_focused()) terminal_agent_text(text,false);
        else if (window_focus() == WIN_TEXT_EDITOR) text_editor_insert(text);
        else if (desktop_followup_editor()) followup_insert(text);
    } else {
        char text[5]="";
        append_unicode(text,sizeof text,choices[choice_page+n]);
        editor_insert(editor(),text);
    }
#else
    append_unicode(editor(), DRAFT, choices[choice_page + n]);
#endif
    composing[0] = 0;
    candidates();
}
static void commit_choice(unsigned n) {
#ifdef AGENTICOS_LINUX
    if (choice_count) n = smart_choice - choice_page;
#endif
    commit_index(n);
}
static bool global_memory_command(const char *text) {
    return same(text,"/remember") || same(text,"/forget") ||
        skip_prefix(text,"/remember ") || skip_prefix(text,"/forget ");
}
#ifdef AGENTICOS_LINUX
static const char *chat_image_body(const char *s,bool *edit) {
    static const char *const commands[] = {"/image","文生圖","/generate","/edit-image","圖生圖"};
    s += strspn(s," \t\r\n");
    for (unsigned i=0; i<sizeof commands/sizeof commands[0]; ++i) {
        const char *rest = skip_prefix(s,commands[i]);
        if (!rest) continue;
        const char *after = skip_prefix(rest,"：");
        if (after) rest = after;
        else if (*rest == ':') ++rest;
        else if (*rest && !strchr(" \t\r\n",*rest)) continue;
        if (edit) *edit = i >= 3;
        return rest+strspn(rest," \t\r\n");
    }
    return NULL;
}
static const char *chat_description_for(const char *message) {
    bool edit = false;
    const char *body = chat_image_body(message,&edit);
    if (!body) return message;
    if (edit && *body == '"') {
        for (const char *p=body+1; *p; ++p) {
            if (*p != '"') continue;
            if (p[1] == '"') { ++p; continue; }
            return p+1+strspn(p+1," \t\r\n");
        }
    } else if (edit && (*body == '/' || *body == '@')) {
        body += strcspn(body," \t\r\n");
        return body+strspn(body," \t\r\n");
    }
    return body;
}
static const char *chat_image_description(void) {
    return chat_description_for(draft);
}
static const struct { const char *size, *ratio; } image_sizes[] = {
    {"512x512","1:1"},
    {"576x432","4:3"},
    {"624x416","3:2"},
    {"768x432","16:9"},
    {"432x576","3:4"},
    {"416x624","2:3"},
    {"432x768","9:16"},
    {"1024x1024","1:1 HD"},
    {"1152x864","4:3 HD"},
    {"1248x832","3:2 HD"},
    {"1280x720","16:9 HD"},
    {"864x1152","3:4 HD"},
    {"832x1248","2:3 HD"},
    {"720x1280","9:16 HD"},
    {"auto",NULL}
};
enum { IMAGE_AUTO_INDEX = sizeof image_sizes / sizeof image_sizes[0] - 1 };
// 只掃描描述前的選項，保留路徑、其他選項和描述的原文。
static const char *chat_find_option(const char *text,const char *wanted) {
    for (;;) {
        size_t n = strcspn(text,"= \t\r\n");
        if (strlen(wanted)==n && !memcmp(text,wanted,n)) return text;
        bool seed = n==6 && !memcmp(text,"--seed",6);
        bool size = n==6 && !memcmp(text,"--size",6);
        if (!seed && !size && !(n==10 && (!memcmp(text,"--strength",10) || !memcmp(text,"--preserve",10) ||
            !memcmp(text,"--face-box",10))) && !(n==7 && !memcmp(text,"--model",7))) return text;
        text += n;
        text += *text=='=' ? 1 : strspn(text," \t\r\n");
        size_t len = strcspn(text," \t\r\n");
        size_t prefix = seed && *text=='@' ? 1 : 0;
        if (len<=prefix || (seed && strspn(text+prefix,"0123456789")!=len-prefix)) return NULL;
        text += len;
        text += strspn(text," \t\r\n");
    }
}
static const char *chat_option_start(const char *wanted) {
    return chat_find_option(chat_image_description(),wanted);
}
static const char *chat_prompt_text(const char *message) {
    const char *body=chat_description_for(message);
    if (body==message) return message;
    const char *text=chat_find_option(body,"");
    return text && *text ? text : message;
}
static bool chat_image_extension(const char *path) {
    const char *ext=strrchr(path,'.');
    return ext && (!strcasecmp(ext,".png") || !strcasecmp(ext,".jpeg") ||
                   !strcasecmp(ext,".jpg") || !strcasecmp(ext,".webp"));
}
// 僅記錄介面選項，原圖與框選範圍只屬於當前草稿。
static struct { int size,strength; char model[64],edit_model[64]; } image_options;
static const struct ChatModel *chat_auto_edit_model(void) {
    for (int i=0;i<picture_models.count;i++)
        if (picture_models.items[i].auto_edit) return &picture_models.items[i];
    return NULL;
}
static void chat_save_options(void) {
    if (!conversation_draft_enabled()) return;
    char buf[192];
    snprintf(buf,sizeof buf,"v2 %d %d %s %s %s",pending_keep,image_options.strength,
             image_sizes[image_options.size].size,*image_options.model ? image_options.model : "-",
             *image_options.edit_model ? image_options.edit_model : "-");
    if (!conversation_image_options_save(buf)) set_status("chat_draft_save_failed");
}
static void chat_load_options(void) {
    if (!conversation_draft_enabled()) return;
    char buf[192],size[16],model[64],edit[64]="-",extra;
    int flags,strength;
    conversation_image_options_load(buf,sizeof buf);
    if (sscanf(buf,"v2 %1d %2d %15s %63s %63s%c",&flags,&strength,size,model,edit,&extra)!=5 &&
        sscanf(buf,"v1 %1d %2d %15s %63s%c",&flags,&strength,size,model,&extra)!=4) return;
    if (flags<0 || flags>3 || (strength && strength!=25 && strength!=45 && strength!=65 && strength!=80 && strength!=95)) return;
    for (int i=0;i<=IMAGE_AUTO_INDEX;i++) if (same(size,image_sizes[i].size)) {
        pending_keep=flags;
        image_options.size=i;
        image_options.strength=strength;
        copy(image_options.model,sizeof image_options.model,same(model,"-") ? "" : model);
        copy(image_options.edit_model,sizeof image_options.edit_model,same(edit,"-") ? "" : edit);
        break;
    }
}
static const struct ChatModel *chat_saved_model(bool edit) {
    const char *saved=edit ? image_options.edit_model : image_options.model;
    for (int i=0;i<picture_models.count;i++) {
        const struct ChatModel *m=&picture_models.items[i];
        if ((edit || !m->edit_only) && same(m->name,saved)) return m;
        // v1 僅有一個偏好。只限改圖的模型仍可沿用，其餘視為生圖偏好。
        if (edit && !*saved && m->edit_only && same(m->name,image_options.model)) return m;
    }
    return NULL;
}
static void chat_saved_prefix(char *prefix,size_t capacity,bool edit) {
    const struct ChatModel *m=chat_saved_model(edit);
    int size=image_options.size;
    bool fixed=size>0 && (edit || size!=IMAGE_AUTO_INDEX);
    snprintf(prefix,capacity,"%s%s%s%s%s%s%s",edit ? "" : "/generate ",
             m ? "--model " : "",m ? m->name : "",m ? " " : "",
             fixed ? "--size " : "",fixed ? image_sizes[size].size : "",fixed ? " " : "");
}
static void chat_choose_mode(int row) {
    if (!chat_mode_enabled() || *composing || row<0 || row>1) return;
    if (row!=chat_image_prompt(draft)) {
        if (row) {
            if (*chat_file) {
                if (!chat_image_extension(chat_file)) { set_status("chat_file_mode"); return; }
                chat_attach_image(chat_file,active);
                return;
            }
            char saved[128];
            chat_saved_prefix(saved,sizeof saved,false);
            const char *prefix=*parked_image_prefix ? parked_image_prefix : saved;
            size_t n=strlen(prefix), len=strlen(draft)+1;
            bool space=n && !strchr(" \t\r\n",prefix[n-1]);
            if (n+space+len>sizeof draft) { set_status("chat_image_path_error"); return; }
            memmove(draft+n+space,draft,len);
            memcpy(draft,prefix,n);
            if (space) draft[n]=' ';
            parked_image_prefix[0]=0;
        } else {
            bool edit=false;
            const char *body=chat_image_body(draft,&edit);
            const char *prompt=chat_option_start("");
            if (!prompt || (edit && *body=='"' && chat_image_description()==body)) {
                set_status("chat_image_path_error");
                return;
            }
            size_t n=prompt-draft;
            memcpy(parked_image_prefix,draft,n);
            parked_image_prefix[n]=0;
            memmove(draft,prompt,strlen(prompt)+1);
        }
        save_conversation_draft();
        input_caret_reset();
        if (status_id==T_chat_image_path_error || status_id==T_chat_image_missing ||
            chat_source_error() || status_id==T_chat_image_memory || status_id==T_chat_image_failed) set_status("ready");
    }
    draft_focused=true;
    desktop_invalidate();
}
static void chat_mode_menu(int x,int y) {
    desktop_commit_input();
    int selected=chat_image_prompt(draft);
    struct ChatChoices c={.title=T_chat_mode,.selected=selected,.count=2,.above=true,
                          .checked=1u<<selected,.choose=chat_choose_mode};
    copy(c.labels[0],sizeof c.labels[0],tr(T_chat_mode_text));
    copy(c.labels[1],sizeof c.labels[1],tr(T_chat_mode_image));
    linux_chat_choices(&c,x,y,display->width,display->height-LINUX_STATUS_HEIGHT);
}
static int chat_size_index(const char **start,const char **end) {
    bool edit = false;
    const char *body = chat_image_body(draft,&edit);
    if (!body || (edit && *body=='"' && chat_image_description()==body)) return -1;
    const char *text = chat_option_start("--size");
    if (!text) return -1;
    if (start) *start = text;
    if (end) *end = text;
    const char *value = skip_prefix(text,"--size");
    if (!value || (*value && !strchr("= \t\r\n",*value))) return 0;
    value += *value=='=' ? 1 : strspn(value," \t\r\n");
    for (int i=0;i<(IMAGE_AUTO_INDEX + edit);++i) {
        const char *rest = skip_prefix(value,image_sizes[i].size);
        if (!rest || (*rest && !strchr(" \t\r\n",*rest))) continue;
        if (end) *end = rest+strspn(rest," \t\r\n");
        return i;
    }
    return -1;
}
static const char *chat_image_ratio(void) {
    int i = chat_size_index(NULL,NULL);
    return i<0 ? NULL : i==IMAGE_AUTO_INDEX ? tr(T_display_text_auto) : image_sizes[i].ratio;
}
// 強度寫入草稿，沿用原有的儲存、切換對話及重送流程。
static int chat_image_strength(const char **description) {
    bool edit = false;
    const char *body = chat_image_body(draft,&edit);
    if (!edit) return 0;
    const char *text = chat_option_start("--strength");
    if (!text) return 0;
    if (*body == '"' && text == body) return 0;
    if (description) *description = text;
    const char *value = skip_prefix(text,"--strength");
    if (!value || (*value && !strchr("= \t\r\n",*value))) {
        int keep=chat_keep_flags();
        return keep>0 && (keep&1) ? 32 : keep>0 && (keep&2) ? 42 : 65;
    }
    if (*value == '=') ++value;
    else value += strspn(value," \t\r\n");
    if (strspn(value,"0123456789") != 2 || value[2] != '%' ||
        (value[3] && !strchr(" \t\r\n",value[3]))) return 0;
    int percent = (value[0]-'0')*10 + value[1]-'0';
    if (description) *description = value+3+strspn(value+3," \t\r\n");
    return percent>=10 && percent<=95 ? percent : 0;
}
static bool chat_replace_option(const char *start,const char *description,const char *value) {
    size_t offset = start-draft;
    char option[80];
    int n = !*value ? 0 : snprintf(option,sizeof option,"%s%s ",offset && !strchr(" \t\r\n",start[-1]) ? " " : "",value);
    if (n<0 || (size_t)n>=sizeof option) return false;
    size_t length = strlen(description)+1;
    if (offset+n+length > sizeof draft) { set_status("chat_image_path_error"); return false; }
    memmove(draft+offset+n,description,length);
    memcpy(draft+offset,option,n);
    draft_focused = true;
    input_caret_reset();
    save_conversation_draft();
    if (status_id == T_chat_image_path_error) set_status("ready");
    desktop_invalidate();
    return true;
}
static void chat_select_size(int index) {
    const char *start,*end;
    bool edit=false;
    if (*composing) return;
    int previous=chat_size_index(&start,&end);
    if (previous<0) return;
    chat_image_body(draft,&edit);
    if (index<0 || index>=IMAGE_AUTO_INDEX+edit) return;
    char option[24];
    snprintf(option,sizeof option,"--size %s",image_sizes[index].size);
    if (chat_replace_option(start,end,option)) {
        image_options.size=index;
        chat_save_options();
    }
    if (status_id==T_chat_image_memory && previous!=index && chat_size_index(NULL,NULL)==index) set_status("ready");
}
static const char *chat_option_value(const char *start,const char *key,const char **end) {
    *end=start;
    const char *p=skip_prefix(start,key);
    if (!p || (*p && !strchr("= \t\r\n",*p))) return NULL;
    p+=*p=='=' ? 1 : strspn(p," \t\r\n");
    const char *rest=p+strcspn(p," \t\r\n");
    *end=rest+strspn(rest," \t\r\n");
    return p;
}
static const char *chat_picture_model(void) {
    const char *start=chat_option_start("--model"),*end;
    const char *value=start ? chat_option_value(start,"--model",&end) : NULL;
    if (value) {
        static char model[64];
        size_t n=strcspn(value," \t\r\n");
        if (n>=sizeof model) return "";
        memcpy(model,value,n);
        model[n]=0;
        return model;
    }
    bool edit=false;
    chat_image_body(draft,&edit);
    const char *strength=edit ? chat_option_start("--strength") : NULL;
    if (strength && !chat_option_value(strength,"--strength",&end)) {
        for (int i=0;i<picture_models.count;++i)
            if (picture_models.items[i].auto_edit) return picture_models.items[i].name;
    }
    return picture_default;
}
static bool chat_instruction_edit(void) {
    const char *name=chat_picture_model();
    for (int i=0;i<picture_models.count;i++)
        if (picture_models.items[i].edit_only && same(picture_models.items[i].name,name)) return true;
    return false;
}
// 輸入區在回覆期間用來追加指示。完成後只還原生成模式、可用模型及尺寸。
static void chat_remember_generation(void) {
    next_image_prefix[0]=0;
    if (!desktop_agent() || !chat_image_prompt(draft)) return;
    int size=chat_size_index(NULL,NULL);
    if (size<0) return;
    const char *start=chat_option_start("--model"),*end;
    const char *name="";
    if (start && chat_option_value(start,"--model",&end)) {
        const char *selected=chat_picture_model();
        for (int i=0;i<picture_models.count;++i)
            if (!picture_models.items[i].edit_only && same(selected,picture_models.items[i].name))
                name=picture_models.items[i].name;
    }
    bool editing=false;
    chat_image_body(draft,&editing);
    if (editing) {
        const struct ChatModel *generate=chat_saved_model(false);
        if (generate || chat_auto_edit_model() || *image_options.edit_model)
            name=generate ? generate->name : "";
    }
    bool fixed=size>0 && size<IMAGE_AUTO_INDEX;
    snprintf(next_image_prefix,sizeof next_image_prefix,"/generate %s%s%s%s%s%s",
             *name ? "--model " : "",name,*name ? " " : "",fixed ? "--size " : "",
             fixed ? image_sizes[size].size : "",fixed ? " " : "");
}
static void chat_choose_dialogue(int row) {
    if (!chat_mode_enabled() || chat_image_prompt(draft) || row<0 || row>=dialogue_models.count) return;
    const struct ChatModel *model=&dialogue_models.items[row];
    copy(dialogue_target,sizeof dialogue_target,model->name);
    chat_efforts(model->efforts);
    desktop_invalidate();
}
static int picture_rows[CHAT_CHOICE_LIMIT];
static void chat_choose_picture(int row) {
    if (!chat_mode_enabled() || *composing || row<0 || row>picture_models.count) return;
    bool edit=false;
    if (!chat_image_body(draft,&edit) || chat_size_index(NULL,NULL)<0) return;
    const char *start=chat_option_start("--model"),*end;
    if (!start) return;
    chat_option_value(start,"--model",&end);
    char option[76]="";
    if (row) {
        const struct ChatModel *m=&picture_models.items[picture_rows[row]];
        if (m->edit_only && !edit) return;
        snprintf(option,sizeof option,"--model %s",m->name);
    }
    if (edit && (row ? picture_models.items[picture_rows[row]].edit_only : chat_auto_edit_model()!=NULL)) {
        // 改回自動指令編輯時，移除重繪強度，避免後端誤用一般生圖模型。
        const char *strength=chat_option_start("--strength"),*after;
        if (!strength || !chat_image_strength(NULL)) return;
        if (chat_option_value(strength,"--strength",&after)) {
            if (strlen(draft)-(end-start)-(after-strength)+strlen(option)+2>=sizeof draft) {
                set_status("chat_image_path_error");
                return;
            }
            memmove(draft+(strength-draft),after,strlen(after)+1);
            start=chat_option_start("--model");
            if (!start) return;
            chat_option_value(start,"--model",&end);
        }
    }
    if (chat_replace_option(start,end,option)) {
        char *saved=edit ? image_options.edit_model : image_options.model;
        copy(saved,sizeof image_options.model,row ? picture_models.items[picture_rows[row]].name : "");
        chat_save_options();
    }
}
static void chat_model_menu(int x,int y) {
    bool edit=false;
    bool image=chat_image_body(draft,&edit)!=NULL;
    const struct ModelList *list=image ? &picture_models : &dialogue_models;
    const char *name=image ? chat_picture_model() : *dialogue_target ? dialogue_target : linux_usage_model();
    struct ChatChoices c={.title=image ? T_chat_model_image : T_chat_model_chat,
                          .choose=image ? chat_choose_picture : chat_choose_dialogue};
    if (image) {
        const char *p=chat_option_start("--model"),*end;
        if (!p || !chat_option_value(p,"--model",&end)) c.checked=1;
        copy(c.labels[c.count++],sizeof c.labels[0],tr(T_display_text_auto));
    }
    for (int i=0;i<list->count;++i) {
        const struct ChatModel *m=&list->items[i];
        if (m->edit_only && !edit) continue;
        if (image) picture_rows[c.count]=i;
        if (!c.checked && same(name,m->name)) {
            c.selected=c.count;
            c.checked=1u<<c.selected;
        }
        copy(c.labels[c.count++],sizeof c.labels[0],m->name);
    }
    linux_chat_choices(&c,x,y,display->width,display->height-LINUX_STATUS_HEIGHT);
}
static const char *const keep_values[]={"","face","pose","both"};
static int chat_keep_flags(void) {
    const char *start=chat_option_start("--preserve"),*end;
    if (!start) return -1;
    const char *value=chat_option_value(start,"--preserve",&end);
    if (!value) return 0;
    size_t len=strcspn(value," \t\r\n");
    for (int i=1;i<=3;++i)
        if (len==strlen(keep_values[i]) && !memcmp(value,keep_values[i],len)) return i;
    return -1;
}
static void chat_toggle_keep(int row) {
    if (!online || busy || *composing || !chat_image_strength(NULL) || row<0 || row>1) return;
    int flags=chat_keep_flags();
    if (flags<0) return;
    flags^=1<<row;
    if (!(flags&1)) {
        // 人臉範圍只能與保留人臉一起送出。
        const char *box=chat_option_start("--face-box"),*rest;
        if (!box) return;
        if (chat_option_value(box,"--face-box",&rest))
            memmove(draft+(box-draft),rest,strlen(rest)+1);
    }
    const char *start=chat_option_start("--preserve"),*end;
    if (!start) return;
    chat_option_value(start,"--preserve",&end);
    char option[24]="";
    if (flags) snprintf(option,sizeof option,"--preserve %s",keep_values[flags]);
    if (chat_replace_option(start,end,option)) {
        pending_keep=flags;
        chat_save_options();
    }
}
enum { SIZE_GROUP=IMAGE_AUTO_INDEX/2, HD_HEADING=SIZE_GROUP+1 };
static int chat_standard_size(void) {
    int index=chat_size_index(NULL,NULL);
    return index>=SIZE_GROUP && index<IMAGE_AUTO_INDEX ? index-SIZE_GROUP : -1;
}
static void chat_choose_size_row(int row) {
    if (online && !busy && row!=0 && row!=HD_HEADING)
        chat_select_size(row-1-(row>HD_HEADING));
}
static const char *chat_visible_prompt(void) {
    const char *text=chat_option_start("");
    return text ? text : draft;
}
static const char *chat_image_path(void) {
    bool edit=false;
    const char *body=chat_image_body(draft,&edit);
    if (!edit) return NULL;
    const char *end=chat_image_description();
    if (end<=body) return NULL;
    static char name[DRAFT];
    while (end>body && strchr(" \r\n\t",end[-1])) --end;
    if (*body=='"' && end>body+1) { ++body; --end; }
    size_t n=0;
    for (const char *p=body;p<end;++p) {
        if (*p=='"' && p+1<end && p[1]=='"') ++p;
        name[n++]=*p;
    }
    name[n]=0;
    return name;
}
static const char *chat_image_source(void) {
    const char *path=chat_image_path();
    const char *slash=path ? strrchr(path,'/') : NULL;
    return slash ? slash+1 : path;
}
static void chat_file_changed(void);
static void chat_remove_source(void) {
    const char *prompt=chat_option_start("");
    if (!prompt || *composing) return;
    char next[DRAFT]="/image ";
    const struct ChatModel *generate=chat_saved_model(false);
    if (generate) snprintf(next,sizeof next,"/image --model %s ",generate->name);
    size_t used=strlen(next);
    const char *keys[]={"--model","--size","--seed"};
    for (unsigned i=0;i<3;++i) {
        const char *start=chat_option_start(keys[i]),*end;
        if (!start || !chat_option_value(start,keys[i],&end)) continue;
        if ((!i && (generate || chat_instruction_edit() || *image_options.edit_model || chat_auto_edit_model())) || (i==1 && chat_size_index(NULL,NULL)==IMAGE_AUTO_INDEX)) continue;
        if (used+(end-start)>=sizeof next) return;
        memcpy(next+used,start,end-start);
        used+=end-start;
    }
    if (used+strlen(prompt)>=sizeof next) return;
    memcpy(next+used,prompt,strlen(prompt)+1);
    copy(draft,sizeof draft,next);
    if (chat_source_error()) set_status("ready");
    chat_file_changed();
}
static void chat_size_caption(char *label,size_t capacity,int i) {
    unsigned w,h;
    if (i<0 || i>=IMAGE_AUTO_INDEX || sscanf(image_sizes[i].size,"%ux%u",&w,&h)!=2) {
        copy(label,capacity,tr(T_display_text_auto));
        return;
    }
    unsigned title=w==h ? T_chat_size_square : w>h ? T_chat_size_landscape : T_chat_size_portrait;
    snprintf(label,capacity,"%s · %s · %u",tr(title),image_sizes[i%SIZE_GROUP].ratio,w>h ? w : h);
}
static void chat_open_choices(enum ChatTool tool,int x,int y) {
    struct ChatChoices c={0};
    if (tool==CHAT_EFFORT) {
        c.title=T_chat_effort;
        c.count=chat_effort_count();
        c.selected=effort_selection;
        c.checked=1u<<c.selected;
        c.choose=chat_effort_choose;
        for (int i=0;i<c.count;++i)
            copy(c.labels[i],sizeof c.labels[i],tr(chat_effort_caption(i)));
    } else {
        bool edit=false;
        int index=chat_size_index(NULL,NULL);
        if (index<0 || !chat_image_body(draft,&edit)) return;
        c.title=T_chat_image_size;
        c.count=IMAGE_AUTO_INDEX+2+edit;
        c.selected=index+1+(index>=SIZE_GROUP);
        c.checked=1u<<c.selected;
        c.choose=chat_choose_size_row;
        c.headings=1u|(1u<<HD_HEADING);
        copy(c.labels[0],sizeof c.labels[0],tr(T_chat_size_standard));
        copy(c.labels[HD_HEADING],sizeof c.labels[0],tr(T_chat_size_hd));
        for (int i=0;i<IMAGE_AUTO_INDEX+edit;++i)
            chat_size_caption(c.labels[i+1+(i>=SIZE_GROUP)],sizeof c.labels[0],i);
    }
    c.above=true;
    linux_chat_choices(&c,x,y,display->width,display->height-LINUX_STATUS_HEIGHT);
}
static void chat_cycle_strength(void) {
    const char *description;
    int current = chat_image_strength(&description);
    if (!current || *composing) return;
    static const int levels[] = {25,45,65,80,95};
    int next = levels[0];
    for (unsigned i=0; i<sizeof levels/sizeof levels[0]; ++i)
        if (levels[i]>current) { next=levels[i]; break; }
    const char *start = chat_option_start("--strength");
    if (!start) return;
    char option[24];
    snprintf(option,sizeof option,"--strength %d%%",next);
    if (chat_replace_option(start,description,option)) {
        image_options.strength=next;
        chat_save_options();
    }
}
static bool chat_attach_image(const char *path,void *thread) {
    if (!same(active,thread) || !desktop_agent() || apps || console || details || busy ||
        recording || *composing || *deleting_id || chat_branch.pending || chat_paging.pending ||
        screen_guard_active() || power_waiting()) return false;
    const char *prefix = tr(T_chat_prompt_edit_image), *description = chat_image_description();
    char option[192]="",clean[sizeof draft];
    if (chat_image_strength(NULL)) {
        const char *box=chat_option_start("--face-box"),*rest;
        if (box && chat_option_value(box,"--face-box",&rest)) {
            size_t offset=box-description;
            memcpy(clean,description,offset);
            copy(clean+offset,sizeof clean-offset,rest);
            description=clean;
        }
    } else {
        const struct ChatModel *m=chat_saved_model(true);
        const struct ChatModel *automatic=chat_auto_edit_model();
        if (!chat_image_prompt(draft)) chat_saved_prefix(option,sizeof option,true);
        else {
            const char *end,*start=chat_option_start("--model");
            if (start && chat_option_value(start,"--model",&end)) {
                // 切換到有原圖的工作時移除生圖選單帶入的模型。手打的不同模型仍照原文。
                if ((automatic || m) && same(chat_picture_model(),image_options.model)) {
                    size_t offset=start-description;
                    memcpy(clean,description,offset);
                    copy(clean+offset,sizeof clean-offset,end);
                    description=clean;
                } else {
                    m=NULL;
                    automatic=NULL;
                }
            }
            if (m) snprintf(option,sizeof option,"--model %s ",m->name);
            start=chat_option_start("--size");
            if (image_options.size==IMAGE_AUTO_INDEX && start && !chat_option_value(start,"--size",&end))
                strcat(option,"--size auto ");
        }
        bool instruction=m ? m->edit_only : automatic || chat_instruction_edit();
        size_t used=strlen(option);
        if (!instruction && image_options.strength)
            snprintf(option+used,sizeof option-used,"--strength %d%% ",image_options.strength);
        used=strlen(option);
        if (pending_keep) snprintf(option+used,sizeof option-used,"--preserve %s ",keep_values[pending_keep]);
    }
    size_t length = strlen(prefix)+strlen(path)+strlen(description)+strlen(option)+4;
    for (const char *p=path; *p; ++p) if (*p == '"') ++length;
    if (*path != '/' || length >= sizeof draft || strpbrk(path,"\r\n\t")) {
        set_status("chat_image_path_error");
        return false;
    }
    // 先把描述移到新位置，路徑與原有草稿可能重疊。
    memmove(draft+length-strlen(description),description,strlen(description)+1);
    size_t n = strlen(prefix);
    memcpy(draft,prefix,n);
    draft[n++] = ' ';
    draft[n++] = '"';
    for (const char *p=path; *p; ++p) {
        if (*p == '"') draft[n++] = '"';
        draft[n++] = *p;
    }
    draft[n++] = '"';
    draft[n++] = ' ';
    memcpy(draft+n,option,strlen(option));
    if (path!=chat_file) chat_thumb_reset();
    chat_file[0]=parked_image_prefix[0]=0;
    windows_reveal_conversation();
    draft_focused = true;
    input_caret_reset();
    save_conversation_draft();
    if (chat_source_error() || status_id==T_chat_image_missing || status_id==T_chat_image_failed ||
        status_id==T_chat_image_path_error || status_id==T_chat_file_mode ||
        status_id==T_chat_bad_file || status_id==T_chat_file_limit) set_status("ready");
    desktop_invalidate();
    return true;
}
static void chat_image_chosen(const char *path,void *thread) {
    chat_attach_image(path,thread);
}
static bool chat_file_valid(const char *path,const char *text) {
    struct stat st;
    if (!path || *path!='/' || strpbrk(path,"\r\n\t") || stat(path,&st) ||
        !S_ISREG(st.st_mode) || st.st_size<=0 || st.st_size>8*1024*1024 || access(path,R_OK)) {
        set_status("chat_bad_file");
        return false;
    }
    if (strlen(text)+sizeof CHAT_FILE_SUFFIX+strlen(path)>DRAFT) {
        set_status("chat_file_limit");
        return false;
    }
    return true;
}
static void chat_file_changed(void) {
    if (status_id==T_chat_bad_file || status_id==T_chat_file_limit || status_id==T_chat_file_mode)
        set_status("ready");
    draft_focused=true;
    input_caret_reset();
    save_conversation_draft();
    desktop_invalidate();
}
static bool chat_attach_file(const char *path,const char *thread) {
    if (!same(active,thread) || !chat_mode_enabled() || !desktop_agent() || *composing ||
        screen_guard_active() || power_waiting() || chat_image_prompt(draft) ||
        !chat_file_valid(path,draft)) return false;
    chat_thumb_reset();
    copy(chat_file,sizeof chat_file,path);
    parked_image_prefix[0]=0;
    chat_file_changed();
    return true;
}
static void chat_file_chosen(const char *path,void *thread) {
    chat_attach_file(path,thread);
}
static bool desktop_share_area(int x,int y) {
    struct DockWorkspace area=desktop_chat_workspace(width,height);
    if (!desktop_agent() || apps || console || details || *deleting_id || *composing ||
        windows_desktop_showing() || screen_guard_active() || power_waiting() ||
        x<area.x+agent_sidebar_width(area.w) || x>=area.x+area.w ||
        y<area.y+chat_header_height(area.w) || y>=area.y+area.h) return false;
    return true;
}
bool desktop_share_text(int x,int y,const char *text,bool drop) {
    if (!desktop_share_area(x,y) || !*text) return false;
    bool official=desktop_official_agent();
    if (!official && (!chat_mode_enabled() || strlen(text)>=DRAFT-strlen(draft))) return false;
    if (drop) {
        windows_reveal_conversation();
        if (official) terminal_agent_text(text,true);
        else {
            clipboard_append(draft,DRAFT,text);
            draft_focused=true;
            dirty=true;
        }
    }
    return true;
}
bool desktop_share_attach(int x,int y,const char *path,bool drop) {
    if (!desktop_share_area(x,y)) return false;
    if (desktop_official_agent()) return !drop;
    if (busy || recording || !online || chat_branch.pending || chat_paging.pending) return false;
    bool image=chat_image_prompt(draft);
    if (image && !chat_image_extension(path)) return false;
    if (!drop) return true;
    bool accepted=image ? chat_attach_image(path,active) : chat_attach_file(path,active);
    if (accepted) windows_reveal_conversation();
    return accepted;
}
bool desktop_chat_can_paste_file(void) {
    return (clipboard_image(NULL) || clipboard_files.attachment || *clipboard_files.path) && chat_mode_enabled() &&
           desktop_conversation_search_allowed() && desktop_clipboard_editor()==draft &&
           !screen_guard_active() && !power_waiting();
}
bool desktop_chat_paste_file(void) {
    if (screen_share_receiving_attachment() && chat_mode_enabled() && desktop_clipboard_editor()==draft)
        return true;
    if (!desktop_chat_can_paste_file()) return false;
    if (*composing) desktop_commit_input();
    char path[CLIPBOARD_PATH_CAPACITY];
    bool snapshot=clipboard_image(NULL)!=NULL;
    if (clipboard_files.attachment) {
        const char *name=clipboard_files.attachment;
        size_t offset=strlen(name)+1;
        if (chat_image_prompt(draft) && !chat_image_extension(name)) {
            set_status("chat_paste_image_error");
            return true;
        }
        if (!conversation_attachment_save(active,name,name+offset,clipboard_files.attachment_size-offset,path,sizeof path)) {
            set_status("chat_bad_file");
            return true;
        }
        snapshot=true;
    } else if (snapshot) {
        if (!clipboard_png_size()) { set_status("chat_paste_image_error"); return true; }
        bool saved=conversation_image_save(active,clipboard_write_png,path,sizeof path);
        if (!saved) { set_status("chat_image_path_error"); return true; }
    } else {
        if (!clipboard_single_file(path,sizeof path) || path[0]!='/' ||
            (chat_image_prompt(draft) && !chat_image_extension(path))) {
            set_status(chat_image_prompt(draft) ? "chat_paste_image_error" : "chat_bad_file");
            return true;
        }
    }
    bool attached=chat_image_prompt(draft) ? chat_attach_image(path,active) : chat_attach_file(path,active);
    if (attached && (status_id==T_chat_paste_image_error || status_id==T_chat_image_missing)) set_status("ready");
    if (!attached && snapshot) unlink(path);
    return true;
}
static void chat_pick_file(bool image) {
    static char thread[sizeof active];
    if (!desktop_conversation_search_allowed() || busy || recording || *deleting_id ||
        !online || chat_branch.pending || chat_paging.pending) return;
    desktop_commit_input();
    copy(thread,sizeof thread,active);
    file_picker_open(WIN_NONE,".",image ? "png,jpg,jpeg,webp" : "*",image ? chat_image_chosen : chat_file_chosen,thread);
}
#endif
static bool chat_image_prompt(const char *s) {
#ifdef AGENTICOS_LINUX
    return chat_image_body(s,NULL) != NULL;
#else
    (void)s;
    return false;
#endif
}
static void action(char type, const char *s) {
    if (!online) {
        set_status("offline");
        return;
    }
#ifdef AGENTICOS_LINUX
    if (chat_branch.pending && (type == 'Q' || type == 'N' || type == 'O' || type == REPLY_RESUME))
        return;
    if ((type == 'Q' || type == 'V' || type == '?' || type == REPLY_RESUME) &&
        (desktop_open_reply_start_pending() || desktop_waiting("Q"))) {
        set_status("busy");
        return;
    }
#endif
    if (busy && !((type == 'V' || type == '?') && recording) && type != '@') {
        set_status("busy");
        return;
    }
    if ((type == 'Q' || type == '?' || type == REPLY_RESUME) && !bound && !provider_ready &&
        !(type == 'Q' && chat_image_prompt(s))) {
        set_status("needs_login");
#ifdef AGENTICOS_LINUX
        if (!install_view_active() && !screen_guard_active()) linux_open_panel(WIN_PROVIDER);
#endif
        return;
    }
#ifdef AGENTICOS_LINUX
    char message[DRAFT];
    if (type=='Q' && s==draft && *chat_file) {
        if (chat_image_prompt(draft)) { set_status("chat_file_mode"); return; }
        if (!chat_file_valid(chat_file,draft) || !draft[strspn(draft," \t\r\n")]) return;
        snprintf(message,sizeof message,"%s" CHAT_FILE_SUFFIX "%s",draft,chat_file);
        s=message;
    }
    if (type=='Q' && s==draft && chat_image_prompt(draft)) {
        const char *prompt=chat_option_start("");
        if (prompt && !*prompt) { set_status("chat_image_missing"); return; }
    }
#endif
    if (type == 'Q' && !*s)
        return;
    if (type == 'Q' || type == 'A' || type == 'X' || type == 'V' || type == '?' ||
        type == REPLY_RESUME || type == GLOBAL_MEMORY_FRAME)
        busy = true;
#ifdef AGENTICOS_LINUX
    if (type=='Q' && desktop_agent() && *dialogue_target && !chat_image_prompt(s)) {
        char request[DRAFT+104];
        int n=snprintf(request,sizeof request,"desktop-select\t%s\t%s\t%s",dialogue_target,
                       effort_keys[effort_rows[effort_selection]],s);
        if (n>0 && (size_t)n<sizeof request) {
            send_frame(CONVERSATION_EDIT_FRAME,request);
            return;
        }
    }
    if (type=='Q' && desktop_agent() && effort_selection && !chat_image_prompt(s)) {
        char request[DRAFT+40];
        int n=snprintf(request,sizeof request,"desktop-ask\t%s\t%s",effort_keys[effort_rows[effort_selection]],s);
        if (n>0 && (size_t)n<sizeof request) {
            send_frame(CONVERSATION_EDIT_FRAME,request);
            return;
        }
    }
#endif
    send_frame(type, s);
}
#ifdef AGENTICOS_LINUX
static void begin_live_reply(const char *text) {
    reply_question_reset();
    memset(&live_reply,0,sizeof live_reply);
    tool_activity[0] = 0;
    tool_log_activity_frame("",tool_activity,sizeof tool_activity);
    const char *separator = strchr(text,'\t');
    if (!separator) { copy(answer_id,sizeof answer_id,text); return; }
    size_t length = (size_t)(separator-text);
    answer_id[0] = 0;
    if (!length || length >= sizeof answer_id || strspn(text,"0123456789") != length) return;
    memcpy(answer_id,text,length);
    answer_id[length] = 0;
    const char *run = separator+1, *thread = strchr(run,'\t');
    if (!thread || (size_t)(thread-run) != sizeof live_reply.run-1 ||
        strspn(run,"0123456789abcdef-") != sizeof live_reply.run-1 ||
        strlen(thread+1) >= sizeof live_reply.thread || strpbrk(thread+1,"\t\r\n")) return;
    memcpy(live_reply.run,run,sizeof live_reply.run-1);
    copy(live_reply.thread,sizeof live_reply.thread,thread+1);
    live_reply.started = hal.millis();
}

static void followup_command(bool cancel) {
    if (followups.pending || !followups.enabled || !*active || (cancel ? !followups.count : !followup_offer())) return;
    if (!cancel && !*draft) return;
    if (!cancel && ime && *composing) { commit_choice(0); return; }
    if (!cancel && !draft[strspn(draft," \t\r\n")]) return;
    if (!++followups.serial) ++followups.serial;
    followups.pending = followups.serial;
    followups.sent = hal.millis();
    copy(followups.pending_thread,sizeof followups.pending_thread,active);
    copy(followups.pending_draft,sizeof followups.pending_draft,cancel ? "" : draft);
    char payload[DRAFT+128];
    uint64_t deadline = linux_retention_ms()+FOLLOWUP_WAIT_MS;
    int bytes = cancel
        ? snprintf(payload,sizeof payload,"gui\t%u\t%" PRIu64 "\tfollowup-cancel\t%s",followups.pending,deadline,followups.next)
        : snprintf(payload,sizeof payload,"gui\t%u\t%" PRIu64 "\tfollowup-add\t%s\t%s\t%s",
                   followups.pending,deadline,active,live_reply.run,draft);
    if (bytes > 0 && (size_t)bytes < sizeof payload) send_frame(DESKTOP_REPLY_FOLLOWUP_FRAME,payload);
    memset(payload,0,sizeof payload);
    dirty = true;
}

static void followup_view_send(enum FollowupOperation operation,const char *detail) {
    static const char *const commands[] = {NULL,"list","item","edit","move","cancel"};
    if (followup_view.pending || !online) return;
    if (!++followups.serial) ++followups.serial;
    char payload[DRAFT+180];
    int bytes = snprintf(payload,sizeof payload,"gui\t%u\t%" PRIu64 "\tfollowup-%s\t%s",
                         followups.serial,linux_retention_ms()+FOLLOWUP_WAIT_MS,commands[operation],detail);
    if (bytes > 0 && (size_t)bytes < sizeof payload) {
        followup_view.pending = followups.serial;
        followup_view.operation = operation;
        followup_view.sent = hal.millis();
        send_frame(DESKTOP_REPLY_FOLLOWUP_FRAME,payload);
    }
    memset(payload,0,sizeof payload);
    dirty = true;
}

static int followup_selection(void) {
    for (unsigned i = 0; i < followup_view.count; ++i)
        if (same(followup_view.rows[i].run,followup_view.selected)) return (int)i;
    return -1;
}

static void followup_select(int index) {
    if (index < 0 || (unsigned)index >= followup_view.count) return;
    copy(followup_view.selected,sizeof followup_view.selected,followup_view.rows[index].run);
    followup_view.status = 0;
    dirty = true;
}

static bool followup_rows(const char *receipt) {
    const char *thread = skip_prefix(receipt,"s\t");
    if (!thread) return false;
    size_t thread_bytes = strcspn(thread,"\n");
    if (strlen(active) != thread_bytes || memcmp(thread,active,thread_bytes)) return false;
    struct FollowupRow rows[FOLLOWUP_ITEMS] = {0};
    unsigned count = 0;
    const char *row = thread+thread_bytes;
    while (*row) {
        ++row;
        if (count >= FOLLOWUP_ITEMS || strspn(row,"0123456789abcdef-") != 36 || row[36] != '\t') return false;
        memcpy(rows[count].run,row,36);
        const char *preview = row+37;
        size_t length = strcspn(preview,"\n\r\t");
        if (length >= sizeof rows[count].preview || preview[length]=='\r' || preview[length]=='\t') return false;
        memcpy(rows[count++].preview,preview,length);
        row = preview+length;
    }
    memcpy(followup_view.rows,rows,sizeof rows);
    followup_view.count = count;
    followup_view.loaded = true;
    if (!*followup_view.revision && followup_selection() < 0) {
        followup_view.selected[0] = 0;
        if (count) copy(followup_view.selected,sizeof followup_view.selected,rows[0].run);
    }
    return true;
}

static void followup_end_edit(void) {
    followup_view.revision[0] = 0;
    followup_view.status = 0;
    memset(followup_view.input,0,sizeof followup_view.input);
    if (window_focus()==WIN_FOLLOWUPS) {
        desktop_discard_input();
        keyboard_hide();
    }
}

static bool followup_read_item(const char *receipt) {
    const char *run = skip_prefix(receipt,"s\t");
    if (!run || strspn(run,"0123456789abcdef-") != 36 || run[36]!='\t' ||
        memcmp(run,followup_view.selected,36)) return false;
    const char *revision = run+37;
    if (strspn(revision,"0123456789abcdef")!=64 || revision[64]!='\t' ||
        strlen(revision+65)>=sizeof followup_view.input) return false;
    memcpy(followup_view.revision,revision,64);
    followup_view.revision[64] = 0;
    copy(followup_view.input,sizeof followup_view.input,revision+65);
    followup_view.caret = strlen(followup_view.input);
    input_caret_reset();
    return true;
}

static void followup_view_receipt(const char *receipt) {
    const enum FollowupOperation operation = followup_view.operation;
    followup_view.pending = 0;
    if (operation==QUEUE_LIST && followup_rows(receipt)) return;
    if (operation==QUEUE_READ && followup_read_item(receipt)) return;
    if (operation>=QUEUE_EDIT && same(receipt,"s")) {
        if (operation==QUEUE_EDIT) followup_end_edit();
        followup_view.status = 0;
        followup_view.refresh = true;
        return;
    }
    followup_view.status = same(receipt,"r") ? T_reply_followup_conflict :
        same(receipt,"t") ? T_reply_followup_changed : T_reply_followup_unconfirmed;
    if (operation!=QUEUE_LIST) followup_view.refresh = true;
}

static void followup_open(void) {
    if (!followups.manage) { followup_command(true); return; }
    if (window_get(WIN_FOLLOWUPS)->open) { window_open(WIN_FOLLOWUPS); return; }
    desktop_commit_input();
    desktop_discard_input();
    window_open(WIN_FOLLOWUPS);
    followup_view.refresh = true;
}

void desktop_followup_close(void) {
    followup_end_edit();
    memset(&followup_view,0,sizeof followup_view);
}

char *desktop_followup_editor(void) {
    return *followup_view.revision && !followup_view.pending ? followup_view.input : NULL;
}

static void followup_insert(const char *text) {
    size_t tail = strlen(followup_view.input)-followup_view.caret;
    char added[DRAFT] = "";
    clipboard_append(added,sizeof added-tail-followup_view.caret,text);
    size_t length = strlen(added);
    char *at = followup_view.input+followup_view.caret;
    memmove(at+length,at,tail+1);
    memcpy(at,added,length);
    followup_view.caret += length;
    memset(added,0,sizeof added);
    input_caret_reset();
    dirty = true;
}

enum { QUEUE_ROW_HEIGHT = 36, QUEUE_TOP = 12, QUEUE_FOOT = 76 };
static int followup_page_size(int height) { return clamp((height-QUEUE_TOP-QUEUE_FOOT)/QUEUE_ROW_HEIGHT,1,FOLLOWUP_ITEMS); }
static struct ControlRect followup_button(int w,int h,int button) {
    int x = button < 2 ? 16+button*44 : w-56-(5-button)*44;
    return (struct ControlRect){x,h-47,40,36};
}

static void followup_selected_action(enum FollowupOperation operation,int delta) {
    int index = followup_selection();
    if (index < 0) return;
    char detail[112];
    const char *run = followup_view.selected;
    if (operation==QUEUE_READ) snprintf(detail,sizeof detail,"%s\t%s",active,run);
    else if (operation==QUEUE_MOVE) {
        int anchor = index+delta;
        if (anchor < 0 || (unsigned)anchor >= followup_view.count) return;
        snprintf(detail,sizeof detail,"%s\t%s\t%s",run,delta < 0 ? "before" : "after",followup_view.rows[anchor].run);
    } else copy(detail,sizeof detail,run);
    followup_view.status = 0;
    followup_view_send(operation,detail);
}

static void followup_save(void) {
    if (!desktop_followup_editor()) return;
    desktop_commit_input();
    if (!followup_view.input[strspn(followup_view.input," \r\n\t")]) return;
    char detail[DRAFT+104];
    snprintf(detail,sizeof detail,"%s\t%s\t%s",followup_view.selected,followup_view.revision,followup_view.input);
    followup_view.status = 0;
    followup_view_send(QUEUE_EDIT,detail);
    memset(detail,0,sizeof detail);
}

static int followup_editor_origin(int w,int h,struct TextExtent *before) {
    char prefix[DRAFT];
    memcpy(prefix,followup_view.input,followup_view.caret);
    prefix[followup_view.caret] = 0;
    *before = wrapped_text(0,0,w-54,prefix,1,0,INK);
    before->last_line = NULL;
    memset(prefix,0,sizeof prefix);
    return 23-clamp(before->height-(h-110),0,before->height);
}

static size_t wrapped_offset(const char *text,int x,int y,int limit) {
    int row_height = linux_font_pixels(RICH_BODY)+5;
    int row = 0, column = 0;
    const char *at = text;
    while (*at) {
        const char *start = at;
        unsigned ch = next_unicode(&at);
        if (ch=='\r') continue;
        int step = ch=='\n' ? 0 : advance(ch);
        if (y < row+row_height && (ch=='\n' || column+step>limit || x<column+step/2)) {
            at = start;
            break;
        }
        if (ch=='\n' || column+step>limit) {
            row += row_height;
            column = 0;
            if (ch!='\n' && y<row+row_height && x<column+step/2) { at = start; break; }
        }
        column += step;
    }
    return (size_t)(at-text);
}
static void followup_place_caret(int x,int y,int w,int h) {
    desktop_commit_input();
    struct TextExtent extent;
    int origin = followup_editor_origin(w,h,&extent);
    followup_view.caret=wrapped_offset(followup_view.input,x-27,y-origin,w-54);
    input_caret_reset();
}

void desktop_followup_draw(int w,int h) {
    if (h < 125 || w < 240) return;
    unsigned status = followup_view.status ? followup_view.status :
        followup_view.count ? T_reply_followup_paused : 0;
    if (status) row_label(16,h-72,w-(followup_view.status && !*followup_view.revision ? 78 : 32),
                          24,tr(status),DIM,1,false);
    if (*followup_view.revision) {
        bool focused = window_focus()==WIN_FOLLOWUPS && desktop_followup_editor();
        int right = w-27, bottom = h-83, limit = right-27;
        control_field(16,12,w-32,bottom-12,focused);
        struct TextExtent before;
        int y = followup_editor_origin(w,h,&before);
        int row_height = linux_font_pixels(RICH_BODY)+5;
        wrapped_text(27,y,limit,followup_view.input,23,bottom-4,INK);
        if (focused) input_caret(27+before.last_width,y+before.height-row_height-2,
                                 CARET_WIDTH,CARET_HEIGHT,ACCENT,NULL);
        control_action(16,h-47,110,IC_BACK,tr(T_cancel_action),false);
        if (!followup_view.pending) control_action(w-126,h-47,110,IC_CHECK,tr(T_focus_schedule_save),true);
    } else if (followup_view.loaded && !followup_view.count) {
        row_label(16,QUEUE_TOP,w-32,36,tr(T_reply_followup_empty),DIM,1,false);
    } else {
        int selected = followup_selection(), per = followup_page_size(h);
        int first = selected < 0 ? 0 : selected/per*per;
        for (int i = first; (unsigned)i < followup_view.count && i < first+per; ++i) {
            int y = QUEUE_TOP+(i-first)*QUEUE_ROW_HEIGHT;
            control_row(16,y,w-32,32,i==selected);
            linux_icon(i==selected ? IC_CHECK : IC_CHAT,25,y+7,18,i==selected ? ACCENT : DIM,0);
            row_label(54,y,w-78,32,followup_view.rows[i].preview,INK,1,false);
        }
        if (!followup_view.pending && selected >= 0 && w >= 300) {
            if (first > 0) control_icon_action(followup_button(w,h,0),IC_BACK,T_previous,false);
            if ((unsigned)(first+per)<followup_view.count)
                control_icon_action(followup_button(w,h,1),IC_FORWARD,T_next,false);
            control_icon_action(followup_button(w,h,2),IC_CHAT,T_reply_followup_edit,false);
            if (selected > 0) control_icon_action(followup_button(w,h,3),IC_UP,T_reply_followup_earlier,false);
            if ((unsigned)(selected+1)<followup_view.count)
                control_icon_action(followup_button(w,h,4),IC_DOWN,T_reply_followup_later,false);
            control_icon_action(followup_button(w,h,5),IC_DELETE,T_reply_followup_cancel_item,false);
        }
    }
    if (followup_view.pending) linux_activity(w-36,h-36,ACCENT);
    else if (followup_view.status && !*followup_view.revision)
        control_icon_action((struct ControlRect){w-56,h-82,40,30},IC_RELOAD,T_hardware_refresh,false);
}

void desktop_followup_tap(int x,int y,int w,int h) {
    if (followup_view.pending || w<240 || h<125) return;
    if (*followup_view.revision) {
        if (control_contains((struct ControlRect){16,h-47,110,36},x,y)) {
            followup_end_edit(); followup_view.refresh = true;
        } else if (control_contains((struct ControlRect){w-126,h-47,110,36},x,y)) followup_save();
        else if (x>=16 && x<w-16 && y>=12 && y<h-83) followup_place_caret(x,y,w,h);
        return;
    }
    if (followup_view.status && control_contains((struct ControlRect){w-56,h-82,40,30},x,y)) {
        followup_view.status = 0;
        followup_view.refresh = true;
        return;
    }
    int selected = followup_selection(), per = followup_page_size(h);
    int first = selected < 0 ? 0 : selected/per*per;
    if (x >= 16 && x < w-16 && y >= QUEUE_TOP && y < QUEUE_TOP+per*QUEUE_ROW_HEIGHT) {
        followup_select(first+(y-QUEUE_TOP)/QUEUE_ROW_HEIGHT);
        return;
    }
    if (w<300 || selected<0) return;
    for (int button = 0; button < 6; ++button) {
        if (!control_contains(followup_button(w,h,button),x,y)) continue;
        switch (button) {
        case 0: followup_select(first-per); break;
        case 1: followup_select(first+per); break;
        case 2: followup_selected_action(QUEUE_READ,0); break;
        case 3: followup_selected_action(QUEUE_MOVE,-1); break;
        case 4: followup_selected_action(QUEUE_MOVE,1); break;
        case 5: followup_selected_action(QUEUE_REMOVE,0); break;
        }
        return;
    }
}

bool desktop_followup_key(unsigned key,bool down,bool modified,bool save) {
    if (followup_view.pending) return true;
    if (key==KEY_ESCAPE && !modified) {
        if (down && *followup_view.revision) { followup_end_edit(); followup_view.refresh = true; }
        else if (down) window_close(WIN_FOLLOWUPS);
        return true;
    }
    if (*followup_view.revision) {
        if (save) { if (down) followup_save(); return true; }
        if (modified) return true;
        if (key==KEY_BACKSPACE && *composing) return false;
        if (key==KEY_ENTER || key==KEY_KP_ENTER) {
            if (down && !desktop_commit_input()) followup_insert("\n");
            return true;
        }
        size_t *caret = &followup_view.caret, end = strlen(followup_view.input);
        size_t prev = *caret, next = *caret;
        if (prev) do { --prev; } while (prev && ((unsigned char)followup_view.input[prev]&0xc0)==0x80);
        if (next<end) do { ++next; } while (next<end && ((unsigned char)followup_view.input[next]&0xc0)==0x80);
        if (!down) return false;
        switch (key) {
        case KEY_LEFT: *caret = prev; break;
        case KEY_RIGHT: *caret = next; break;
        case KEY_HOME: case KEY_PAGEUP: *caret = 0; break;
        case KEY_END: case KEY_PAGEDOWN: *caret = end; break;
        case KEY_BACKSPACE: memmove(followup_view.input+prev,followup_view.input+*caret,end-*caret+1); *caret = prev; break;
        case KEY_DELETE: memmove(followup_view.input+*caret,followup_view.input+next,end-next+1); break;
        default: return false;
        }
        input_caret_reset();
        return true;
    }
    if (!down || modified) return true;
    int index = followup_selection();
    switch (key) {
    case KEY_UP: followup_select(index-1); break;
    case KEY_DOWN: followup_select(index+1); break;
    case KEY_HOME: followup_select(0); break;
    case KEY_END: followup_select((int)followup_view.count-1); break;
    case KEY_ENTER: case KEY_KP_ENTER: followup_selected_action(QUEUE_READ,0); break;
    case KEY_DELETE: followup_selected_action(QUEUE_REMOVE,0); break;
    case KEY_F5: followup_view.status = 0; followup_view.refresh = true; break;
    }
    return true;
}

static void followup_frame(const char *text) {
    if (same(text,"v1")) { followups.enabled = true; return; }
    if (same(text,"manage-v1")) { followups.manage = true; return; }
    if (same(text,"unavailable")) {
        followups.count = 0;
        followups.ready = false;
        set_status("reply_followup_unconfirmed");
        return;
    }
    if (skip_prefix(text,"receipt\t")) {
        unsigned nonce;
        int used = 0;
        if (sscanf(text,"receipt\t%u\t%n",&nonce,&used)!=1 || !used || !nonce) return;
        if (nonce==followup_view.pending) { followup_view_receipt(text+used); return; }
        if (nonce!=followups.pending) return;
        followups.pending = 0;
        const char *receipt = text+used;
        const char *run = skip_prefix(receipt,"s\t");
        bool saved = run && strlen(run)==36 && strspn(run,"0123456789abcdef-")==36;
        if (saved && same(active,followups.pending_thread) && same(draft,followups.pending_draft)) {
            draft[0] = 0;
            input_caret_reset();
            save_conversation_draft();
        }
        memset(followups.pending_draft,0,sizeof followups.pending_draft);
        set_status(saved ? "reply_followup_saved" : same(receipt,"s") ? "reply_followup_removed" :
                   same(receipt,"f") ? "reply_followup_full" : same(receipt,"t") ? "reply_followup_changed" :
                   "reply_followup_unconfirmed");
        return;
    }
    char thread[sizeof active], run[sizeof followups.next];
    unsigned count;
    int used = 0;
    if (sscanf(text,"state\t%23[^\t]\t%u\t%n",thread,&count,&used)!=2 || !used ||
        !same(active,thread) || count>FOLLOWUP_ITEMS) return;
    const char *state = text+used;
    size_t id_length = strspn(state,"0123456789abcdef-");
    if (id_length != (count ? 36u : 0u) || state[id_length]!='\t') return;
    const char *mode = state+id_length+1;
    if ((*mode!='0' && *mode!='1') || mode[1]!='\t' ||
        strlen(mode+2)>=sizeof followups.preview || strpbrk(mode+2,"\r\n\t")) return;
    memcpy(run,state,id_length);
    run[id_length] = 0;
    copy(followups.next,sizeof followups.next,run);
    copy(followups.preview,sizeof followups.preview,mode+2);
    followups.count = count;
    followups.ready = count && *mode=='1';
    if (window_get(WIN_FOLLOWUPS)->open) followup_view.refresh = true;
}

static void followup_tick(uint64_t now) {
    if (followups.pending && now-followups.sent >= FOLLOWUP_RECEIPT_MS) {
        followups.pending = 0;
        memset(followups.pending_draft,0,sizeof followups.pending_draft);
        set_status("reply_followup_unconfirmed");
    }
    if (window_get(WIN_FOLLOWUPS)->open) {
        if (followup_view.pending && now-followup_view.sent >= FOLLOWUP_RECEIPT_MS) {
            followup_view.pending = 0;
            followup_view.status = T_reply_followup_unconfirmed;
            dirty = true;
        }
        if (followup_view.refresh && !followup_view.pending && !*followup_view.revision &&
            online && !screen_guard_active() && !power_waiting()) {
            followup_view.refresh = false;
            followup_view_send(QUEUE_LIST,active);
        }
        return;
    }
    if (!followups.ready || followups.pending || !online || !desktop_agent() || chat_history_page ||
        desktop_reply_busy() || desktop_waiting("NOz<@") || screen_guard_active() || power_waiting()) return;
    char dispatch[96];
    snprintf(dispatch,sizeof dispatch,"dispatch\t%" PRIu64 "\t%s\t%s",
             linux_retention_ms()+FOLLOWUP_WAIT_MS,active,followups.next);
    followups.ready = false;
    send_frame(DESKTOP_REPLY_FOLLOWUP_FRAME,dispatch);
}
#endif

static bool request_reply_stop(const char *target) {
    if (!online || !*answer_id)
        return false;
#ifdef AGENTICOS_LINUX
    if (live_reply.stopping) return true;
    live_reply.stopping = true;
    dirty = true;
#endif
    send_frame(ANSWER_CONTROL,target);
    return true;
}
static bool stop_reply(void) { return request_reply_stop(answer_id); }

static void send_reply_instruction(void) {
#ifdef AGENTICOS_LINUX
    if (desktop_open_steer_pending()) return;
#endif
    const char *text = draft;
    while (*text == ' ' || *text == '\t' || *text == '\n' || *text == '\r') ++text;
    if (!*text) return;
    char frame[sizeof answer_id+DRAFT];
    copy(frame,sizeof frame,answer_id);
    append(frame,sizeof frame,"\t");
    append(frame,sizeof frame,draft);
    copy(reply_instruction_pending,sizeof reply_instruction_pending,answer_id);
    send_frame(REPLY_INSTRUCTION,frame);
}
void desktop_set_mode(enum HomeMode mode) {
    mode_menu=false;
    if (mode != home_mode) {
        static const char *const modes[] = {"simple", "advanced", "desktop"};
        action('@',modes[mode]);
    }
#ifdef AGENTICOS_LINUX
    else windows_desktop_restore();
#endif
}
static void home_apply_appearance(enum HomeAppearance type) {
    if (type == home_appearance) return;
    home_appearance=type;
    response_scroll=response_scroll_max=0;
    touch_y=0;
    envelope=0;
    orb_at=0;
    dirty=true;
}
static void home_toggle_menu(void) {
    mode_menu=!mode_menu;
    mode_choice=MODE_COUNT+home_appearance;
    dirty=true;
}
static void home_menu_activate(unsigned choice) {
    mode_menu=false;
    dirty=true;
    if (choice < MODE_COUNT) {
        desktop_set_mode(desktop_menu_mode(choice));
    } else {
        enum HomeAppearance selected=(enum HomeAppearance)(choice-MODE_COUNT);
        if (selected == home_appearance) return;
        home_apply_appearance(selected);
        if (online) send_frame(HOME_APPEARANCE,home_appearances[selected].name);
    }
}

unsigned desktop_locale(void) { return lang; }
const char *desktop_locale_name(unsigned index) {
    return catalog[index < UI_LANGUAGE_COUNT ? index : 0][T_language_name];
}
#ifdef AGENTICOS_LINUX
const char *desktop_locale_tag(unsigned index) {
    return locale_tags[index < UI_LANGUAGE_COUNT ? index : 0];
}
#endif
static unsigned locale_index(const char *tag) {
    for (unsigned i = 0; i < UI_LANGUAGE_COUNT; i++)
        if (same(tag, locale_tags[i]))
            return i;
    return 0;
}
void desktop_set_language(unsigned index) {
    if (index >= UI_LANGUAGE_COUNT)
        return;
#ifdef AGENTICOS_LINUX
    if (lang != index) reset_ime(selected_ime[index]);
#endif
    lang = index;
    if (online) {
        send_frame('G', locale_tags[lang]);
        if (apps
#ifdef AGENTICOS_LINUX
            || window_get(WIN_APPS)->open
#endif
        )
            app_language_changed();
    }
    dirty = true;
}
static void toggle_language(void) { desktop_set_language((lang + 1) % UI_LANGUAGE_COUNT); }
void desktop_set_voice(unsigned index) {
    if (index > UI_LANGUAGE_COUNT)
        return;
    voice_lang = index;
    if (online)
        send_frame('J', desktop_voice_follows_system() ? "system" : voice_tag());
    dirty = true;
}
static void toggle_voice(void) { desktop_set_voice((voice_lang + 1) % (UI_LANGUAGE_COUNT + 1)); }
static void submit(void) {
#ifdef AGENTICOS_LINUX
    if (followups.pending && *followups.pending_draft && same(active,followups.pending_thread) &&
        desktop_agent() && !apps && !console && window_focus()==WIN_NONE) return;
#endif
    if (ime && composing[0]) {
        commit_choice(0);
        return;
    }
    bool agent_input = desktop_agent();
#ifdef AGENTICOS_LINUX
    agent_input |= home_mode == HOME_DESKTOP;
    if (agent_input && chat_mode_enabled() && screen_share_receiving_attachment() &&
        !linux_edit_target() && window_focus()==WIN_NONE) return;
#endif
    if (agent_input && !console && !apps && global_memory_command(draft)
#ifdef AGENTICOS_LINUX
        && !linux_edit_target() && window_focus() == WIN_NONE
#endif
    ) {
        if (global_memory_available) action(GLOBAL_MEMORY_FRAME,draft);
        else set_status("memory_unavailable");
        return;
    }
#ifdef AGENTICOS_LINUX
    if (agent_input && !console && !apps && !linux_edit_target() &&
        window_focus() == WIN_NONE && same(draft,"/copy")) {
        draft[0] = 0;
        chat_copy_reply();
        return;
    }
#endif
    if (reply_instruction_editable()) {
        send_reply_instruction();
        return;
    }
    if (console
#ifdef AGENTICOS_LINUX
        || linux_edit_target() == 2
#endif
    )
        console_submit();
    else
        action('Q', draft);
}
#ifdef AGENTICOS_LINUX
void desktop_invalidate(void) { drag_background.valid = false; dirty = true; }
char *desktop_editor(void) { return editor(); }
const char *desktop_conversation_draft(void) { return draft; }
void desktop_workbench_draw_input(int x,int y,int right,bool focused) {
    char candidates_text[160] = {0};
    if (focused && ime && composing[0]) candidate_label(candidates_text,sizeof candidates_text);
    input_draw_line(x,y,right,*candidates_text ? candidates_text : draft,tr(T_draft),focused);
}
void desktop_workbench_send(void) {
    if (home_mode != HOME_DESKTOP || window_focus() != WIN_NONE || desktop_commit_input() ||
        !draft[strspn(draft," \t\r\n")]) return;
    desktop_set_mode(HOME_AGENT);
    submit();
}
void desktop_quick_ask(void) {
    if (!windows_desktop_available()) return;
    if (desktop_simple()) windows_reveal_conversation();
    else {
        quick_ask_pending = online;
        desktop_set_mode(HOME_CONVERSATION);
    }
}
bool desktop_parked_reply_search(void) { return online && parked_reply_search_available; }
bool desktop_pending_reply_search(void) { return online && pending_reply_search_available; }
bool desktop_archived_conversation_search(void) { return online && archive_search_available; }
const char *desktop_quote_target(void) {
    return desktop_agent() && !apps && !console && !details && !busy && !recording &&
           !mode_menu && !*deleting_id && *active ? active : NULL;
}
bool desktop_quote_excerpt(const char *target,const char *title,size_t message,const char *snippet) {
    const char *current = desktop_quote_target();
    if (!current || !same(current,target) || !message || !*snippet) return false;
    char reference[512];
    int n = snprintf(reference,sizeof reference,"%s> %s · #%zu\n> %s\n\n",
                     *draft ? "\n\n" : "",title,message,snippet);
    size_t used = length(draft);
    if (n < 0 || (size_t)n >= sizeof reference || (size_t)n >= sizeof draft-used) return false;
    memcpy(draft+used,reference,(size_t)n+1);
    input_caret_reset();
    dirty = true;
    return true;
}
bool desktop_reply_busy(void) {
    return busy || recording || desktop_waiting("Q") || desktop_open_reply_start_pending();
}
bool desktop_reply_can_stop(void) { return online && *answer_id && !live_reply.stopping; }
bool desktop_reply_is_stopping(void) { return *answer_id && live_reply.stopping; }
bool desktop_request_reply_stop(void) { return stop_reply(); }
bool desktop_reply_stop_run(const char *run) {
    if (!*live_reply.run || strcmp(live_reply.run,run)) return false;
    char target[sizeof answer_id + sizeof live_reply.run];
    snprintf(target,sizeof target,"%s\t%s",answer_id,live_reply.run);
    return request_reply_stop(target);
}
unsigned char desktop_reply_steer_run(const char *run,const char *text,unsigned ticket) {
    if (!online || !*answer_id || !*live_reply.run || strcmp(live_reply.run,run)) return 't';
    if (!*live_reply.thread) return 'n';
    if (live_reply.stopping || !reply_instruction_ready || *reply_instruction_pending) return 'b';
    char frame[REPLY_STEER_TEXT_LIMIT+sizeof answer_id+sizeof live_reply.run+24];
    int bytes = snprintf(frame,sizeof frame,"cli\t%u\t%s\t%s\t%s",ticket,answer_id,run,text);
    if (bytes < 0 || (size_t)bytes >= sizeof frame) return 'a';
    send_frame(REPLY_INSTRUCTION,frame);
    return 's';
}
size_t desktop_reply_live_status(char *out,size_t capacity,bool detailed) {
    if (!online) return 0;
    if (!*answer_id || !*live_reply.run) {
        if (!capacity) return 0;
        out[0] = *answer_id ? 'u' : 'n';
        return 1;
    }
    uint64_t now = hal.millis();
    unsigned long long elapsed = now >= live_reply.started ? now-live_reply.started : 0;
    char extra[48] = "";
    enum ReplyQuestionPhase phase = reply_question_phase();
    if (detailed && !live_reply.stopping && phase != REPLY_QUESTION_NONE)
        snprintf(extra,sizeof extra,"\t%s\t%llu",
                 phase == REPLY_QUESTION_SUBMITTING ? "submitting" : "waiting",
                 (unsigned long long)reply_question_wait_ms(now));
    int size = snprintf(out,capacity,"s\t%s\t%s\t%llu\t%s%s\n",
                        live_reply.run,live_reply.thread,elapsed,live_reply.stopping ? "stopping" : "running",extra);
    if (size < 0 || (size_t)size >= capacity) return 0;
    size_t tools = tool_log_active_lines(out+size,capacity-(size_t)size);
    return tools == SIZE_MAX ? 0 : (size_t)size+tools;
}
bool desktop_reply_selection(char *out,size_t capacity) {
    if (!*active || !*resume_run || reply_parked) return false;
    int written = snprintf(out,capacity,"%s\t%s",active,resume_run);
    return written > 0 && (size_t)written < capacity;
}
bool desktop_conversation_search_allowed(void) {
    if (desktop_official_agent()) return false;
    return desktop_agent() && !apps && !console && !details && !windows_desktop_showing() &&
           window_focus() == WIN_NONE;
}
bool desktop_chat_message_at(int x,int y,struct ChatMessageTarget *target) {
    if (desktop_official_agent()) return false;
    if (!chat_branch_available()) return false;
    struct DockWorkspace area = desktop_chat_workspace(width,height);
    for (int i = count-1; i >= 0; --i) {
        if (!chat_branch.index[i] ||
            !control_contains(chat_branch.message_region[i],x-area.x,y-area.y)) continue;
        *target = (struct ChatMessageTarget){.message=chat_branch.index[i],.revision=chat_branch.revision,
                                            .has_trace=chat_branch.trace[i],
                                            .editable_prompt=history[i].role == 'u' && conversation_draft_enabled()};
        copy(target->thread,sizeof target->thread,active);
        return true;
    }
    return false;
}
bool desktop_chat_message_available(const struct ChatMessageTarget *target,bool trace) {
    if (!target->message || !chat_branch_available() || target->revision != chat_branch.revision ||
        !same(target->thread,active)) return false;
    for (int i = 0; i < count; ++i)
        if (chat_branch.index[i] == target->message) return trace ? chat_branch.trace[i] : !chat_paging.pending;
    return false;
}
void desktop_chat_fork(const struct ChatMessageTarget *target,bool edit_prompt) {
    if ((!edit_prompt || target->editable_prompt) && desktop_chat_message_available(target,false)) {
        chat_branch_request(edit_prompt ? "edit-branch" : "branch",target->message);
    }
}
void desktop_chat_copy_reference(const struct ChatMessageTarget *target) {
    if (!desktop_chat_message_available(target,false)) return;
    char text[80];
    int size=snprintf(text,sizeof text,"agenticos:conversation/%s#%zu",target->thread,target->message);
    if (size>0 && (size_t)size<sizeof text && clipboard_copy(text))
        set_status("chat_reference_copied");
}
const char *desktop_chat_selection(void) {
    if (!desktop_agent() || apps || console || details || desktop_official_agent() ||
        window_focus()!=WIN_NONE || windows_desktop_showing() || screen_guard_active()) return NULL;
    if (!draft_focused) return transcript.shown && transcript.epoch==chat_epoch &&
        *transcript_selection ? transcript_selection : NULL;
    const char *text=chat_image_row() ? chat_visible_prompt() : draft;
    size_t lo,hi;
    static char selected[DRAFT];
    if (!draft_range(text,&lo,&hi) || hi-lo>=sizeof selected) return NULL;
    memcpy(selected,text+lo,hi-lo);
    selected[hi-lo]=0;
    return selected;
}
char *desktop_clipboard_editor(void) {
    enum WinId target = window_focus();
    if (target == WIN_MEMORY) return memory_view_editor();
    if (target == WIN_DESKTOP_NAME) return shell_desktop_name_editor();
    if (target == WIN_THREAD_OPTIONS) return thread_options_editor();
    if (target == WIN_QUICK_LAUNCH) return quick_launch_editor();
    if (target == WIN_INPUT) return linux_keyboard_editor();
    if (target == WIN_CLIPBOARD_HISTORY) return clipboard_view_editor();
    if (target == WIN_CHARACTERS) return character_view_editor();
    if (target == WIN_FILES) return files_editor();
    if (target == WIN_VIDEO) return video_view_editor();
    if (target == WIN_MEDIA) return media_view_editor();
    if (target == WIN_FILE_PICKER) return file_picker_editor();
    if (target == WIN_PLANS) return plan_editor();
    if (target == WIN_REPLY_QUESTION) return reply_question_editor();
    if (target == WIN_FOLLOWUPS) return desktop_followup_editor();
    if (target == WIN_TIME) return clock_timer_editor();
    if (target == WIN_MONITOR) return monitor_search_editor();
    if (target == WIN_GIT_STATUS) return git_view_editor();
    if (target == WIN_HARDWARE) return hardware_search_editor();
    if (target == WIN_WIFI) return linux_network_name_editor();
    if (target == WIN_TOOL_LOG) return tool_log_editor();
    if (target == WIN_TERMINAL) return terminal_input_editor();
    if (target == WIN_APPS) return app_opened() ? editor() : app_search_editor();
    if (target == WIN_CONSOLE) return editor();
    if (target == WIN_NONE && agent_focused()) return agent_input;
    if (target == WIN_NONE && shell_workbench_editing()) return draft;
    if (target == WIN_NONE && !windows_desktop_showing() && (!busy || reply_instruction_editable()) &&
        (desktop_agent() || console || (apps && app_opened())))
        return editor();
    return NULL;
}
void desktop_clipboard_paste(const char *text) {
    if (agent_focused()) {
        desktop_discard_input();
        terminal_agent_text(text,true);
        return;
    }
    char *out = desktop_clipboard_editor();
    if (!out) return;
    if (*composing) commit_choice(0);
    if (window_focus()==WIN_FOLLOWUPS) { followup_insert(text); return; }
    editor_insert(out,text);
    if (window_focus() == WIN_QUICK_LAUNCH || window_focus() == WIN_INPUT || window_focus() == WIN_TOOL_LOG ||
        window_focus() == WIN_CLIPBOARD_HISTORY || window_focus() == WIN_THREAD_OPTIONS || window_focus() == WIN_DESKTOP_NAME ||
        window_focus() == WIN_CHARACTERS || window_focus() == WIN_HARDWARE || window_focus() == WIN_GIT_STATUS ||
        (window_focus() == WIN_APPS && app_search_editor()))
        for (char *p = out; *p; ++p) if (*p == '\n' || *p == '\t') *p = ' ';
    draft_focused = true;
    dirty = true;
}

/* 各語系將慣用輸入法優先排列，切換字碼不必更動介面語言。 */
static const unsigned locale_ime[UI_LANGUAGE_COUNT][6] = {
    {IME_ABC, IME_ZHUYIN, IME_SMART_ZHUYIN, IME_CANGJIE, IME_JAPANESE, IME_KOREAN},
    {IME_ABC, IME_CANGJIE, IME_ZHUYIN, IME_SMART_ZHUYIN, IME_JAPANESE, IME_KOREAN},
    {IME_ABC, IME_JAPANESE, IME_KOREAN, IME_ZHUYIN, IME_SMART_ZHUYIN, IME_CANGJIE},
    {IME_ABC, IME_KOREAN, IME_JAPANESE, IME_ZHUYIN, IME_SMART_ZHUYIN, IME_CANGJIE}
};
static const unsigned input_labels[] = {
    T_ime_en, T_cangjie, T_ime_zhuyin, T_ime_romaji, T_ime_hangul, T_ime_smart_zhuyin
};
static void reset_ime(unsigned method) {
    ime = method;
    composing[0] = 0;
    use_katakana = false;
    candidates();
}
unsigned desktop_input_count(void) { return sizeof locale_ime[0] / sizeof locale_ime[0][0]; }
const char *desktop_input_name(unsigned index) {
    return index == 0 ? "ABC" :
           index < desktop_input_count() ? tr(input_labels[locale_ime[lang][index]]) : "";
}
const char *desktop_keyboard_method(unsigned index) {
    /* 選單保留語言自稱，無論使用哪種介面語言都能辨識。 */
    static const char *const names[] = {
        [IME_ABC]="English (US)", [IME_CANGJIE]="繁體中文 · 倉頡",
        [IME_ZHUYIN]="繁體中文 · 注音", [IME_SMART_ZHUYIN]="繁體中文 · 智慧注音",
        [IME_JAPANESE]="日本語 · ローマ字", [IME_KOREAN]="한국어 · 로마자"
    };
    return index < desktop_input_count() ? names[locale_ime[lang][index]] : "";
}
static const char *ime_id(unsigned method) {
    static const char *const ids[] = {
        [IME_ABC] = "abc", [IME_CANGJIE] = "cangjie", [IME_ZHUYIN] = "zhuyin",
        [IME_JAPANESE] = "japanese-romaji", [IME_KOREAN] = "korean-romaja",
        [IME_SMART_ZHUYIN] = "smart-zhuyin",
    };
    return method < sizeof ids / sizeof ids[0] ? ids[method] : "";
}
const char *desktop_input_id(unsigned index) {
    return index < desktop_input_count() ? ime_id(locale_ime[lang][index]) : "";
}
static void restore_input_method(const char *text) {
    for (unsigned l=0;l<UI_LANGUAGE_COUNT;l++) {
        const char *method=skip_prefix(text,locale_tags[l]);
        if (!method || *method!='\t') continue;
        for (unsigned i=0;i<desktop_input_count();i++) {
            unsigned value=locale_ime[l][i];
            if (!same(method+1,ime_id(value))) continue;
            selected_ime[l]=value;
            if (i) preferred_ime[l]=i;
            if (lang==l && ime!=value) reset_ime(value);
            return;
        }
    }
}
unsigned desktop_input_option(void) {
    for (unsigned i = 0; i < desktop_input_count(); i++)
        if (ime == locale_ime[lang][i]) return i;
    return 0;
}
void desktop_select_input(unsigned index) {
    if (index >= desktop_input_count()) return;
    if (index) preferred_ime[lang] = index;
    unsigned method=locale_ime[lang][index];
    if (ime != method) reset_ime(method);
    if (selected_ime[lang]!=method) {
        selected_ime[lang]=method;
        if (online) {
            char preference[64];
            snprintf(preference,sizeof preference,"%s\t%s",locale_tags[lang],ime_id(method));
            send_frame(INPUT_METHOD_FRAME,preference);
        }
    }
    input_caret_reset();
    dirty = true;
}
static void toggle_input(void) {
    if (desktop_input_count() > 1)
        desktop_select_input(ime ? 0 : preferred_ime[lang] ? preferred_ime[lang] : 1);
}
bool desktop_input_composing(void) { return composing[0] != 0; }
bool desktop_commit_input(void) {
    if (!composing[0]) return false;
    commit_choice(0);
    dirty = true;
    return true;
}
void desktop_discard_input(void) {
    reset_ime(ime);
    input_caret_reset();
    dirty = true;
}
void desktop_input_preview(char *buf, size_t cap) { candidate_label(buf, cap); }
unsigned desktop_keyboard_candidates(void) {
    if (!*composing || (!desktop_clipboard_editor() &&
        !(window_focus() == WIN_TEXT_EDITOR && text_editor_editing()))) return 0;
    if (ime == IME_CANGJIE || ime == IME_ZHUYIN || (ime == IME_SMART_ZHUYIN && choice_count)) {
        unsigned limit = SMART_PAGE;
        return choice_count - choice_page > limit ? limit : choice_count - choice_page;
    }
    return 1;
}
void desktop_keyboard_candidate(unsigned index,char *buf,size_t cap) {
    if (!cap) return;
    buf[0] = 0;
    if (index >= desktop_keyboard_candidates()) return;
    if (ime == IME_CANGJIE || ime == IME_ZHUYIN || (ime == IME_SMART_ZHUYIN && choice_count))
        append_unicode(buf,cap,choices[choice_page + index]);
    else candidate_label(buf,cap);
}
void desktop_choose_candidate(unsigned index) {
    if (index >= desktop_keyboard_candidates()) return;
    if (ime==IME_SMART_ZHUYIN && choice_count) {
        // 選字先更新組字，避免把同一次 Enter 傳進終端或送出對話。
        smart_edit.locked[smart_start()]=choices[choice_page+index];
        smart_finish_reading();
        candidates();
    } else commit_index(index);
    input_caret_reset();
    dirty = true;
}
unsigned desktop_candidate_index(void) {
    return choice_count ? smart_choice - choice_page : 0;
}
const char *desktop_kana_target(void) {
    return ime == IME_JAPANESE && *composing ? (use_katakana ? "あ" : "ア") : NULL;
}
void desktop_toggle_kana(void) {
    if (!desktop_kana_target()) return;
    use_katakana = !use_katakana;
    input_caret_reset();
    dirty = true;
}
bool desktop_candidate_paged(void) {
    return choice_count > SMART_PAGE;
}
bool desktop_more_candidates(void) {
    if (!desktop_keyboard_candidates()) return false;
    if (ime == IME_SMART_ZHUYIN && !choice_count) {
        unsigned sample[2];
        return smart_options(sample, 2) > 1;
    }
    return choice_count > SMART_PAGE;
}
// 依完整詞句取得預設字，只替換游標對應的音節。多音字可能只出現在詞庫。
static void smart_navigate(unsigned scan) {
    if (!choice_count) {
        unsigned count = smart_options(choices + 1, sizeof choices / sizeof choices[0] - 1);
        if (!count) return;
        smart_preview(true);
        const char *p = smart_zhuyin_preview + smart_edit.byte[smart_start()];
        if (!*p) return;
        choices[0] = next_unicode(&p);
        choice_count = 1;
        for (unsigned i = 1; i <= count; ++i)
            if (choices[i] != choices[0]) choices[choice_count++] = choices[i];
        smart_choice = choice_page = 0;
        if (scan != KEY_PAGEDOWN) return;
    }
    if (scan == KEY_UP) smart_choice = smart_choice ? smart_choice - 1 : choice_count - 1;
    else if (scan == KEY_DOWN) smart_choice = (smart_choice + 1) % choice_count;
    else if (scan == KEY_PAGEUP) {
        if (!choice_page) return;
        smart_choice = choice_page - SMART_PAGE;
    } else {
        if (choice_page + SMART_PAGE >= choice_count) return;
        smart_choice = choice_page + SMART_PAGE;
    }
    choice_page = smart_choice / SMART_PAGE * SMART_PAGE;
    if (ime==IME_SMART_ZHUYIN) smart_preview(true);
    else zhuyin_paged=ime==IME_ZHUYIN;
}
void desktop_cancel_candidate(void) {
    if (ime == IME_SMART_ZHUYIN && choice_count) candidates();
    else desktop_discard_input();
    input_caret_reset();
    dirty = true;
}
void desktop_page_candidates(bool previous) {
    if (!desktop_more_candidates()) return;
    smart_navigate(previous ? KEY_PAGEUP : KEY_TAB);
    input_caret_reset();
    dirty = true;
}
unsigned desktop_key_legend(char c) {
    if (!desktop_zhuyin_keyboard()) return 0;
    const unsigned mark[] = {0, 0, 0x02ca, 0x02c7, 0x02cb, 0x02d9};
    unsigned cp = zhuyin_symbol(c);
    return cp ? cp : mark[zhuyin_tone(c)];
}
bool desktop_zhuyin_keyboard(void) {
    return (ime == IME_ZHUYIN || ime == IME_SMART_ZHUYIN) &&
           (desktop_clipboard_editor() || (window_focus() == WIN_TEXT_EDITOR && text_editor_editing()));
}
void desktop_cancel_input_shift(void) { shift_tap = false; }
void desktop_reset_input_keys(void) {
    shifts = shortcut_modifiers = 0;
    shift_tap = num_lock_held = false;
    memset(keypad_held,0,sizeof keypad_held);
}
static unsigned reading_step(unsigned pos,bool forward) {
    if (forward ? !composing[pos] : !pos) return pos;
    if (ime!=IME_JAPANESE && ime!=IME_KOREAN) return forward ? pos+1 : pos-1;
    char text[IME_CANDIDATE_BYTES];
    size_t offsets[IME_CODE_MAX+1];
    ime_reading_map(ime,composing,text,sizeof text,use_katakana,offsets);
    do { pos=forward ? pos+1 : pos-1; } while (offsets[pos]==(size_t)-1);
    return pos;
}
static bool composition_key(unsigned scan) {
    if (ime!=IME_SMART_ZHUYIN) {
        unsigned pos=smart_edit.cursor;
        if (scan==KEY_LEFT || scan==KEY_RIGHT || scan==KEY_HOME || scan==KEY_END) {
            smart_edit.cursor=scan==KEY_HOME ? 0 : scan==KEY_END ? length(composing) :
                              reading_step(pos,scan==KEY_RIGHT);
            return true;
        }
        if (scan==KEY_BACKSPACE || scan==KEY_DELETE) {
            if (scan==KEY_BACKSPACE && pos) smart_remove(pos-1,pos);
            if (scan==KEY_DELETE && composing[pos]) smart_remove(pos,reading_step(pos,true));
            candidates();
            return true;
        }
        if (ime==IME_CANGJIE || ime==IME_ZHUYIN) {
            if (scan==KEY_UP || scan==KEY_DOWN || scan==KEY_TAB ||
                scan==KEY_PAGEUP || scan==KEY_PAGEDOWN) {
                if (choice_count) smart_navigate(scan==KEY_TAB && shifts ? KEY_PAGEUP : scan);
                return true;
            }
            char num=keypad_character(scan);
            bool choosing=ime==IME_CANGJIE || zhuyin_paged || zhuyin_tone(composing[length(composing)-1]);
            if (choice_count && choosing && ((scan>=KEY_1 && scan<=KEY_7) || (num>='1' && num<='7'))) {
                desktop_choose_candidate(num ? (unsigned)(num-'1') : scan-KEY_1);
                return true;
            }
        }
    }
    if (ime==IME_SMART_ZHUYIN && (scan==KEY_LEFT || scan==KEY_RIGHT || scan==KEY_HOME || scan==KEY_END)) {
        if (choice_count) desktop_choose_candidate(smart_choice-choice_page);
        smart_finish_reading();
        if (scan==KEY_LEFT) smart_edit.cursor=smart_start();
        if (scan==KEY_RIGHT) smart_edit.cursor=smart_end(smart_edit.cursor);
        if (scan==KEY_HOME) smart_edit.cursor=0;
        if (scan==KEY_END) smart_edit.cursor=length(composing);
        candidates();
        return true;
    }
    if (ime==IME_SMART_ZHUYIN && (scan==KEY_DELETE || scan==KEY_BACKSPACE)) {
        unsigned pos=smart_edit.cursor;
        if (scan==KEY_DELETE) {
            if (composing[pos]) smart_remove(pos,smart_end(pos));
        } else if (pos) {
            unsigned start=smart_start();
            smart_edit.locked[start]=0;
            smart_remove(pos-1,pos);
        }
        candidates();
        return true;
    }
    if (scan == KEY_ESCAPE) {
        desktop_cancel_candidate();
    } else if (ime==IME_SMART_ZHUYIN && choice_count && (scan==KEY_0 || scan==KEY_KP_0)) {
        return true;
    } else if (ime==IME_SMART_ZHUYIN && choice_count &&
               (scan==KEY_ENTER || scan==KEY_KP_ENTER || (scan>=KEY_1 && scan<=KEY_9) ||
                (keypad_character(scan)>='1' && keypad_character(scan)<='9'))) {
        char digit=keypad_character(scan);
        unsigned index = scan==KEY_ENTER || scan==KEY_KP_ENTER ? smart_choice-choice_page :
                         digit ? (unsigned)(digit-'1') : scan-KEY_1;
        desktop_choose_candidate(index);
    } else if (ime==IME_SMART_ZHUYIN && (scan==KEY_PAGEUP || scan==KEY_PAGEDOWN)) {
        smart_navigate(scan);
    } else if (scan == KEY_ENTER || scan == KEY_KP_ENTER) {
        commit_choice(0);
    } else if (scan == KEY_TAB && ime == IME_JAPANESE) {
        desktop_toggle_kana();
    } else if (scan == KEY_TAB || scan == KEY_UP || scan == KEY_DOWN) {
        if (ime == IME_SMART_ZHUYIN) smart_navigate(scan==KEY_TAB && shifts ? KEY_PAGEUP : scan);
        else return false;
    } else return false;
    return true;
}
static bool native_input_key(char c) {
    size_t size = length(composing);
    if (!size) smart_edit.cursor=0;
    if (ime == IME_SMART_ZHUYIN) {
        if (!size) {
            smart_edit=(struct ZhuyinEdit){0};
            choice_count=choice_page=0;
        }
        if (choice_count) {
            if (c >= '1' && c <= '9') {
                desktop_choose_candidate((unsigned)(c - '1'));
                return true;
            }
            if (c == ' ') { commit_choice(0); return true; }
            if (c >= 32) desktop_choose_candidate(smart_choice-choice_page);
        }
        unsigned pos=smart_edit.cursor;
        bool pending=pos && !zhuyin_tone(composing[pos-1]);
        if (zhuyin_symbol(c) || (pending && zhuyin_tone(c))) {
            bool separate=pending && pos-smart_start()==3 && zhuyin_symbol(c);
            // 保留一格供移動游標時補完第一聲。
            if (length(composing)+1+separate>=IME_CODE_MAX) {
                commit_choice(0);
                if (!zhuyin_symbol(c)) return true;
            } else if (separate) smart_insert(' ');
            smart_insert(c);
        } else if (size && c == ' ') {
            commit_choice(0);
        } else {
            if (size && c >= 32) commit_choice(0);
            return false;
        }
        candidates();
        return true;
    }
    if (ime == IME_ZHUYIN) {
        bool choosing = size && (zhuyin_paged || zhuyin_tone(composing[size - 1]));
        if (choosing && (c == ' ' || (c >= '1' && c <= '5'))) {
            if (c==' ') commit_choice(0); else commit_index((unsigned)(c-'1'));
            return true;
        }
        if (zhuyin_symbol(c)) {
            if (smart_edit.cursor==size && (choosing || size == 3)) {
                commit_choice(0);
                size = length(composing);
            }
            if (size<3 || (size==3 && zhuyin_tone(composing[size-1]))) smart_insert(c);
        } else if (size && zhuyin_tone(c)) {
            smart_edit.cursor=size;
            if (zhuyin_tone(composing[size-1])) composing[size-1]=c;
            else smart_insert(c);
        } else return false;
        candidates();
        return true;
    }
    if (ime != IME_JAPANESE && ime != IME_KOREAN) return false;
    if (size && c == '\t' && ime == IME_JAPANESE) {
        desktop_toggle_kana();
        return true;
    }
    if ((c >= 'a' && c <= 'z') || c == '\'' || c == '-') {
        if (size == IME_CODE_MAX) commit_choice(0);
        smart_insert(c);
        return true;
    }
    if (size && c >= 32) {
        commit_choice(0);
        return c == ' ';
    }
    return false;
}
#endif

#ifdef AGENTICOS_LINUX
const char *desktop_account_label(void) { return account; }
const char *desktop_thread_id(void) { return active; }
const char *desktop_running_tools(void) { return tool_activity; }
/* 只有最後一次繪出的訊息區接收滾輪。輸入列、工具列和側欄各自處理。 */
static enum ChatPageDirection chat_history_wheel(int y,int lines,int step) {
    if (!lines || y < chat_scroll_top || y >= chat_scroll_bottom || chat_paging.pending)
        return CHAT_PAGE_DIRECTIONS;
    /* 抵達邊界時先停在本頁，下一次同方向滾動才翻頁。短頁仍可直接翻頁。 */
    if (chat_history_overflow) {
        int next = clamp(scroll - clamp(lines,-20,20) * step, 0, chat_scroll_max);
        if (next != scroll) {
            scroll = next;
            dirty = true;
            return CHAT_PAGE_DIRECTIONS;
        }
    }
    if (lines < 0 && chat_paging.older) return CHAT_PAGE_OLDER;
    if (lines > 0 && chat_paging.newer) return CHAT_PAGE_NEWER;
    return CHAT_PAGE_DIRECTIONS;
}
static bool chat_bar_pointer(int x,int y,bool down,uint64_t now) {
    if (!chat_history_overflow || !chat_bar.last) {
        chat_bar_input.dragging = false;
        return false;
    }
    size_t first = (size_t)clamp(chat_scroll_max-scroll,0,chat_scroll_max);
    if (chat_bar_input.dragging) {
        if (!scroll_bar_motion(chat_bar,&chat_bar_input,y,down,now,&first) && down) return true;
    } else if (!down || !scroll_bar_press(chat_bar,&chat_bar_input,x,y,now,&first)) return false;
    scroll = chat_scroll_max - (int)first;
    dirty = true;
    return true;
}
void desktop_home_scroll(int x,int y,int lines) {
    if (desktop_official_agent()) { terminal_agent_scroll(-clamp(lines,-20,20)*3); return; }
    if (desktop_agent() && !apps && !console && !mode_menu && !details && lines) {
        struct DockWorkspace area = desktop_chat_workspace(width,height);
        x -= area.x;
        y -= area.y;
        if (x < 0 || x >= area.w || y < 0 || y >= area.h) return;
        if (x < agent_sidebar_width(area.w)) {
            if (y >= THREAD_LIST_Y && y < area.h - SIDE_BOTTOM &&
                (lines < 0 ? threads_prev : threads_next))
                action('<', lines < 0 ? "prev" : "next");
        } else {
            if (transcript.shown && control_contains(transcript.bounds,x,y)) {
                transcript_scroll(clamp(lines,-20,20)*linux_font_pixels(24));
                return;
            }
            enum ChatPageDirection page = chat_history_wheel(y, lines, linux_font_pixels(24));
            if (page != CHAT_PAGE_DIRECTIONS) chat_page_request(page);
        }
        return;
    }
    if (!desktop_simple() || apps || console || mode_menu || !home_reading() ||
        y < home_read_top() || y >= home_read_bottom()) return;
    if (!home_classic() && (x < home_read_left() || x >= width-home_read_left())) return;
    response_scroll=clamp(response_scroll+clamp(lines,-20,20)*36,0,response_scroll_max);
    dirty=true;
}
bool desktop_edit_hit(int x, int y) {
    if (desktop_official_agent()) return false;
    if (home_mode == HOME_DESKTOP) return shell_workbench_focus_prompt(x,y,width,height);
    if (windows_desktop_showing() ||
        (desktop_simple() && !apps && !console)) return false;
    struct DockWorkspace area = desktop_chat_workspace(width,height);
    x -= area.x;
    y -= area.y;
    int width = area.w, height = area.h;
    if (x <= SIDE + 20)
        return false;
    if (console)
        return y >= height - 90 && y < height - 45;
    if (apps)
        return app_opened() && y >= height - 130 && y < height - 85;
    struct ControlRect field = chat_compose_field(width,height);
    field.w = chat_text_right(width,height)-field.x;
    if (*chat_file) { field.y+=CHAT_FILE_ROW; field.h-=CHAT_FILE_ROW; }
    if (chat_attach_box(width,height).w) field=chat_text_box(width,height);
    bool hit = control_contains(field,x,y);
    if (hit) {
        draft_focused=true;
        if (*composing) desktop_commit_input();
        const char *text=chat_image_row() ? chat_visible_prompt() : draft;
        bool boxed=chat_attach_box(width,height).w!=0;
        int left=field.x+(boxed ? 9 : 18),limit=field.w-18-CARET_WIDTH;
        int top=field.y+(boxed ? 6 : 13),bottom=field.y+field.h-(boxed ? 4 : 9);
        char before[DRAFT];
        size_t pos=draft_offset(text);
        memcpy(before,text,pos);
        before[pos]=0;
        int row=bottom-wrapped_text(0,0,limit,before,1,0,INK).height;
        if (row>top) row=top;
        size_t start=wrapped_offset(text,x-left,y-row,limit);
        draft_tail=strlen(text)-start;
        draft_mark=(__typeof__(draft_mark)){held,false,start,left,row,limit};
        input_caret_reset();
    }
    return hit;
}
void linux_pointer_middle(void) {
    bool asleep = screen_saver_active();
    screen_idle_activity(hal.millis());
    int x = pointer_x, y = pointer_y - LINUX_STATUS_HEIGHT;
    if (asleep || held || power_waiting() || screen_guard_active() || *deleting_id ||
        mode_menu || screenshot_selecting() || color_meter_selecting() || y < 0 ||
        window_fullscreen_id()!=WIN_NONE || windows_switcher_active() || windows_adjusting() ||
        shell_menu_active() || linux_context_menu_active() || screenshot_overlay_hit(x,y,width,NULL) ||
        smart_panel_hit(x,y,false) || linux_control_hints_blocked(x,y,width,height) ||
        windows_minimized_at(x,y,NULL)!=WIN_NONE || window_at(x,y)!=WIN_BROWSER ||
        file_picker_belongs_to(WIN_BROWSER)) return;
    const struct Window *p = window_get(WIN_BROWSER);
    browser_pointer_middle(x-p->x-2,y-p->y-36,p->w-4,p->h-40);
}
void linux_pointer_context(void) {
    if(screen_saver_active()){screen_idle_activity(hal.millis());return;}
    if (color_meter_selecting()) { color_meter_cancel(true); return; }
    if (power_waiting() || screen_guard_active() ||
        *deleting_id || mode_menu || held || screenshot_selecting() ||
        screenshot_overlay_hit(pointer_x,pointer_y-LINUX_STATUS_HEIGHT,width,NULL))
        return;
    screen_idle_activity(hal.millis());
    if (window_fullscreen_id()!=WIN_NONE) {
        struct RemoteViewer *viewer=remote_viewer(window_fullscreen_id());
        if (viewer && !windows_switcher_active())
            remote_viewer_context(viewer,pointer_x,pointer_y,width,height+LINUX_STATUS_HEIGHT);
        return;
    }
    if (shell_menu_active()) { shell_menu_close(); return; }
    if (pointer_y < LINUX_STATUS_HEIGHT) {
        struct ControlRect hit;
        if (shell_bar_hint(pointer_x,width,&hit)==T_net_title) linux_network_context(pointer_x,width,height);
        return;
    }
    if (windows_desktop_showing() && home_mode != HOME_DESKTOP) return;
    struct DockWorkspace area = desktop_chat_workspace(width,height);
    if (desktop_conversation_search_allowed() &&
        open_thread_options(thread_row_at(pointer_x-area.x,pointer_y-LINUX_STATUS_HEIGHT-area.y,area.w,area.h))) return;
    linux_context_menu(pointer_x, pointer_y - LINUX_STATUS_HEIGHT, width, height);
    dirty = true;
}
void linux_pointer_wheel(int lines) {
    if(lines && screen_saver_active()){screen_idle_activity(hal.millis());return;}
    if (lines) screen_idle_activity(hal.millis());
    if (screenshot_overlay_hit(pointer_x,pointer_y-(int)desktop_bar_height,width,NULL)) return;
    if (window_fullscreen_id() != WIN_NONE) {
        struct RemoteViewer *viewer=remote_viewer(window_fullscreen_id());
        if (windows_switcher_active()) windows_switcher_scroll(pointer_x,pointer_y,-lines);
        else if (viewer && !*deleting_id && !mode_menu && !screenshot_selecting() && !color_meter_selecting())
            remote_viewer_wheel(viewer,pointer_x,pointer_y,width,height+LINUX_STATUS_HEIGHT,-lines);
        return;
    }
    if (pointer_y < LINUX_STATUS_HEIGHT || power_waiting() || screen_guard_active() ||
        *deleting_id || mode_menu || screenshot_selecting() || color_meter_selecting()) return;
    if (lines && smart_panel_hit(pointer_x,pointer_y-LINUX_STATUS_HEIGHT,false)) {
        desktop_page_candidates(lines>0);
        return;
    }
    linux_window_scroll(pointer_x,pointer_y-LINUX_STATUS_HEIGHT,-lines);
}
static void pointer_event(int x, int y, bool pressed) {
    pointer_x = clamp(x, 0, width - 1);
    pointer_y = clamp(y, 0, height + LINUX_STATUS_HEIGHT - 1);
    if (pressed && !held) {
        transcript_selection[0]=0;
        draft_mark.selected=draft_mark.dragging=false;
    }
    if (held && (transcript_drag || draft_mark.dragging)) {
        int px=pointer_x-chat_viewport.x,py=pointer_y-LINUX_STATUS_HEIGHT-chat_viewport.y;
        if (desktop_agent() && !screen_guard_active() && !power_waiting() && window_focus()==WIN_NONE) {
            if (transcript_drag)
                transcript_pointer(pressed ? WEB_EDITOR_POINTER_MOVE : WEB_EDITOR_POINTER_UP,px,py);
            else if (draft_focused) {
                const char *text=chat_image_row() ? chat_visible_prompt() : draft;
                size_t end=wrapped_offset(text,px-draft_mark.left,py-draft_mark.top,draft_mark.limit);
                draft_tail=strlen(text)-end;
                draft_mark.selected=end!=draft_mark.anchor;
                dirty=true;
            }
        }
        if (!pressed) draft_mark.dragging=transcript_drag=false;
        held=pressed;
        return;
    }
    if (transcript.shown && chat_web && chat_web->hover) {
        struct ControlRect b=transcript.bounds;
        int hx=pointer_x-chat_viewport.x-b.x,hy=pointer_y-LINUX_STATUS_HEIGHT-chat_viewport.y-b.y;
        bool over=hx>=0 && hy>=0 && hx<b.w && hy<b.h && !windows_desktop_showing() &&
                  !screen_guard_active() && !shell_menu_active() && !linux_context_menu_active();
        chat_web->bind(true);
        chat_web->hover(over ? hx*(int)transcript.sw/b.w : -1,over ? hy*(int)transcript.sh/b.h : -1);
        chat_web->bind(false);
    }
    if (chat_bar_input.dragging) {
        if (held && desktop_agent() && !power_waiting() && !screen_guard_active() && !mode_menu &&
            !*deleting_id && !screenshot_selecting() && !color_meter_selecting() &&
            window_fullscreen_id() == WIN_NONE && !windows_desktop_showing() &&
            chat_bar_pointer(pointer_x-chat_viewport.x,pointer_y-LINUX_STATUS_HEIGHT-chat_viewport.y,
                             pressed,hal.millis())) {
            held = pressed;
            return;
        }
        chat_bar_input.dragging = false;
    }
    if (color_meter_selecting() && !screen_guard_active() && !power_waiting()) {
        color_meter_pointer(pointer_x,pointer_y,pressed && !held,width,height+LINUX_STATUS_HEIGHT);
        held = pressed;
        return;
    }
    if (pressed && !held && screenshot_overlay_press(pointer_x,pointer_y-(int)desktop_bar_height,width)) {
        held = true;
        return;
    }
    if (screenshot_selecting() && !power_waiting() && !screen_guard_active()) {
        screenshot_pointer(pointer_x,pointer_y,pressed,width);
        held = pressed;
        return;
    }
    if (window_fullscreen_id() != WIN_NONE) {
        struct RemoteViewer *viewer=remote_viewer(window_fullscreen_id());
        if (viewer && held && !windows_switcher_active() && !*deleting_id)
            remote_viewer_drag(viewer,pointer_x,pointer_y,width,height+LINUX_STATUS_HEIGHT,pressed);
        if (pressed && !held && !*deleting_id) linux_fullscreen_tap(pointer_x,pointer_y,width,height+LINUX_STATUS_HEIGHT);
        held = pressed;
        return;
    }
    if (pressed && !held && ((chat_composition_visible() &&
        control_contains(chat_composition,pointer_x,pointer_y-LINUX_STATUS_HEIGHT)) ||
        smart_panel_hit(pointer_x,pointer_y-LINUX_STATUS_HEIGHT,true))) {
        held=true;
        return;
    }
    if (!power_waiting() && !*deleting_id && !mode_menu &&
        keyboard_drag_pointer(pointer_x,pointer_y-LINUX_STATUS_HEIGHT,pressed,pressed && !held,width,height)) {
        held=pressed;
        return;
    }
    if (held && !*deleting_id && !mode_menu &&
        linux_remote_pointer_drag(pointer_x,pointer_y-LINUX_STATUS_HEIGHT,pressed)) {
        mx = pointer_x;
        my = clamp(pointer_y-LINUX_STATUS_HEIGHT,0,height-1);
        held = pressed;
        return;
    }
    if (y < LINUX_STATUS_HEIGHT) {
        if (held && desktop_design_pointer(pointer_x,y-LINUX_STATUS_HEIGHT,pressed,width,height)) { held = pressed; return; }
        if (power_waiting()) { held = pressed; return; }
        if (screen_guard_active()) {
            if (pressed && !held) linux_locked_status_tap(x, width);
            held = pressed;
            return;
        }
        if (pressed && !held) {
            linux_status_tap(x, width);
            dirty = true;
        }
        if (held && linux_window_motion(pointer_x, y - LINUX_STATUS_HEIGHT, pressed, width, height))
            dirty = true;
        held = pressed;
        return;
    }
    on_mouse(x - mx, y - LINUX_STATUS_HEIGHT - my, pressed);
}
void desktop_release_pointer(void){
    transcript_drag=draft_mark.dragging=false;
    chat_bar_input.dragging=false;
    pointer_frame=(struct PointerFrame){0};
    keyboard_drag_cancel();
    desktop_design_cancel_press();
    held=false;
    touch_title_armed=false;
    linux_remote_pointer_drag(pointer_x,pointer_y-LINUX_STATUS_HEIGHT,false);
    shell_menu_close();
    shell_settings_cancel_scroll();
    shell_dock_drag_cancel();
    windows_cancel_move();
    linux_share_cancel();
    files_drag_cancel();
    if (screenshot_selecting()) screenshot_cancel();
    color_meter_cancel(true);
    linux_window_motion(pointer_x,pointer_y-LINUX_STATUS_HEIGHT,false,width,height);
}
void linux_pointer(int x, int y, bool down, bool show_cursor) {
    bool hover = show_cursor && (!pointer_visible || x != pointer_x || y != pointer_y);
    if(screen_saver_active() && (down || hover)){screen_idle_activity(hal.millis());return;}
    bool released = held && !down;
    bool touch_start = !show_cursor && down && !held;
    bool title_menu = !show_cursor && released && touch_title_armed &&
                      hal.millis()-touch_title_started >= TOUCH_TITLE_HOLD_MS &&
                      windows_title_hold_at(x,y-LINUX_STATUS_HEIGHT);
    if (show_cursor || !down) touch_title_armed = false;
    if (hover || down || pointer_frame.last) {
        uint64_t now=hal.millis();
        if ((down || pointer_frame.last) && linux_host_fullscreen_supported())
            pointer_frame_input(&pointer_frame,now,down,desktop_refresh);
        if (hover || down) screen_idle_activity(now);
    }
    if (magnifier_follow(x,y) || pointer_visible != show_cursor || hover)
        moved = true;
    pointer_visible = show_cursor;
    pointer_event(x, y, down);
    app_view_bind(window_focus());
    if (released) app_view_release_pointer();
    if (touch_start && windows_title_hold_at(x,y-LINUX_STATUS_HEIGHT)) {
        touch_title_armed = true;
        touch_title_started = hal.millis();
    }
    if (title_menu) linux_pointer_context();
    int cy = pointer_y-LINUX_STATUS_HEIGHT;
    bool capture_overlay = screenshot_overlay_hit(pointer_x,pointer_y-(int)desktop_bar_height,width,NULL);
    if (!down)
        app_view_hover(pointer_x,cy,show_cursor && cy>=0 && window_is_content(window_focus()) &&
                       !*deleting_id && !mode_menu && !power_waiting() && !screen_guard_active() &&
                       !capture_overlay && !screenshot_selecting() && !color_meter_selecting() &&
                       !linux_control_hints_blocked(pointer_x,cy,width,height) && window_at(pointer_x,cy)==window_focus());
    if (!show_cursor || down || capture_overlay) shell_dock_hover(-1,-1);
    struct ControlHint hint = hovered_control();
    if (hint.title != visible_hint.title || hint.owner != visible_hint.owner ||
        hint.target.x != visible_hint.target.x || hint.target.y != visible_hint.target.y) dirty = true;
    if (show_cursor && (hover || released) && !down && !power_waiting() && !screen_guard_active() && !*deleting_id &&
        !mode_menu && !capture_overlay && !screenshot_selecting() && !color_meter_selecting()) {
        struct RemoteViewer *viewer=remote_viewer(window_fullscreen_id());
        if (viewer) {
            if (windows_switcher_active()) windows_switcher_hover(pointer_x,pointer_y);
            else remote_viewer_hover(viewer,pointer_x,pointer_y,width,height+LINUX_STATUS_HEIGHT);
        } else if (window_fullscreen_id() == WIN_MEDIA) {
            if (windows_switcher_active()) windows_switcher_hover(pointer_x,pointer_y);
            else media_view_fullscreen_reveal();
        } else linux_window_scroll_hover(pointer_x,pointer_y-LINUX_STATUS_HEIGHT);
    }
}
void linux_relative_pointer(int dx, int dy, bool down) {
    linux_pointer(clamp(pointer_x + dx, 0, width - 1),
                  clamp(pointer_y + dy, 0, height + LINUX_STATUS_HEIGHT - 1), down, true);
}
bool linux_pointer_pressed(void) { return held; }
#endif
void on_mouse(int dx, int dy, bool pressed) {
    mx = clamp(mx + dx, 0, width - 1);
    my = clamp(my + dy, 0, height - 1);
#ifndef AGENTICOS_LINUX
    moved = true;
#endif
    bool click = pressed && !held;
#ifdef AGENTICOS_LINUX
    if (desktop_design_pointer(mx,my,pressed,width,height)) { held = pressed; return; }
    if (power_waiting()) { shell_dock_drag_cancel(); held = pressed; return; }
    if (screen_guard_active()) {
        shell_dock_drag_cancel();
        held = pressed;
        if (click) screen_guard_tap(mx, my, width, height);
        return;
    }
#endif
    if (*deleting_id) {
        held=pressed;
        int x=mx-(width-344)/2,y=my-(height-148)/2;
        if (click && y>=102 && y<134) {
            if(x>=182 && x<302){action('z',deleting_id);deleting_id[0]=0;}
            else if(x>=42 && x<162)deleting_id[0]=0;
        }
        dirty=true;return;
    }
#ifdef AGENTICOS_LINUX
    // 前一次放開事件可能由覆蓋層接收，不能讓殘留拖曳吃掉下一次標題列按下。
    if (click) { linux_share_cancel(); app_view_release_pointer(); }
    if (linux_window_motion(mx, my, pressed, width, height) ||
        (click && linux_dock_drag_press(mx,my,width,height))) {
        held = pressed;
        dirty = true;
        return;
    }
#endif
    held = pressed;
    if (desktop_simple() && !apps && !console && pressed && !click && touch_y && home_reading()
#ifdef AGENTICOS_LINUX
        && !windows_desktop_showing()
#endif
    ) {
        response_scroll=clamp(response_scroll+touch_y-my,0,response_scroll_max);
        touch_y=my;
        dirty=true;
    }
    if (!pressed) touch_y=0;
    if (!click)
        return;
#ifdef AGENTICOS_LINUX
    if (linux_surface_tap(mx, my, width, height)) {
        dirty = true;
        return;
    }
    if (home_mode == HOME_DESKTOP) {
        shell_desktop_tap(mx,my,width,height,pointer_visible);
        return;
    }
    if (windows_desktop_showing()) return;
    if (window_focus() == WIN_NONE) draft_focused = false;
    struct DockWorkspace area = desktop_chat_workspace(width,height);
    int local_x = mx-area.x, local_y = my-area.y;
    if (local_x < 0 || local_y < 0 || local_x >= area.w || local_y >= area.h) return;
    int mx = local_x, my = local_y, width = area.w, height = area.h;
    if (desktop_official_agent()) {
        if (control_contains(agent_tool(width,AGENT_PREFS),mx,my)) linux_open_panel(WIN_PROVIDER);
        else if (control_contains(agent_tool(width,AGENT_KEYBOARD),mx,my)) keyboard_toggle();
        else if (control_contains(agent_tool(width,AGENT_RESTART),mx,my)) {
            if (!terminal_agent_copy_link(true)) terminal_agent_retry();
        } else if (my>=AGENT_BAR) terminal_agent_link_at(mx,my-AGENT_BAR,true);
        dirty=true;
        return;
    }
#endif
    if (!apps && !console) {
        int by=home_button_y(), bx=home_button_x(HOME_SETTINGS);
        if(desktop_simple() && my>=by && my<by+HOME_BUTTON && mx>=bx && mx<bx+HOME_BUTTON) {
            home_toggle_menu();
            return;
        }
        if(mode_menu) {
            mode_menu=false; dirty=true;
            int x=home_menu_x();
            if(mx>=x+7 && mx<x+MODE_W-7)
                for (unsigned i=0;i<MODE_COUNT+HOME_APPEARANCES;i++)
                    if (my>=home_menu_row(i) && my<home_menu_row(i)+MODE_ROW) {
                        home_menu_activate(i);
                        break;
                    }
            return;
        }
        if(desktop_simple()) {
#ifdef AGENTICOS_LINUX
            if (reply_question_can_reveal() && control_contains(home_question_box(),mx,my)) {
                reply_question_reveal();
                return;
            }
#endif
            if(home_reading() && mx>=home_clear_x() && mx<home_clear_x()+HOME_CLEAR_SIZE &&
               my>=home_clear_y() && my<home_clear_y()+HOME_CLEAR_SIZE) {
                clear_temporary();
                clearing_temporary=online;
                if(online) send_frame(';',"");
                dirty=true; return;
            }
            bx=home_button_x(HOME_MIC);
            if(my>=by && my<by+HOME_BUTTON && mx>=bx && mx<bx+HOME_BUTTON) {
                if (!stop_reply()) action('?',recording ? "stop" : voice_tag());
            } else if (!home_classic() && (!home_ribbon() || home_reading()) &&
                       my>=home_icon_y(HOME_SPEAKER) && my<home_icon_y(HOME_SPEAKER)+HOME_BUTTON &&
                       mx>=home_button_x(HOME_SPEAKER) && mx<home_button_x(HOME_SPEAKER)+HOME_BUTTON) {
                if (home_can_play()) action(HOME_PLAYBACK,home_playing ? "stop" : "replay");
            }
            else if (home_reading() && my>=home_read_top() && my<home_read_bottom()) touch_y=my;
            dirty=true; return;
        }
    }
#ifdef AGENTICOS_LINUX
    if (!apps && !console && !details && desktop_agent() && (transcript_tap(mx,my) || chat_bar_pointer(mx,my,true,hal.millis()))) return;
    bool send_hit = control_contains(chat_compose_box(width,height,false),mx,my);
    bool second_hit = !chat_attach_box(width,height).w && control_contains(chat_compose_box(width,height,true),mx,my);
    if (!apps && !console && reply_question_can_reveal() && control_contains(chat_question_box(width,height),mx,my)) {
        reply_question_reveal();
        return;
    }
    if (!apps && !console && send_hit && stop_reply()) return;
    if (!apps && !console && !details && followup_offer() &&
        control_contains(chat_followup_box(width,height),mx,my)) { followup_command(false); return; }
    if (!apps && !console && !details && followups.count &&
        control_contains(chat_followup_remove_box(width,height),mx,my)) { followup_open(); return; }
    if (second_hit && reply_instruction_editable()) {
        submit();
        return;
    }
    if (busy && !(recording && !apps && !console && second_hit)) {
#else
    if (!apps && !console && mx >= width - 24 - STOP_REPLY_WIDTH && mx < width - 24 &&
        my >= height - 42 && my < height - 10 && stop_reply())
        return;
    if (reply_instruction_editable() && mx >= width-24-STOP_REPLY_WIDTH-106 &&
        mx < width-24-STOP_REPLY_WIDTH-7 && my >= height-42 && my < height-10) {
        submit();
        return;
    }
    if (busy && !(recording && !apps && mx >= width - 208 && mx < width - 109 &&
                  my >= height - 42 && my < height - 10)) {
#endif
        set_status(recording ? "recording" : "busy");
        return;
    }
    debug("input:click");
    dirty = true;
#ifdef AGENTICOS_LINUX
    int side = agent_sidebar_width(width);
#else
    int side = SIDE;
#endif
    int x = side+26, end = width-24;
#ifdef AGENTICOS_LINUX
    int status_y = chat_status_y(width,height);
    if (!count && !apps && !console && !details && !*draft && !*composing && !*chat_file) {
        struct ControlRect welcome = chat_welcome_box(width,height);
        for (int i=0; i<CHAT_STARTERS; ++i) if (control_contains(chat_starter_box(welcome,i),mx,my)) {
            if (provider_agent_login_needed(agent_provider)) {
                if (i==0) terminal_agent_login(agent_provider);
                return;
            }
            if (chat_starters[i].prompt == T_chat_prompt_edit_image) {
                chat_pick_file(true);
                return;
            }
            copy(draft,sizeof draft,tr(chat_starters[i].prompt));
            draft_focused=true;
            input_caret_reset();
            return;
        }
    }
    struct ChatToolbar tools = chat_toolbar(end);
    struct ControlRect selector=chat_model_box(x,end,width,tools);
    if (selector.w && control_contains(selector,mx,my)) {
        chat_model_menu(area.x+selector.x,area.y+selector.y+selector.h);
        return;
    }
    struct ControlRect choice=chat_choice_box(width,height);
    if (choice.w && control_contains(choice,mx,my)) {
        desktop_commit_input();
        chat_open_choices(chat_image_row() ? CHAT_SIZE : CHAT_EFFORT,area.x+choice.x,area.y+choice.y);
        return;
    }
    bool thumb=chat_mode_enabled() && chat_has_thumb();
    struct ControlRect remove=thumb ? chat_thumb_remove(chat_thumb_box(chat_compose_field(width,height),height)) :
                              chat_source_remove_box(choice);
    if (choice.w && chat_image_row() && chat_image_source() && control_contains(remove,mx,my)) {
        chat_remove_source();
        return;
    }
    if (tools.box[CHAT_VOICE].w && control_contains(tools.box[CHAT_VOICE],mx,my)) { action('V',voice_tag()); return; }
    if (choice.w && chat_image_row()) {
        for (int row=0;row<2;++row) {
            if (!control_contains(chat_keep_box(width,height,row),mx,my)) continue;
            if (chat_image_strength(NULL)) chat_toggle_keep(row);
            else if (!*composing) { pending_keep^=1<<row; chat_save_options(); desktop_invalidate(); }
            return;
        }
    }
    if (control_contains(tools.box[CHAT_STRENGTH],mx,my)) { chat_cycle_strength(); return; }
    struct ControlRect mode=chat_mode_box(width,height);
    if (mode.w && control_contains(mode,mx,my)) { chat_mode_menu(area.x+mode.x,area.y+mode.y); return; }
    if (*chat_file && chat_mode_enabled() && control_contains(thumb ? remove : chat_file_remove_box(chat_compose_field(width,height)),mx,my)) {
        chat_file[0]=0;
        chat_file_changed();
        return;
    }
    if (control_contains(chat_attach_box(width,height),mx,my)) { chat_pick_file(chat_image_prompt(draft)); return; }
    struct ControlRect files_button = chat_files_box(x,tools,width);
    if (!apps && !console && control_contains(files_button,mx,my)) { linux_open_panel(WIN_FILES); return; }
    if (chat_export_tap(mx,my,end,height)) return;
    for (int i=0;i<count;++i) {
        if (control_contains(chat_branch.copy_region[i],mx,my)) {
            chat_copy_message(i);
            return;
        }
    }
    if (chat_branch_available()) {
        if (count && control_contains(chat_branch_button(end),mx,my)) {
            chat_branch_request("branch-latest",0);
            return;
        }
        if (chat_branch.origin && control_contains(chat_origin_button(x,status_y),mx,my)) {
            chat_branch_request("origin",0);
            return;
        }
        for (int i = 0; i < count; ++i) {
            if (chat_branch.images[i].parts == CHAT_IMAGE_PARTS &&
                control_contains(chat_branch.images[i].edit,mx,my)) {
                chat_image_chosen(chat_branch.images[i].path,active);
                return;
            }
            if (chat_branch.images[i].parts == CHAT_IMAGE_PARTS &&
                control_contains(chat_branch.images[i].hit,mx,my)) {
                files_open_image(chat_branch.images[i].path);
                return;
            }
            if (control_contains(chat_branch.outputs[i].hit,mx,my)) {
                tool_log_open_outputs(chat_branch.index[i]);
                return;
            }
        }
    }
#endif
#ifdef AGENTICOS_LINUX
    struct ReplyControls reply = chat_reply_controls(x,end,status_y);
    struct ControlRect recovery=chat_recovery_box(x,reply.status_end,status_y);
    if (recovery.w && control_contains(recovery,mx,my)) {
        if (chat_source_error()) chat_pick_file(true);
        else chat_select_size(chat_standard_size());
        return;
    }
    for (int i=0; i<CHAT_PAGE_DIRECTIONS; ++i) {
        if (!control_contains(reply.history[i],mx,my)) continue;
        chat_page_request(i);
        return;
    }
    if (reply.message && control_contains(reply.trace,mx,my)) {
        tool_log_open_message(reply.message);
        return;
    }
    if (!chat_branch.pending && control_contains(reply.queue,mx,my)) {
        char selection[sizeof active + sizeof resume_run + sizeof "restore\t"];
        snprintf(selection,sizeof selection,"%s\t%s\t%s",reply_parked ? "restore" : "park",active,resume_run);
        send_frame(REPLY_RESUME,selection);
        return;
    }
    bool resume_hit = control_contains(reply.resume,mx,my);
#else
    bool resume_hit = mx >= end - RESUME_WIDTH && mx < end && my >= height - 182 && my < height - 150;
#endif
    if (resume_available() && resume_hit) {
        char selection[sizeof active + sizeof resume_run];
        copy(selection, sizeof selection, active);
        append(selection, sizeof selection, "\t");
        append(selection, sizeof selection, resume_run);
        action(REPLY_RESUME, selection);
        return;
    }
#ifndef AGENTICOS_LINUX
    if (mx >= x && mx < x + 339 && my >= 12 && my < 44) {
        console = mx >= x + 239;
        apps = !console && mx >= x + 136;
        composing[0] = 0;
        if (apps && online)
            app_catalog();
        return;
    }
#endif
    if (mx >= SIDE && console) {
        if (mx >= end - 100 && mx < end && my >= height - 49 && my < height - 17)
            submit();
        return;
    }
    if (mx >= SIDE && apps) {
        app_click(mx, my, width, height);
        return;
    }
    if (mx < side) {
#ifdef AGENTICOS_LINUX
        if (control_contains(sidebar_action(side,false),mx,my)) {
            linux_open_conversation_search();
            return;
        }
        bool previous = threads_prev && control_contains(thread_page_box(side,false),mx,my);
        bool next = threads_next && control_contains(thread_page_box(side,true),mx,my);
        if (previous || next) {
            action('<',previous ? "prev" : "next");
        } else if (control_contains(sidebar_action(side,true),mx,my)) {
#else
        if(my>=THREAD_LABEL_Y-8 && my<THREAD_LABEL_Y+24 &&
           ((threads_prev && mx>=SIDE-78 && mx<SIDE-48) || (threads_next && mx>=SIDE-42 && mx<SIDE-12))) {
            action('<',mx<SIDE-48?"prev":"next");
        } else if (my >= NEW_CHAT_Y && my < NEW_CHAT_Y + 32) {
#endif
            apps = console = false;
            action('N', "");
        }
#ifndef AGENTICOS_LINUX
        else if (my >= 19 && my < 51 && mx >= 14 && mx < SIDE-14) desktop_set_mode(HOME_CONVERSATION);
        else if (my >= height - 164 && my < height - 132)
            toggle_language();
        else if (my >= height - 124 && my < height - 92)
            action(bound ? 'X' : 'A', "");
        else if (bound && my >= height - 84 && my < height - 52)
            action('U', "");
#endif
#ifdef AGENTICOS_LINUX
        else if (thread_row_at(mx,my,width,height) >= 0) {
#else
        else if (my >= THREAD_LIST_Y && my < height-SIDE_BOTTOM &&
                 (my-THREAD_LIST_Y)/THREAD_PITCH < thread_count) {
#endif
            apps = console = false;
            int row=(my-THREAD_LIST_Y)/THREAD_PITCH;
#ifdef AGENTICOS_LINUX
            bool on_options = control_contains(thread_options_box(side,THREAD_LIST_Y+row*THREAD_PITCH),mx,my);
            if (thread_edit_available && on_options) {
                open_thread_menu(row,true);
                return;
            }
            if (threads[row].read.unread) {
                if (chat_branch.pending) return;
                char request[80];
                snprintf(request,sizeof request,"open-unread\t%s\t%u",threads[row].id,threads[row].read.revision);
                action(CONVERSATION_EDIT_FRAME,request);
                return;
            }
#else
            bool on_options = mx>=SIDE-50 && mx<SIDE-10;
#endif
            if (on_options && same(active,threads[row].id) && !busy && online) {
                confirm_thread_delete(threads[row].id,threads[row].title);
            } else action('O', threads[row].id);
        }
#ifdef AGENTICOS_LINUX
    } else if (send_hit || second_hit) {
        if (send_hit) submit();
        else if (!*reply_instruction_pending) action('V',voice_tag());
#else
    } else if (my >= height - 42 && my < height - 10) {
        if (mx >= end - 78 && mx < end)
            submit();
        else if (mx >= end - 184 && mx < end - 85)
            action('V', voice_tag());
        else if (mx >= x && mx < x + 112) {
            ime = !ime;
            composing[0] = 0;
        } else if (mx >= x + 117 && mx < x + 257)
            toggle_voice();
#endif
    } else if (details && mx >= x && mx < x + 130 && my >= 234 && my < 266)
        details = false;
#ifdef AGENTICOS_LINUX
    else if (chat_history_overflow && desktop_conversation_search_allowed()) {
        if (transcript.shown && control_contains(chat_scroll_button(end,false),mx,my)) transcript_scroll(-100);
        else if (transcript.shown && control_contains(chat_scroll_button(end,true),mx,my)) transcript_scroll(100);
        else if (control_contains(chat_scroll_button(end,false),mx,my)) scroll += 100;
        else if (control_contains(chat_scroll_button(end,true),mx,my)) scroll -= 100;
    }
#else
    else if (chat_history_overflow && my >= 12 && my < 44 && mx >= end - 76)
        scroll += mx < end - 38 ? 100 : -100;
#endif
}
static void type_input(char c, unsigned scan) {
#ifdef AGENTICOS_LINUX
    if (composing[0] && c >= 'A' && c <= 'Z') {
        commit_choice(0);
        composing[0] = 0;
    }
    if (keypad_character(scan)) {
        if (*composing) {
            commit_choice(0);
            desktop_discard_input();
        }
    } else if (ime != IME_ABC && ime != IME_CANGJIE && native_input_key(c)) return;
#endif
    if (ime == 1 && c >= 'a' && c <= 'z' && length(composing) < 5) {
#ifdef AGENTICOS_LINUX
        if (!*composing) smart_edit.cursor=0;
        smart_insert(c);
#else
        append_unicode(composing,sizeof composing,c);
#endif
        candidates();
        return;
    }
    if (ime == 1 && composing[0]) {
        if (c == ' ')
            commit_choice(0);
        else if (c >= '1' && c <= '5')
            commit_index(c - '1');
        else if (c == '\t' && choice_count)
            choice_page = (choice_page + 5 < choice_count) ? choice_page + 5 : 0;
        return;
    }
    if (caps && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
        c ^= 32;
#ifdef AGENTICOS_LINUX
    if (window_focus() == WIN_TEXT_EDITOR || window_focus() == WIN_FOLLOWUPS) {
        if ((c >= 32 && c < 127) || c == '\t') {
            char text[] = {c, 0};
            if (window_focus() == WIN_TEXT_EDITOR) text_editor_insert(text);
            else if (desktop_followup_editor()) followup_insert(text);
        }
        return;
    }
#else
    (void)scan;
#endif
    if (length(editor()) >= DRAFT - 1)
        set_status("full");
    else if (c >= 32 && c < 127) {
#ifdef AGENTICOS_LINUX
        editor_insert(editor(),(char[]){c,0});
#else
        append_unicode(editor(), DRAFT, c);
#endif
    }
}
#ifdef AGENTICOS_LINUX
// 系統和編輯器快捷鍵已優先處理。保留終端的 Control 序列及數字鍵盤。
static bool chinese_modified_input(unsigned scan) {
    if ((ime!=IME_ZHUYIN && ime!=IME_SMART_ZHUYIN && ime!=IME_CANGJIE) ||
        (!shifts && !shortcut_modifiers) || (shortcut_modifiers & ~3u) ||
        (shortcut_modifiers && (agent_focused() || shifts)) || keypad_character(scan)) return false;
    char c=text_key(scan,shifts!=0);
    if (c<'!' || c>'~') return false;
    unsigned code;
    if (c>='a' && c<='z') {
        if (window_focus()!=WIN_NONE || strchr("acvxzy",c)) return false;
        code=c-'a'+'A';
    } else if (c>='A' && c<='Z') code=c;
    else if (c>='0' && c<='9') return false;
    else switch (c) {
        case '.': code=0x3002; break;
        case '/': code=0x3001; break;
        case '[': code=0x300c; break;
        case ']': code=0x300d; break;
        case '<': code=0x300a; break;
        case '>': code=0x300b; break;
        default: code=c+0xfee0;
    }
    if (*composing) commit_choice(0);
    if (*composing) return true;
    char text[5]="";
    append_unicode(text,sizeof text,code);
    if (agent_focused()) terminal_agent_text(text,false);
    else if (window_focus()==WIN_TEXT_EDITOR) text_editor_insert(text);
    else if (window_focus()==WIN_FOLLOWUPS) {
        if (desktop_followup_editor()) followup_insert(text);
    } else editor_insert(editor(),text);
    return true;
}
#endif
void on_key(unsigned scan, bool down) {
    bool raw_keypad = false;
#ifdef AGENTICOS_LINUX
    if(down && screen_saver_active()){screen_idle_activity(hal.millis());return;}
    enum WinId focus = window_focus();
    // 先交給遠端處理實體鍵，保留數字鍵盤與組合鍵，避免本機輸入法吃掉按鍵。
    if (focus==WIN_YOURDESK && yourdesk_keyboard_active() && !screen_guard_active() &&
        !power_waiting() && !windows_switcher_active() && !windows_adjusting() &&
        !windows_desktop_showing() && !shell_menu_active() && !linux_context_menu_active() &&
        !screenshot_selecting() && !color_meter_selecting() && !*deleting_id) {
        if (down) screen_idle_activity(hal.millis());
        remote_viewer_key(remote_viewer(focus),scan,down,false,false);
        return;
    }
    raw_keypad = !screen_guard_active() &&
                 focus == WIN_TERMINAL && !terminal_input_editor() && terminal_application_keypad();
#endif
    if (scan == KEY_NUM_LOCK) {
        if (down && !num_lock_held) keypad_numeric = !keypad_numeric;
        num_lock_held = down;
        if (!raw_keypad) return;
    }
    if (scan >= KEY_KP_7 && scan <= KEY_KP_DECIMAL) {
        unsigned char *held = &keypad_held[scan-KEY_KP_7];
        unsigned translated = *held ? (unsigned)*held-1 :
                              keypad_numeric || raw_keypad ? scan : keypad_navigation(scan);
        *held = down ? translated+1 : 0;
        if (!translated) return;
        scan = translated;
    }
#ifdef AGENTICOS_LINUX
    if (down) screen_idle_activity(hal.millis());
    if (power_waiting()) return;
    if (screen_guard_active()) { screen_guard_key(scan,down); return; }
    unsigned guard = scan == KEY_LEFT_CTRL ? 1 : scan == KEY_RIGHT_CTRL ? 2 :
                     scan == KEY_LEFT_ALT ? 4 : scan == KEY_RIGHT_ALT ? 8 :
                     scan == KEY_LEFT_SUPER ? 16 : scan == KEY_RIGHT_SUPER ? 32 : 0;
    if (guard) shortcut_modifiers = down ? shortcut_modifiers | guard : shortcut_modifiers & ~guard;
    bool input_active = desktop_clipboard_editor() ||
                        (window_focus() == WIN_TEXT_EDITOR && text_editor_editing());
    unsigned shift = scan == KEY_LEFT_SHIFT ? 1 : scan == KEY_RIGHT_SHIFT ? 2 : 0;
    if (shift) {
        if (down && !(shifts & shift)) {
            shift_tap = !shifts && !shortcut_modifiers && !*deleting_id && input_active &&
                        !windows_adjusting() && !shell_menu_active() && !linux_context_menu_active();
            shifts |= shift;
        } else if (!down) {
            bool toggle = shift_tap && shifts == shift && input_active;
            shifts &= ~shift;
            shift_tap = false;
            if (toggle) toggle_input();
        }
    } else if (down) shift_tap = false;
#endif
    if (*deleting_id) {
        if (down) {
            if(scan==KEY_ESCAPE)deleting_id[0]=0;
            else if(scan==KEY_LEFT || scan==KEY_RIGHT || scan==KEY_TAB)delete_selected=!delete_selected;
            else if(scan==KEY_ENTER || scan==KEY_KP_ENTER){
                if(delete_selected)action('z',deleting_id);
                deleting_id[0]=0;
            }
        }
        dirty=true;return;
    }
#ifdef AGENTICOS_LINUX
    if (scan==KEY_F10 && (shortcut_modifiers & (4u|8u)) && !(shortcut_modifiers & (1u|2u|16u|32u)) &&
        !shifts && home_visible() && !shell_menu_active() && !screenshot_selecting()) {
        if (down) home_toggle_menu();
        return;
    }
    if (desktop_conversation_search_allowed() && (shortcut_modifiers & (4u|8u)) && shifts &&
        !(shortcut_modifiers & (1u|2u|16u|32u)) &&
        scan == KEY_I && !shell_menu_active() && !linux_context_menu_active()) {
        if (down) chat_pick_file(true);
        return;
    }
    if (desktop_conversation_search_allowed() && (shortcut_modifiers & (4u|8u)) && shifts &&
        !(shortcut_modifiers & (1u|2u|16u|32u)) &&
        (scan == KEY_PAGEUP || scan == KEY_PAGEDOWN || scan == KEY_END)) {
        if (down) chat_page_request(scan == KEY_PAGEUP ? CHAT_PAGE_OLDER :
                                    scan == KEY_PAGEDOWN ? CHAT_PAGE_NEWER : CHAT_PAGE_LATEST);
        return;
    }
    if (desktop_conversation_search_allowed() && (shortcut_modifiers & (4u|8u)) && shifts &&
        !(shortcut_modifiers & (1u|2u|16u|32u)) && scan == KEY_F) {
        if (down && chat_branch_available()) {
            for (int i=count-1; i>=0; --i) if (chat_branch.outputs[i].total) {
                tool_log_open_outputs(chat_branch.index[i]);
                break;
            }
        }
        return;
    }
    if (desktop_conversation_search_allowed() && (shortcut_modifiers & (4u|8u)) && shifts &&
        !(shortcut_modifiers & (1u|2u|16u|32u)) && scan == KEY_T) {
        if (down && count && chat_branch_available() && chat_branch.trace[count-1])
            tool_log_open_message(chat_branch.index[count-1]);
        return;
    }
    if (desktop_conversation_search_allowed() && (shortcut_modifiers & (4u|8u)) && shifts &&
        !(shortcut_modifiers & (1u|2u|16u|32u)) &&
        (scan == KEY_B || scan == KEY_O || (scan == KEY_ENTER && chat_history_page))) {
        if (down && !linux_context_menu_active() && !shell_menu_active()) {
            if (scan != KEY_ENTER) chat_branch_request(scan == KEY_O ? "origin" : "branch-latest",0);
            else if (count && chat_branch.index[count-1]) chat_branch_request("branch",chat_branch.index[count-1]);
        }
        return;
    }
    // 組字按鍵優先交給輸入法，避免編輯器移動游標、送出表單或插入定位字元。
    if (down && input_active && *composing && !shortcut_modifiers &&
        (!shifts || (scan==KEY_TAB && choice_count)) &&
        !windows_adjusting() && !shell_menu_active() && !linux_context_menu_active() &&
        composition_key(scan)) {
        input_caret_reset();
        dirty = true;
        return;
    }
    if (linux_surface_key(scan, down)) {
        dirty = true;
        return;
    }
    if (windows_desktop_showing()) {
        if (down && scan == KEY_ESCAPE) windows_desktop_toggle();
        return;
    }
    if (down && input_active && chinese_modified_input(scan)) {
        input_caret_reset();
        dirty=true;
        return;
    }
    if (agent_focused()) {
        if (down && !guard && !shift) {
            char c=text_key(scan,shifts!=0);
            if (scan==KEY_COPY && !shifts && !shortcut_modifiers && !*composing &&
                terminal_agent_copy_shortcut()) {
                dirty=true;
                return;
            }
            if (scan==KEY_BACKSPACE && *composing) {
                erase_char(composing);
                candidates();
            } else if (ime!=IME_ABC && !shortcut_modifiers && (c>=32 || (c=='\t' && *composing))) {
                type_input(c,scan);
                agent_flush_input();
            } else terminal_agent_key(scan,shifts!=0,(shortcut_modifiers&3)!=0,(shortcut_modifiers&12)!=0);
            input_caret_reset();
            dirty=true;
        }
        return;
    }
    if (window_focus() == WIN_TEXT_EDITOR) {
        if (down && text_editor_editing()) {
            if (scan == KEY_BACKSPACE) {
                if (composing[0]) {
                    erase_char(composing);
                    candidates();
                } else text_editor_delete(true);
            } else type_input(text_key(scan, shifts != 0), scan);
            input_caret_reset();
            dirty = true;
        }
        return;
    }
#endif
    static const char plain[] =
        "\0\0331234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'\x60\0\\zxcvbnm,./\0*\0 ";
    static const char shifted[] =
        "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
    if (scan == KEY_KP_ENTER)
        scan = KEY_ENTER;
    if (scan == KEY_LEFT_SHIFT || scan == KEY_RIGHT_SHIFT) {
#ifndef AGENTICOS_LINUX
        unsigned bit = scan == KEY_LEFT_SHIFT ? 1 : 2;
        if (down)
            shifts |= bit;
        else
            shifts &= ~bit;
#endif
        return;
    }
    if (!down)
        return;
    bool list_input = false;
#ifdef AGENTICOS_LINUX
    list_input = shell_workbench_editing() || (window_focus() == WIN_FILES && files_editor()) ||
                 window_focus() == WIN_DESKTOP_NAME ||
                 (window_focus() == WIN_THREAD_OPTIONS && thread_options_editor()) ||
                 window_focus() == WIN_QUICK_LAUNCH ||
                 (window_focus() == WIN_INPUT && linux_keyboard_editor()) ||
                 window_focus() == WIN_CLIPBOARD_HISTORY ||
                 window_focus() == WIN_CHARACTERS ||
                 (window_focus() == WIN_PLANS && plan_question_open()) ||
                 (window_focus() == WIN_REPLY_QUESTION && reply_question_editor()) ||
                 (window_focus() == WIN_FOLLOWUPS && desktop_followup_editor()) ||
                 (window_focus() == WIN_TIME && clock_timer_editor()) ||
                 (window_focus() == WIN_VIDEO && video_view_editor()) ||
                 (window_focus() == WIN_MEDIA && media_view_editor()) ||
                 (window_focus() == WIN_FILE_PICKER && file_picker_editor()) ||
                 (window_focus() == WIN_MONITOR && monitor_search_editor()) ||
                 (window_focus() == WIN_GIT_STATUS && git_view_editor()) ||
                 (window_focus() == WIN_HARDWARE && hardware_search_editor()) ||
                 (window_focus() == WIN_WIFI && linux_network_name_editor()) ||
                 (window_focus() == WIN_TOOL_LOG && tool_log_editor()) ||
                 (window_focus() == WIN_APPS && app_search_editor()) ||
                 (window_focus() == WIN_TERMINAL && terminal_input_editor());
    if (window_focus() == WIN_QUICK_LAUNCH || window_focus() == WIN_INPUT || window_focus() == WIN_CLIPBOARD_HISTORY ||
        window_focus() == WIN_CHARACTERS) mode_menu = false;
#endif
    debug("input:key");
    dirty = true;
    if (scan==KEY_F10 && desktop_agent()) { desktop_set_mode(HOME_CONVERSATION); return; }
    if (scan==KEY_F10) { home_toggle_menu(); return; }
    if (mode_menu) {
        if(scan==KEY_UP) mode_choice=(mode_choice+MODE_COUNT+HOME_APPEARANCES-1)%(MODE_COUNT+HOME_APPEARANCES);
        else if(scan==KEY_DOWN || scan==KEY_TAB) mode_choice=(mode_choice+1)%(MODE_COUNT+HOME_APPEARANCES);
        else if(scan==KEY_ENTER) home_menu_activate(mode_choice);
        else if(scan==KEY_ESCAPE) mode_menu=false;
        return;
    }
    if (scan == KEY_ESCAPE && home_mode != HOME_DESKTOP && stop_reply())
        return;
    if (!list_input && desktop_simple() && !apps && !console && home_reading()) {
        int step=clamp(home_read_bottom()-home_read_top()-(home_ribbon() ? 82 : 70),20,height);
        switch (scan) {
        case KEY_PAGEUP: response_scroll=clamp(response_scroll-step,0,response_scroll_max); return;
        case KEY_PAGEDOWN: response_scroll=clamp(response_scroll+step,0,response_scroll_max); return;
        case KEY_UP: response_scroll=clamp(response_scroll-20,0,response_scroll_max); return;
        case KEY_DOWN: response_scroll=clamp(response_scroll+20,0,response_scroll_max); return;
        }
    }
    if (busy && !list_input && !(recording && scan == KEY_F3)) {
        if (reply_instruction_editable()) goto edit_draft;
        return;
    }
    if (scan == KEY_F9) {
#ifdef AGENTICOS_LINUX
        if (home_mode == HOME_DESKTOP) { linux_open_panel(WIN_CONSOLE); return; }
#endif
        console = !console;
        apps = false;
        composing[0] = 0;
        return;
    }
    if (scan == KEY_F8) {
#ifdef AGENTICOS_LINUX
        if (home_mode == HOME_DESKTOP) { linux_open_panel(WIN_APPS); return; }
#endif
        console = false;
        apps = !apps;
        composing[0] = 0;
        if (apps && online)
            app_catalog();
        return;
    }
    if ((apps
#ifdef AGENTICOS_LINUX
         || linux_edit_target() == 1
#endif
         ) &&
        (scan >= KEY_UP || scan == KEY_ESCAPE || (scan == KEY_ENTER && !composing[0])) &&
        app_key(scan))
        return;
    if (scan == KEY_F1) {
        toggle_language();
        return;
    }
    if (scan == KEY_F2) {
#ifdef AGENTICOS_LINUX
        toggle_input();
#else
        ime = !ime;
        composing[0] = 0;
#endif
        return;
    }
    if (scan == KEY_F3) {
        if (home_mode != HOME_DESKTOP)
            action(desktop_agent()?'V':'?', desktop_simple() && recording ? "stop" : voice_tag());
        return;
    }
    if (scan == KEY_F4) {
        action(bound ? 'X' : 'A', "");
        return;
    }
    if (scan == KEY_F5) {
        if(!desktop_agent()) return;
        apps = console = false;
        action('N', "");
        return;
    }
    if (scan == KEY_F6) {
        toggle_voice();
        return;
    }
    if (scan == KEY_F7) {
#ifdef AGENTICOS_LINUX
        window_open(WIN_ABOUT);
#else
        details = !details;
#endif
        return;
    }
    if (scan == KEY_PAGEUP || scan == KEY_PAGEDOWN) {
        if(!desktop_agent() && !apps && !console)return;
        if (console) {
            console_scroll(scan == KEY_PAGEUP ? -160 : 160);
            return;
        }
        scroll += scan == KEY_PAGEUP ? 160 : -160;
        return;
    }
    if (scan == KEY_CAPSLOCK) {
        caps = !caps;
        return;
    }
    if (scan == KEY_ESCAPE) {
        composing[0] = 0;
        details = false;
        return;
    }
    if (busy && !recording && !list_input)
        return;
    if (!list_input && !desktop_agent() && !apps && !console
#ifdef AGENTICOS_LINUX
        && linux_edit_target()==0 && !(window_focus()==WIN_PLANS && plan_editor())
#endif
    ) return;
    if (!list_input && apps && !app_opened())
        return;
edit_draft:
#ifdef AGENTICOS_LINUX
    if (!*composing && !shortcut_modifiers && window_focus()==WIN_NONE && editor()==draft &&
        (scan==KEY_LEFT || scan==KEY_RIGHT || scan==KEY_HOME || scan==KEY_END ||
         scan==KEY_DELETE || (scan==KEY_BACKSPACE && (draft_tail || draft_mark.selected)))) {
        if ((scan==KEY_BACKSPACE || scan==KEY_DELETE) && draft_remove_selection()) {
            dirty=true;
            input_caret_reset();
            return;
        }
        draft_mark.selected=false;
        const char *visible=chat_image_row() ? chat_visible_prompt() : draft;
        size_t pos=draft_offset(visible),end=strlen(visible),prev=pos,next=pos;
        if (prev) do {--prev;} while (prev && ((unsigned char)visible[prev]&0xc0)==0x80);
        if (next<end) do {++next;} while (next<end && ((unsigned char)visible[next]&0xc0)==0x80);
        char *at=draft+strlen(draft)-draft_tail;
        switch (scan) {
        case KEY_LEFT: draft_tail=end-prev; break;
        case KEY_RIGHT: draft_tail=end-next; break;
        case KEY_HOME: draft_tail=end; break;
        case KEY_END: draft_tail=0; break;
        case KEY_BACKSPACE: memmove(at-(pos-prev),at,draft_tail+1); break;
        case KEY_DELETE: draft_tail=end-next; memmove(at,at+(next-pos),draft_tail+1); break;
        }
        draft_focused=dirty=true;
        input_caret_reset();
        return;
    }
#endif
    if (scan == KEY_ENTER) {
#ifdef AGENTICOS_LINUX
        if (followup_offer() && shifts && (shortcut_modifiers & 3u) && !(shortcut_modifiers & ~3u)) {
            followup_command(false);
            return;
        }
        if (shell_workbench_editing()) {
            desktop_workbench_send();
            return;
        }
#endif
        submit();
        return;
    }
    if (scan == KEY_BACKSPACE) {
#ifdef AGENTICOS_LINUX
        if (window_focus() == WIN_NONE) draft_focused = true;
        if (!*composing && editor()==draft && chat_mode_enabled() && chat_image_row() && !*chat_visible_prompt()) {
            // 清空描述後不讓退格鍵破壞隱藏的參數。手動輸入的指令仍可逐字刪除。
            size_t len=strlen(draft);
            if (len && strchr(" \t\r\n",draft[len-1])) return;
        }
#endif
        if (composing[0]) {
            erase_char(composing);
            candidates();
        } else
            erase_char(editor());
        return;
    }
    char c = scan < sizeof plain - 1 ? (shifts ? shifted : plain)[scan] : keypad_character(scan);
#ifdef AGENTICOS_LINUX
    if (shortcut_modifiers & (1u | 2u | 16u | 32u)) return;
    if (c >= 32 && c < 127 && window_focus() == WIN_NONE)
        draft_focused = true;
#endif
    type_input(c, scan);
}
void on_frame(char type, const char *text) {
#ifdef AGENTICOS_LINUX
    if (type=='C') {
        transcript_selection[0]=0;
        draft_mark.selected=draft_mark.dragging=transcript_drag=false;
        if (!same(active,text)) draft_tail=0;
        chat_epoch++; chat_page_top=false; }
    if (type=='D' || type==0x1e || type==0x1d || type=='E') chat_serial++;
    /* 分段圖片尚未收齊時沒有可顯示的變化。由附件處理函式判斷是否重繪。 */
    if (type==CONVERSATION_EDIT_FRAME && !strncmp(text,"image-page\t",11)) {
        chat_image_frame(text+11);
        return;
    }
    if (type==CONVERSATION_EDIT_FRAME && !strncmp(text,"output-page\t",12)) {
        chat_files_frame(text+12);
        return;
    }
    if (type == (char)HOST_SHARE_FRAME) {
        if (linux_host_fullscreen_supported() && !screen_guard_active() && !screen_guard_authorizing())
            clipboard_share_snapshot(text);
        return;
    }
    if (type == (char)HOST_BATTERY_FRAME) {
        if (linux_host_fullscreen_supported()) linux_battery_host(text);
        return;
    }
    if (type == (char)HOST_DISPLAY_VISIBILITY_FRAME) {
        if (linux_host_fullscreen_supported()) {
            if (same(text,"hidden")) host_display_visible = false;
            else if (same(text,"visible")) host_display_visible = true;
        }
        return;
    }
    // 背景計畫清單只在活動標記改變時通知 Widget 與狀態列。
    if (type == '[' || type == ']') {
        plan_view_frame(type,text);
        if (window_content_visible(WIN_PLANS)) dirty = true;
        return;
    }
#endif
    /* WebView 會在串流畫格就緒後提交損傷，避免先重繪一次舊畫面。 */
    if (type!=','
#ifdef AGENTICOS_LINUX
        && !(transcript.shown && transcript.epoch==chat_epoch && stream && (type=='D' || type==0x1e))
#endif
    ) dirty=true;
    switch (type) {
#ifdef AGENTICOS_LINUX
    case INPUT_METHOD_FRAME: restore_input_method(text); break;
    case (char)HOST_CLIPBOARD_FRAME:
        if (linux_host_fullscreen_supported()) linux_host_clipboard_paste(text);
        break;
#endif
    case HOME_APPEARANCE:
        for (unsigned i=0;i<HOME_APPEARANCES;i++)
            if (same(text,home_appearances[i].name)) home_apply_appearance((enum HomeAppearance)i);
        break;
    case HOME_PLAYBACK:
        home_playing=temp_until && same(text,"playing");
        break;
    case '@': {
        enum HomeMode mode;
        if (same(text,"simple")) mode = HOME_CONVERSATION;
        else if (same(text,"advanced") || same(text,"agent")) mode = HOME_AGENT;
#ifdef AGENTICOS_LINUX
        else if (same(text,"desktop")) mode = HOME_DESKTOP;
        else if (same(text,"account-google")) {
            if (home_mode==HOME_DESKTOP && !screen_guard_active()) android_account_open();
            break;
        }
#endif
        else break;
        mode_menu=false;
        if (mode != home_mode) {
#ifdef AGENTICOS_LINUX
            desktop_commit_input();
            shell_workbench_blur();
            linux_context_dismiss();
            windows_desktop_restore();
#endif
            home_mode = mode;
#if defined(AGENTICOS_LINUX) || defined(AGENTICOS_UEFI)
            desktop_message_publish(DESKTOP_MODE_CHANGED,UINT64_C(1) << mode);
#endif
        }
        apps=console=false;
#ifdef AGENTICOS_LINUX
        if (quick_ask_pending && mode == HOME_CONVERSATION) windows_reveal_conversation();
        quick_ask_pending = false;
        draft_focused = desktop_agent();
        input_caret_reset();
#endif
        break;
    }
    case ',':
    case ';': {
        unsigned n=0; const char *s=text;
        while (*s>='0' && *s<='9' && n<1800000) n=n*10+(unsigned)(*s++-'0');
        if(type==',')mic_level=recording && n<=100?n:0;
        else if(!*text){clear_temporary();clearing_temporary=false;}
        else if(!clearing_temporary)temp_until=retention_ms()+n;
        break;
    }
    case '(':
        if(temp_until){copy(heard,sizeof heard,text); rich_clear(&response);response_scroll=0;} break;
    case ')':
        if(temp_until)rich_append(&response,text);
        break;
    case '_':
        if(temp_until){rich_clear(&response);rich_append(&response,text);}
        break;
    case 'R':
        system_request(text);
        break;
#ifdef AGENTICOS_LINUX
    case '&': host_operation = *text; break;
    case 0x1b: linux_vault_frame(text); break;
    case REPLY_QUESTION_FRAME:
        if (!strncmp(text,"saved\t",6)) desktop_open_question_saved(text+6);
        else reply_question_frame(text);
        break;
    case CONVERSATION_EDIT_FRAME: chat_edit_frame(text); break;
    case CONVERSATION_EXPORT_FRAME: chat_export_frame(text); break;
    case TOOL_LOG_FRAME: tool_log_frame(text); break;
    case APP_LAUNCHER_FRAME:
        if (!strncmp(text,"aquariums\t",10) && text[10]>='0' && text[10]<='3' && !text[11])
            screen_saver_install(text[10]-'0');
        else if (same(text,"aquarium-open\t1") || same(text,"aquarium-open\t2"))
            screen_saver_panel(text[14]-'0');
        else if (!strncmp(text,"chat-history\t",13)) {
            size_t shown, total;
            char extra;
            if (sscanf(text+13,"%zu\t%zu%c",&shown,&total,&extra) == 2)
                chat_history_page = shown > 0 && shown < total;
        } else quick_launch_frame(text);
        break;
    case NOTIFICATIONS_FRAME: {
        if (same(text,"reveal-reply") && desktop_agent()) {
            windows_reveal_conversation();
            break;
        }
        const char *visible_thread = (desktop_agent() || desktop_simple()) && !apps && !console && !details &&
            !chat_history_page && !windows_desktop_showing() && window_focus() == WIN_NONE ? active : NULL;
        notification_view_frame(text,visible_thread);
        break;
    }
    case DESKTOP_PLAN_CONTROL_FRAME: desktop_open_plan_result(text); break;
    case DESKTOP_REPLY_FOLLOWUP_FRAME: followup_frame(text); break;
    case APP_DOCK_FRAME: shell_dock_frame(text); break;
    case APP_VIDEO_FRAME: video_view_open(); break;
    case (char)HOST_MEDIA_FRAME: media_host_command(text); break;
    case APP_MEDIA_FRAME: media_view_open(); break;
    case APP_STREAMING_FRAME:
        if (*text && strcmp(text,"spotify")) break;
        if (browser_open_streaming(*text ? BROWSER_SPOTIFY : BROWSER_NETFLIX) == 3) set_status("netflix_runtime_missing");
        break;
    case VNC_SHARE_FRAME: vnc_share_open(); break;
    case VNC_VIEWER_FRAME: window_open(WIN_VNC_VIEWER); break;
    case YOURDESK_FRAME: window_open(WIN_YOURDESK); break;
    case PLAN_EVIDENCE_FRAME: plan_evidence_frame(text); break;
    case '>': linux_speech_rate_frame(text); break;
    case 'o':
        app_frame(type,text);
        app_view_message(type,text);
        break;
    case 'b': case 'h': case 'v': case APP_GAME_FRAME: case APP_DOCUMENT_FRAME:
        app_view_message(type,text);
        break;
    case PLAN_COMPARE_FRAME: case PLAN_ORIGIN_FRAME: case PLAN_REPORT_FRAME:
    case PLAN_BATCH_PROGRESS_FRAME: case PLAN_RETRY_FRAME: case PLAN_BUDGET_FRAME: case PLAN_QUESTION_FRAME:
    case '{':case '=':case '+':case '~':case '%':plan_view_frame(type,text);break;
    case 'g':
        linux_usage_frame(text);
        break;
    case PROMPT_USAGE_FRAME:
        linux_prompt_usage_frame(text);
        break;
    case MEMORY_PANEL_FRAME:
        memory_view_frame(text);
        break;
    case 'm':
        provider_ready = *text != 0;
        linux_usage_model_frame(text);
        break;
#endif
    case 'H':
        online = true;
        global_memory_available = false;
#ifdef AGENTICOS_LINUX
        memory_view_reset();
        linux_host_provider_settings=false;
        // 完整刷新先收到握手，再依新清單核對原有選擇。
        linux_close_chat_choices();
        dialogue_models.count=picture_models.count=0;
        picture_default[0]=default_efforts[0]=0;
        thread_edit_available = false;
        pending_reply_search_available = false;
        parked_reply_search_available = false;
        archive_search_available = false;
        context_compaction_available = false;
        reply_queue_supported = false;
        reply_outcome_status = 0;
        chat_images_clear();
        chat_branch.revision = chat_branch.pending = 0;
        chat_branch.origin = false;
        if (window_get(WIN_THREAD_OPTIONS)->open) window_close(WIN_THREAD_OPTIONS);
        send_frame(REPLY_QUESTION_FRAME,"enable");
        begin_live_reply("");
        send_frame(TOOL_ACTIVITY_FRAME,"enable");
        send_frame(TOOL_ACTIVITY_FRAME,"enable-v2");
        send_frame(ANSWER_CONTROL,"enable-live");
        if (window_get(WIN_FOLLOWUPS)->open) window_close(WIN_FOLLOWUPS);
        followups.enabled = followups.ready = followups.manage = false;
        followups.count = followups.pending = 0;
        memset(followups.pending_draft,0,sizeof followups.pending_draft);
        send_frame(DESKTOP_REPLY_FOLLOWUP_FRAME,"enable");
        send_frame(NOTIFICATIONS_FRAME,"reply-notices-v1");
#endif
        answer_id[0] = 0;
        reply_instruction_pending[0] = 0;
        reply_instruction_ready = preserve_reply_draft = false;
        resume_run[0] = 0;
        reply_parked = false;
        tool_activity[0] = 0;
        send_frame(REPLY_INSTRUCTION,"enable");
        set_status("ready");
        break;
    case GLOBAL_MEMORY_FRAME:
        global_memory_available = same(text,"v1");
        break;
    case 'B':
        bound = *text != 0;
        copy(account, sizeof account, text);
        break;
    case 'G':
        {
            unsigned index = locale_index(text);
#ifdef AGENTICOS_LINUX
            if (lang != index) reset_ime(selected_ime[index]);
#endif
            lang = index;
        }
        break;
    case 'J':
        voice_lang = same(text, "system") ? UI_LANGUAGE_COUNT : locale_index(text);
        break;
    case 'S':
        set_status(text);
#ifdef AGENTICOS_LINUX
        if (status_id==T_out_of_memory && desktop_agent() && !apps && !console && chat_image_prompt(draft)) status_id=T_chat_image_memory;
        if (same(text,"memory_saved") || same(text,"memory_removed")) memory_view_changed();
#endif
        break;
    case 'P':
        recording = *text == 'R';
        if(!recording)mic_level=0;
        busy = *text == '1' || recording;
        if (!busy) {
            tool_activity[0] = 0;
#ifdef AGENTICOS_LINUX
            begin_live_reply("");
#endif
            answer_id[0] = 0;
            reply_instruction_pending[0] = 0;
            reply_instruction_ready = preserve_reply_draft = false;
            send_frame('p', "idle");
        }
        debug(recording ? "operation:recording" : (busy ? "operation:busy" : "operation:idle"));
        break;
    case ANSWER_CONTROL:
#ifdef AGENTICOS_LINUX
        begin_live_reply(text);
#else
        copy(answer_id, sizeof answer_id, text);
#endif
        reply_instruction_ready = false;
        if (*answer_id) busy = true;
        break;
    case REPLY_INSTRUCTION: {
        const char *id = skip_prefix(text,"ready\t");
        if (id && *answer_id) {
            const char *flag = skip_prefix(id,answer_id);
            if (flag && (same(flag,"\t0") || same(flag,"\t1"))) {
                reply_instruction_ready = true;
                if (flag[1] == '1') {
#ifdef AGENTICOS_LINUX
                    if (!preserve_reply_draft) chat_remember_generation();
#endif
#ifdef AGENTICOS_LINUX
                    draft_tail=0;
#endif
                    draft[0] = composing[0] = 0;
#ifdef AGENTICOS_LINUX
                    chat_file[0]=parked_image_prefix[0]=0;
                    save_conversation_draft();
#endif
                    preserve_reply_draft = true;
                }
            }
        }
#ifdef AGENTICOS_LINUX
        else if ((id = skip_prefix(text,"saved-cli\t"))) {
            desktop_open_steer_saved(id);
        }
#endif
        else if ((id = skip_prefix(text,"saved\t")) && *reply_instruction_pending &&
                   same(id,reply_instruction_pending)) {
            reply_instruction_pending[0] = 0;
            draft[0] = composing[0] = 0;
#ifdef AGENTICOS_LINUX
            save_conversation_draft();
#endif
        }
        break;
    }
    case REPLY_RESUME: {
        if (!*text) {
#ifdef AGENTICOS_LINUX
            reply_outcome_status = 0;
#endif
            resume_run[0] = 0;
            reply_parked = false;
            clear_reply_preview();
            break;
        }
        size_t i = 0;
        while (active[i] && active[i] == text[i])
            i++;
        if (*active && !active[i] && text[i] == '\t') {
            const char *run = text+i+1;
            const size_t size = sizeof resume_run-1, received = length(run);
            bool parked = received == size+sizeof "\tparked"-1 && same(run+size,"\tparked");
            if (received == size || parked) {
#ifdef AGENTICOS_LINUX
                reply_outcome_status = 0;
#endif
                memcpy(resume_run,run,size);
                resume_run[size] = 0;
                reply_parked = parked;
            }
        }
        break;
    }
    case REPLY_PREVIEW: {
        if (!*resume_run || !count || history[count-1].role != 'u') break;
        const char *payload = skip_prefix(text,resume_run);
        if (!payload || payload[0] != '\t' || (payload[1] != '0' && payload[1] != '1') ||
            payload[2] != '\t' || !payload[3] || length(payload+3) > REPLY_PREVIEW_LIMIT) break;
        clear_reply_preview();
        incomplete_reply.truncated = payload[1] == '1';
        rich_append(&incomplete_reply.text,payload+3);
#ifdef AGENTICOS_LINUX
        transcript.assets_dirty=true;
#endif
        break;
    }
    case 'T':
        thread_count = 0;
        break;
    case '<':
        threads_prev=text[0]=='1';threads_next=text[0] && text[1]=='1';break;
    case 'I':
        if (thread_count < ROWS) {
            const char *p = text;
            while (*p && *p != '\t')
                p++;
            if (!*p || p - text >= 23)
                break;
            int i = thread_count++;
            for (int j = 0; j < p - text; j++)
                threads[i].id[j] = text[j];
            threads[i].id[p - text] = 0;
            copy(threads[i].title, sizeof threads[i].title, p + 1);
            threads[i].pinned = threads[i].auto_known = threads[i].auto_context = false;
            threads[i].read = (struct ChatReadState){0};
        }
        break;
    case 'C':
#ifdef AGENTICOS_LINUX
        if (!same(active,text)) {
            chat_load_options();
            next_image_prefix[0]=parked_image_prefix[0]=0;
            linux_close_chat_choices();
            if (window_get(WIN_FOLLOWUPS)->open) window_close(WIN_FOLLOWUPS);
            followups.count = 0;
            followups.ready = false;
        }
        if (conversation_draft_enabled() && strcmp(active, text)) {
            save_conversation_draft();
            restore_conversation_draft(text);
            composing[0] = 0;
            candidates();
        } else if (strcmp(active,text)) chat_file[0]=0;
#endif
        copy(active, sizeof active, text);
        chat_history_page = false;
        resume_run[0] = 0;
        reply_parked = false;
        clear_reply_preview();
#ifdef AGENTICOS_LINUX
        reply_outcome_status = 0;
        chat_read = delivered_read = (struct ChatReadState){0};
        if (chat_branch.revision) chat_images_clear();
        chat_branch.revision = 0;
        chat_branch.origin = false;
        memset(&chat_paging,0,sizeof chat_paging);
        if (window_get(WIN_THREAD_OPTIONS)->open) window_close(WIN_THREAD_OPTIONS);
        tool_log_sync();
        linux_usage_resync();
#endif
        for (int i=0; i<count; ++i) rich_clear(&history[i].reply);
        count = scroll = 0;
#ifdef AGENTICOS_LINUX
        chat_bar_input = (struct ScrollBarInput){0};
        chat_scroll_max = 0;
#endif
        stream = false;
        details = false;
        break;
    case 'u':
        clear_reply_preview();
        add('u', text);
#ifdef AGENTICOS_LINUX
        if (status_id==T_working) history[count-1].timestamp_ms=(unsigned long long)time(NULL)*1000;
#endif
        break;
    case 'a':
        add('a', text);
        break;
    case 'D':
        clear_reply_preview();
#ifdef AGENTICOS_LINUX
        if (chat_branch.revision) chat_images_clear();
        chat_branch.revision = 0;
#endif
        if (!stream || !count) {
            add('a', "");
#ifdef AGENTICOS_LINUX
            history[count-1].timestamp_ms=(unsigned long long)time(NULL)*1000;
#endif
            stream = true;
        }
        /* fall through */
    case 0x1e:
        if (!count || history[count-1].role != 'a') break;
        rich_append(&history[count - 1].reply, text);
        history[count - 1].measured_width = 0;
        break;
    case 0x1d:
        if (stream && count && history[count-1].role == 'a') {
#ifdef AGENTICOS_LINUX
            transcript.reset_tail=true;
#endif
            rich_clear(&history[count - 1].reply);
            history[count - 1].measured_width = 0;
        }
        break;
    case 0x1c:
#ifdef AGENTICOS_LINUX
        if (tool_log_activity_frame(text,tool_activity,sizeof tool_activity)) break;
#endif
        copy(tool_activity, sizeof tool_activity, text);
        break;
    case 'E':
#ifdef AGENTICOS_LINUX
        if (stream && count && history[count-1].role=='a')
            history[count-1].timestamp_ms=(unsigned long long)time(NULL)*1000;
#endif
        stream = false;
        break;
    case 'K':
#ifdef AGENTICOS_LINUX
        if (conversation_draft_enabled() && same(text, "navigation")) break;
        if (!preserve_reply_draft && !*text) chat_remember_generation();
#endif
        if (!preserve_reply_draft) draft[0] = composing[0] = 0;
#ifdef AGENTICOS_LINUX
        if (!preserve_reply_draft) draft_tail=0;
        if (!preserve_reply_draft) parked_image_prefix[0]=chat_file[0]=0;
        if (!*text && *next_image_prefix && !*draft && !*composing && !*chat_file)
            copy(draft,sizeof draft,next_image_prefix);
        next_image_prefix[0]=0;
        save_conversation_draft();
#endif
        preserve_reply_draft = false;
        break;
    case 'V':
#ifdef AGENTICOS_LINUX
        if (window_focus()==WIN_FOLLOWUPS) {
            if (desktop_followup_editor()) followup_insert(text);
            break;
        }
        if (window_focus() == WIN_QUICK_LAUNCH || window_focus() == WIN_INPUT || window_focus() == WIN_CLIPBOARD_HISTORY ||
            window_focus() == WIN_CHARACTERS) {
            append(draft, DRAFT, text);
            break;
        }
#endif
#ifdef AGENTICOS_LINUX
        editor_insert(editor(),text);
#else
        append(editor(), DRAFT, text);
#endif
        break;
    default:
        app_frame(type, text);
        break;
    }
}
#if defined(AGENTICOS_LINUX) || defined(AGENTICOS_UEFI)
static void compositor_message(uint32_t topic,uint64_t changed) {
#ifdef AGENTICOS_LINUX
    if (topic == DESKTOP_STATUS_CHANGED) {
        desktop_status_invalidate((unsigned)changed);
        return;
    }
#else
    (void)topic;
    (void)changed;
#endif
    dirty = true;
}

static void deliver_desktop_messages(void) {
    static const struct DesktopSubscription subscribers[] = {
        {DESKTOP_MODE_CHANGED | DESKTOP_WINDOW_CHANGED | DESKTOP_THEME_CHANGED | DESKTOP_STATUS_CHANGED, UINT64_MAX, compositor_message},
#ifdef AGENTICOS_LINUX
        {DESKTOP_MODE_CHANGED | DESKTOP_THEME_CHANGED, UINT64_MAX, windows_receive_message},
        {DESKTOP_MODE_CHANGED | DESKTOP_WINDOW_CHANGED | DESKTOP_STATUS_CHANGED | DESKTOP_WIDGET_CHANGED, UINT64_MAX, desktop_design_receive_message},
        {DESKTOP_CONTENT_CHANGED, DESKTOP_CLIPBOARD_SUMMARY, desktop_design_receive_message},
        {DESKTOP_CONTENT_CHANGED, DESKTOP_CLIPBOARD_ENTRIES, clipboard_view_receive_message},
#endif
    };
    desktop_messages_deliver(subscribers,sizeof subscribers / sizeof subscribers[0]);
}
#endif
static void present_screen(void) {
    static bool announced;
    uint64_t now=hal.millis();
    if (boot_splash_tick(now)) return;
    if(temp_until && retention_ms()>=temp_until){
        clear_temporary();dirty=true;
    }
#ifdef AGENTICOS_LINUX
    /* 關機派送與子程序回收不能依賴螢幕仍喚醒或 WebView 仍能呈現。 */
    if (power_waiting()) { screenshot_cancel(); color_meter_cancel(false); }
    power_poll();
    media_host_present(host_display_visible && linux_screen_awake() && !screen_guard_active() &&
        !power_waiting() && !windows_desktop_showing() && !windows_switcher_active() &&
        !shell_menu_active() && !linux_context_menu_active() && !screenshot_selecting() &&
        !color_meter_selecting() && !windows_adjusting() && window_fullscreen_id()==WIN_NONE,
        display->width,display->height,LINUX_STATUS_HEIGHT);
    conversation_draft_tick(now);
    screenshot_tick(now);
    if (chat_export.waiting && now-chat_export.sent >= CONVERSATION_EXPORT_WAIT) {
        chat_export.waiting = false;
        chat_export.failed = true;
        dirty = true;
    }
    if (thread_options.pending && now-thread_options.sent >= THREAD_EDIT_TIMEOUT) {
        thread_options.pending = 0;
        thread_options.notice = T_thread_save_unconfirmed;
        if (desktop_agent() && !window_get(WIN_THREAD_OPTIONS)->open) window_open(WIN_THREAD_OPTIONS);
        dirty = true;
    }
    if (chat_branch.pending && now-chat_branch.sent >= THREAD_EDIT_TIMEOUT) {
        chat_branch.pending = 0;
        if (chat_branch.revision) chat_images_clear();
        chat_branch.revision = 0;
        set_status("chat_branch_unconfirmed");
    }
    if (chat_paging.pending && now-chat_paging.sent >= THREAD_EDIT_TIMEOUT) {
        chat_paging.pending = 0;
        set_status("chat_history_failed");
    }
    if (*chat_thumb.path && (!linux_screen_awake() || screen_guard_active() ||
        !desktop_agent() || !same(active,chat_thumb.thread))) chat_thumb_reset();
    chat_thumb_poll(now);
    if(!linux_screen_awake()){
        transcript_poll(now,false);
        wallpaper_set_active(false,width,height);
        release_browser_layer(); color_meter_cancel(false); return;
    }
    if (!power_waiting()) {
        screen_guard_poll(now);
        linux_status_poll();
        screen_idle_poll(now,recording || screen_guard_authorizing() || screenshot_pending() ||
                         (!screen_guard_active() && media_view_keep_screen_awake()));
        if (!linux_screen_awake()) {
            transcript_poll(now,false);
            wallpaper_set_active(false,width,height);
            release_browser_layer(); color_meter_cancel(false); return;
        }
    }
    deliver_desktop_messages();
    followup_tick(now);
    if (screen_guard_active()) color_meter_cancel(false);
    // 即使宿主視窗不可見，錄影和遠端桌面仍需要完整畫面。
    // 宿主收到桌面就緒訊息後才會掛上畫布。首幀也要走完整繪圖流程。
    bool observed = !announced || host_display_visible || vnc_share_capturing() ||
                    yourdesk_host_capturing() || screenshot_pending() || screenshot_saving() || power_waiting();
    if (observed != desktop_observed) {
        desktop_observed = observed;
        if (!observed) wallpaper_set_active(false,width,height);
        debug(observed ? "display:observed" : "display:hidden");
        dirty = true;
        desktop_frame_at = orb_at = 0;
    }
    if (!observed) {
        transcript_poll(now,false);
        startup_apps_poll();
        return;
    }
    unsigned refresh = linux_ui_refresh_millihertz();
    if (desktop_refresh != refresh) {
        pointer_frame=(struct PointerFrame){0};
        desktop_refresh = refresh;
        desktop_frame_at = 0;
        orb_at = 0;
    }
    /* 有錄影畫格等待擷取時，先讀取已完成的畫面，再提交下一次翻轉。 */
    screenshot_record_frame(now,width,height+LINUX_STATUS_HEIGHT,false);
    /* 翻轉完成前保留輸入與繪圖損傷，兩塊掃描緩衝區此時都不能寫入。 */
    if (now < pointer_frame_gate(&pointer_frame,desktop_frame_at,desktop_refresh) || linux_surface_busy()) {
        startup_apps_poll();
        return;
    }
    if(!screen_saver_wait(now,1) && !screen_saver_refresh(now))dirty=true;
    windows_locker_tick(now);
    transcript_poll(now,true);
    color_meter_prepare(pointer_x,pointer_y,width,height+LINUX_STATUS_HEIGHT);
    terminal_flush_repaint();
    bool caret_changed = input_caret_tick(now);
    bool orb_changed=false;
#elif defined(AGENTICOS_UEFI)
    deliver_desktop_messages();
#endif
    if(home_animating() && now>=orb_at) {
        orb_sample=now;
#ifdef AGENTICOS_LINUX
        orb_at=linux_ui_next_frame(now);
        if (now >= orb_level_at) {
            envelope=(envelope+(recording?mic_level:0)*2)/3;
            orb_level_at=display_next_frame(now,30000);
        }
        if(home_dark() && !dirty && gpu_orb.span && linux_orb_available(home_ribbon()) &&
           !(home_ribbon() && recording && home_reading())) {
            update_gpu_glow();
            orb_changed=true;
        } else
#else
        orb_at=((now*30/1000+1)*1000+29)/30;
        envelope=(envelope+(recording?mic_level:0)*2)/3;
#endif
            dirty=true;
    }
#ifdef AGENTICOS_LINUX
    unsigned bar_parts = screen_saver_active()?0:status_bar_updates();
    struct DamageRegions bar_areas = bar_parts ? shell_bar_regions(width,&bar_parts) : (struct DamageRegions){0};
    bool redraw_bar = bar_areas.count != 0;
    uint32_t *activity_surface = desktop_bar_height ? desktop_pixels : display->pixels;
    bool activity_changed = !dirty && activity_animate(activity_surface, display->stride, now);
    bool image_changed = layer_refresh_pending || dma_frame_pending || retained_damage.count;
    bool capture=screenshot_pending() && !screen_guard_active() && !power_waiting();
    bool draw_pointer=!screen_saver_active() && pointer_visible && !capture && !color_meter_selecting() &&
        (window_fullscreen_id() != WIN_MEDIA || windows_switcher_active() || screenshot_selecting() ||
         media_view_fullscreen_controls(now));
    static struct Region last_pointer;
    if (!draw_pointer || power_waiting() || screen_guard_active() || mode_menu || *deleting_id)
        pointer_shape=POINTER_ARROW;
    else if (moved || dirty || redraw_bar) {
        pointer_shape=desktop_pointer_shape();
    }
    const struct DesktopCursor cursor = {pointer_x,pointer_y,theme_resolve(PAPER),theme_resolve(INK),pointer_shape};
    enum CursorOutput cursor_output = linux_surface_cursor(draw_pointer ? &cursor : NULL,last_pointer.w != 0);
    draw_pointer &= cursor_output == CURSOR_SOFTWARE;
    struct Region pointer=draw_pointer ? pointer_region() : (struct Region){0};
    bool cursor_damage = (moved && cursor_output == CURSOR_SOFTWARE) || pointer.w != last_pointer.w ||
        (pointer.w && (pointer_x!=previous_x || pointer_y!=previous_y || pointer_shape!=previous_shape));
    bool local_overlays = !dirty && (cursor_damage || caret_changed || image_changed || redraw_bar ||
                                   (orb_changed && activity_changed));
    bool activity_only = activity_changed && !local_overlays;
    bool changed = dirty || cursor_damage || orb_changed || activity_changed || caret_changed || image_changed || redraw_bar;
    bool drawing = dirty;
    const uint32_t *baseline = (drawing || cursor_damage || redraw_bar) ? linux_surface_edge_baseline() : NULL;
    struct EdgeSnapshot old={0};
    unsigned first_edge = redraw_bar ? status_edge_split(bar_parts,&bar_areas) : 0;
    if (baseline && (drawing || redraw_bar)) old=save_edges(last_pointer,first_edge,redraw_bar);
#endif
    if (dirty) {
#ifdef DESKTOP_DAMAGE_ROWS
        damage_screen();
#endif
        draw();
    }
#ifdef AGENTICOS_LINUX
    if (redraw_bar) {
        refresh_status_bar(bar_parts,&bar_areas,first_edge);
        for (unsigned i=0; i<bar_areas.count; ++i) retain_canvas_damage(bar_areas.areas[i]);
    }
    if (changed || moved) {
        desktop_frame_at = linux_ui_next_frame(now);
        pointer_frame.pending=false;
    }
    if (changed) {
        uint32_t saved[CURSOR_HEIGHT][CURSOR_WIDTH];
        if (baseline && !drawing && cursor_damage) cursor_edge_changes(last_pointer,pointer,baseline);
        if (draw_pointer) cursor_overlay(saved, false);
        if (baseline && (drawing || redraw_bar)) compare_edges(old,baseline);
        if (local_overlays) {
            struct DamageRegions source = retained_damage;
            if (activity_changed) {
                struct DamageRegions activity = activity_regions();
                for (unsigned i = 0; i < activity.count; ++i)
                    activity.areas[i].y += desktop_bar_height;
                for (unsigned i = 0; i < source.count; ++i)
                    graphics_add_region(&activity, source.areas[i]);
                source = activity;
            }
            if (cursor_damage) {
                graphics_add_region(&source, last_pointer);
                graphics_add_region(&source, pointer);
            }
            if (caret_changed) {
                struct Region area = caret_rect;
                area.y += desktop_bar_height;
                graphics_add_region(&source, area);
            }
            layer_update.canvas_unchanged = layer_update.projected && !retained_canvas_written &&
                !cursor_damage && !caret_changed && !activity_changed && !redraw_bar && !draw_pointer && !orb_changed;
            linux_surface_changed(&source,orb_changed);
            layer_update.canvas_unchanged = false;
        } else if (!(activity_only && linux_surface_activity_frame())) {
            linux_surface_frame(orb_changed);
        }
        if (draw_pointer) cursor_overlay(saved, true);
        last_pointer = pointer;
        previous_shape=pointer_shape;
        previous_x=pointer_x;
        previous_y=pointer_y;
        moved = cursor_output == CURSOR_PREPARED || (capture && pointer_visible);
        layer_refresh_pending = false;
        dma_frame_pending = false;
        retained_damage.count = 0;
        retained_canvas_written = false;
        if (capture) screenshot_presented(width,height+LINUX_STATUS_HEIGHT);
        color_meter_presented();
        if (drawing) acknowledge_drawn_reply();
        if (drawing && power_needs_frame()) {
            linux_surface_sync();
            power_frame_presented();
        }
    } else moved = cursor_output == CURSOR_PREPARED;
    screenshot_record_frame(now,width,height+LINUX_STATUS_HEIGHT,changed);
#else
    if (moved) cursor();
#endif
    if (!announced) {
        send_frame('^', "desktop-ready");
        announced = true;
#ifdef AGENTICOS_LINUX
        startup_apps_desktop_ready();
#endif
    }
#ifdef AGENTICOS_LINUX
    startup_apps_poll();
#endif
}
#ifdef AGENTICOS_LINUX
static void bind_linux_display(void) {
    width = display->width;
    height = display->height - LINUX_STATUS_HEIGHT;
    desktop_pixels = display->pixels + LINUX_STATUS_HEIGHT * display->stride;
    canvas = desktop_pixels;
    begin_edges();
    free(tile_index);
    tile_columns = (width + EDGE_TILE - 1) / EDGE_TILE;
    tile_slots = tile_columns * ((display->height + EDGE_TILE - 1) / EDGE_TILE);
    /* 使用者空間面板以實際輸出比例決定是否取用四象限，尺寸變更時重新選擇。 */
    average_coverage = linux_host_fullscreen_supported() && !linux_surface_uses_edge_patches();
    tile_index = average_coverage ? NULL : calloc(tile_slots, sizeof *tile_index);
    windows_size(width, height);
}

static void announce_visible_rows(int available_height) {
    static unsigned announced;
    unsigned rows = (unsigned)clamp((available_height-SIDE_BOTTOM-THREAD_LIST_Y)/THREAD_PITCH,1,ROWS);
    if (rows == announced) return;
    announced = rows;
    char visible_rows[8] = "";
    append_number(visible_rows,sizeof visible_rows,rows);
    send_frame('<',visible_rows);
}

void linux_desktop_relayout(void) {
    bind_linux_display();
    mx = clamp(mx, 0, width-1);
    my = clamp(my, 0, height-1);
    pointer_x = clamp(pointer_x, 0, width-1);
    pointer_y = clamp(pointer_y, 0, display->height-1);
    cursor_on_surface = false;
    desktop_frame_at = orb_at = 0;
    announce_visible_rows(desktop_chat_workspace(width,height).h);
    desktop_invalidate();
}
#endif

void desktop(Display *screen) {
    hal.init();
#ifndef AGENTICOS_LINUX
    struct BootPanel firmware = {
        (uint8_t *)screen->pixels, (size_t)screen->stride*4, screen->width, screen->height, 4, 0,
        {screen->rgb ? 0u : 16u, 8}, {8, 8}, {screen->rgb ? 16u : 0u, 8}, {0, 0}, 0
    };
#ifdef DESKTOP_DAMAGE_ROWS
    display = screen;
    firmware.present = damage_screen;
#endif
    boot_splash_start(&firmware,hal.millis());
#endif
    fs_mount(platform_disk());
    display = screen;
    orb_seed=(uint32_t)hal.millis() ^ (uint32_t)(uintptr_t)screen ^ (uint32_t)(screen->usable_mib<<12);
#ifdef AGENTICOS_LINUX
    orb_seed=linux_orb_seed(orb_seed);
#endif
#ifdef AGENTICOS_LINUX
    bind_linux_display();
#else
    width = clamp(screen->width, 800, MAX_W);
    height = clamp(screen->height, 600, MAX_H);
    desktop_pixels = screen->pixels;
    canvas = allocate_pages(((size_t)width * screen->height * 4 + 4095) / 4096);
#endif
    if (!canvas) {
        debug("kernel:out-of-pages");
        for (;;)
            hal.idle();
    }
    mx = width / 2;
    my = height / 2;
#ifdef AGENTICOS_LINUX
    pointer_x = mx;
    pointer_y = my + LINUX_STATUS_HEIGHT;
#endif

    debug("AgenticOS:kernel-entered");
    send_frame('H', "1");
    #ifdef AGENTICOS_LINUX
    announce_visible_rows(desktop_chat_workspace(width,height).h);
    #else
    char visible_rows[8]="";
    append_number(visible_rows,sizeof visible_rows,(unsigned)clamp((height-SIDE_BOTTOM-THREAD_LIST_Y)/32,1,ROWS));
    send_frame('<',visible_rows);
    #endif
    char summary[384] = "{\"kernel\":\"" AGENTICOS_KERNEL_NAME "\",\"arch\":\"";
    append(summary, sizeof summary, hal.arch);
    append(summary, sizeof summary, "\",\"firmware\":\"" AGENTICOS_PLATFORM_NAME "\",\"input\":\"");
    append(summary, sizeof summary, hal.keyboard);
    append(summary, sizeof summary, "\",\"transport\":\"");
    append(summary, sizeof summary, hal.serial);
    append(summary, sizeof summary, "\",\"framebuffer_width\":");
    append_number(summary, sizeof summary, screen->width);
    append(summary, sizeof summary, ",\"framebuffer_height\":");
    append_number(summary, sizeof summary, screen->height);
    append(summary, sizeof summary, ",\"free_mib_at_handoff\":");
    append_number(summary, sizeof summary, screen->usable_mib);
    append(summary, sizeof summary, "}");
    send_frame('M', summary);
    send_frame('t', system_tools());

    task_register("input", hal.poll_input);
    task_register("transport", serial_poll);
    task_register("display", present_screen);
    scheduler_run();
}

#ifdef AGENTICOS_LINUX
const char *desktop_widget_latest_reply(void) {
    static char line[256];
    for (int i = count-1; i >= 0; --i) {
        const RichBlock *block = history[i].reply.first;
        if (history[i].role != 'a' || !block) continue;
        size_t length = 0;
        while (length < (size_t)block->used && length < sizeof line-1 &&
               block->text[length] != '\n' && block->text[length] != '\r') ++length;
        while (length && length < (size_t)block->used &&
               ((unsigned char)block->text[length] & 0xc0) == 0x80) --length;
        memcpy(line,block->text,length);
        line[length] = 0;
        return line;
    }
    return "";
}
#endif
