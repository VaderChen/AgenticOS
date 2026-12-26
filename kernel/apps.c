#include "ui.h"
#include "strings.h"
#ifdef AGENTICOS_LINUX
#include "../linux/files/file-picker.h"
#include "../linux/ui/font.h"
#include "../linux/ui/input-text.h"
#include <string.h>
#endif
enum { CATALOG_WINDOW = 40 };
static int catalog_extra(void) {
#ifdef AGENTICOS_LINUX
    int extra = linux_font_pixels(15)-15;
    return extra > 0 ? extra : 0;
#else
    return 0;
#endif
}
#define CATALOG_TOP (130 + 2*catalog_extra())
#define CATALOG_ROW (54 + 2*catalog_extra())
#define LEGACY_TOP (173 + 3*catalog_extra())
#define LEGACY_ROW (CATALOG_ROW + 6)
#define CATEGORY_ROW (30 + catalog_extra())
enum { CATALOG_ALL = 0, CATALOG_INSTALLED = 7 };
static const struct { unsigned title; int id; } categories[] = {
    {T_app_category_installed,CATALOG_INSTALLED},
    {T_app_category_productivity,1}, {T_app_category_utilities,2}, {T_app_category_development,3},
    {T_app_category_media,4}, {T_app_category_games,5}, {T_app_category_other,6},
    {T_app_category_all,CATALOG_ALL},
};
enum { CATEGORY_COUNT = sizeof categories / sizeof *categories };
static struct {
    char id[56], title[180];
    bool installed;
} packages[CATALOG_WINDOW];
static struct {
    char label[180], value[4096];
} fields[12];
static struct {
    char id[56], label[180];
} actions[12];
static int n_packages, n_fields, n_actions, selected, page, pages = 1, action_page, offset,
                                                            max_offset;
static char app_id[56], title[180], input[2049];
static bool running;
static struct {
    int serial, category, top, start, total, visible, requested_top;
    uint64_t deadline;
    bool modern, legacy, pending, accepting, timed_out, show_system_tools;
} catalog = {.visible=6};
#ifdef AGENTICOS_LINUX
static struct {
    char draft[DESKTOP_EDIT_BYTES], query[DESKTOP_EDIT_BYTES];
    uint64_t due;
    bool focused;
} search;
#endif
static void request_catalog(void);
static void ensure_catalog_window(void);
bool app_opened(void) { return running; }
#ifdef AGENTICOS_LINUX
void app_library_view(bool inline_view) { running = inline_view; }
#endif
char *app_input(void) { return input; }
static void read_field(char *dest, size_t cap, const char **src) {
    size_t n = 0;
    while (**src && **src != '\t') {
        if (n + 1 < cap)
            dest[n++] = **src;
        ++*src;
    }
    dest[n] = 0;
    if (**src == '\t')
        ++*src;
}
static void set_text(char *out, size_t cap, const char *s) {
    out[0] = 0;
    append(out, cap, s);
}
static bool catalog_number(const char **s, char separator, int *out) {
    if (**s < '0' || **s > '9') return false;
    unsigned value = 0;
    do {
        unsigned next = (unsigned)(*(*s)++-'0');
        if (value > (INT32_MAX-next)/10) return false;
        value = value*10+next;
    } while (**s >= '0' && **s <= '9');
    if (**s != separator) return false;
    ++*s;
    *out = (int)value;
    return true;
}

static bool catalog_window_ready(void) {
    int end = catalog.top + (catalog.total-catalog.top < catalog.visible ? catalog.total-catalog.top : catalog.visible);
    return !catalog.total || (catalog.start <= catalog.top && end-catalog.start <= n_packages);
}

static void catalog_reply(const char *s) {
    int serial, category, top, start, total;
#ifdef AGENTICOS_LINUX
    if (strcmp(search.draft,search.query)) return;
#endif
    if (!catalog.accepting || !catalog_number(&s,'\t',&serial) || !catalog_number(&s,'\t',&category) ||
        !catalog_number(&s,'\t',&top) || !catalog_number(&s,'\t',&start) ||
        !catalog_number(&s,'\n',&total) || serial != catalog.serial || category != categories[catalog.category].id ||
        start > top || top > total || top-start >= CATALOG_WINDOW) return;
    catalog.pending = catalog.legacy = catalog.timed_out = false;
    catalog.modern = true;
    running = false;
    n_packages = 0;
    while (*s && n_packages < CATALOG_WINDOW && n_packages < total-start) {
        const char *end = s;
        while (*end && *end != '\n') ++end;
        if (*end != '\n') break;
        const char *tab = s;
        while (tab < end && *tab != '\t') ++tab;
        if (tab == s || end-tab < 4 || tab[2] != '\t' || (tab[1] != '0' && tab[1] != '1')) break;
        int i = n_packages++;
        read_field(packages[i].id,sizeof packages[i].id,&s);
        packages[i].installed = *s == '1';
        s += 2;
        size_t n = 0;
        while (s < end && n+1 < sizeof packages[i].title) packages[i].title[n++] = *s++;
        packages[i].title[n] = 0;
        s = end+1;
    }
    catalog.total = total;
    catalog.start = start;
    if (catalog.top == catalog.requested_top) catalog.top = top;
    int last = total > catalog.visible ? total-catalog.visible : 0;
    if (catalog.top > last) catalog.top = last;
    if (selected < catalog.top || selected-catalog.top >= catalog.visible || selected >= total)
        selected = catalog.top;
    if (!*s && catalog_window_ready()) return;
    if (!*s && n_packages == (total-start < CATALOG_WINDOW ? total-start : CATALOG_WINDOW))
        ensure_catalog_window();
}

void app_frame(char kind, const char *s) {
    switch (kind) {
    case 'f':
        if (s[0] == 'C' && s[1] == '\t') { catalog_reply(s+2); break; }
#ifdef AGENTICOS_LINUX
        memset(&search,0,sizeof search);
#endif
        catalog.pending = catalog.modern = false;
        catalog.legacy = true;
        running = false;
        n_packages = 0;
        selected = 0;
        page = 0;
        pages = 0;
        while (*s >= '0' && *s <= '9')
            page = page * 10 + (*s++ - '0');
        if (*s == '/')
            s++;
        while (*s >= '0' && *s <= '9')
            pages = pages * 10 + (*s++ - '0');
        if (page > 0)
            page--;
        break;
    case 'i':
        if (!catalog.modern && n_packages < 5) {
            int i = n_packages++;
            char flag[4];
            read_field(packages[i].id, sizeof packages[i].id, &s);
            read_field(flag, sizeof flag, &s);
            packages[i].installed = flag[0] == '1';
            set_text(packages[i].title, sizeof packages[i].title, s);
        }
        break;
    case 'o':
        // Linux 的標題封包也用於獨立視窗，等主機確認顯示目標再切換程式庫。
#ifndef AGENTICOS_LINUX
        running = true;
#endif
        n_fields = n_actions = 0;
        set_text(title, sizeof title, s);
        break;
    case 'w':
        if (n_fields < 12) {
            int i = n_fields++;
            read_field(fields[i].label, sizeof fields[i].label, &s);
            set_text(fields[i].value, sizeof fields[i].value, s);
        }
        break;
    case 'j':
        if (n_actions < 12) {
            int i = n_actions++;
            read_field(actions[i].id, sizeof actions[i].id, &s);
            set_text(actions[i].label, sizeof actions[i].label, s);
        }
        break;
    case 'k':
        input[0] = 0;
        break;
    }
}
static void request_page(int n) {
    if (n < 0 || n >= pages)
        return;
    char digits[16] = "";
    append_number(digits, sizeof digits, n);
    send_frame('F', digits);
}
static void clear_catalog_rows(void) {
    catalog.top = catalog.total = catalog.start = n_packages = selected = 0;
}
static void request_catalog(void) {
    if (catalog.serial == INT32_MAX) catalog.serial = 0;
#ifdef AGENTICOS_LINUX
    if (strcmp(search.query,search.draft)) {
        strcpy(search.query,search.draft);
        clear_catalog_rows();
    }
    search.due = 0;
    char request[DESKTOP_EDIT_BYTES+80] = "C\t";
#else
    char request[80] = "C\t";
#endif
    append_number(request,sizeof request,(unsigned)++catalog.serial);
    append(request,sizeof request,"\t");
    append_number(request,sizeof request,(unsigned)categories[catalog.category].id);
    append(request,sizeof request,"\t");
    append_number(request,sizeof request,(unsigned)catalog.top);
    append(request,sizeof request,"\t");
    append_number(request,sizeof request,(unsigned)catalog.visible);
#ifdef AGENTICOS_LINUX
    bool include_tools = categories[catalog.category].id == CATALOG_INSTALLED && catalog.show_system_tools;
    if (*search.query || include_tools) {
        append(request,sizeof request,"\t");
        append(request,sizeof request,search.query);
    }
    if (include_tools) append(request,sizeof request,"\tsystem");
#endif
    catalog.requested_top = catalog.top;
    catalog.timed_out = false;
    catalog.pending = catalog.accepting = true;
    catalog.deadline = hal.millis()+10000;
    send_frame('F',request);
}

static void ensure_catalog_window(void) {
    if (!catalog.pending && !catalog_window_ready()) request_catalog();
}

void app_catalog(void) {
    if (catalog.legacy) request_page(page);
    else request_catalog();
}
void app_open_id(const char *id) {
    catalog.pending = catalog.accepting = false;
#ifdef AGENTICOS_LINUX
    search.focused = false;
#endif
    set_text(app_id, sizeof app_id, id);
    offset = action_page = 0;
    input[0] = 0;
    send_frame('L', app_id);
}
void app_language_changed(void) {
    if (running)
        send_frame('L', app_id);
    else
        app_catalog();
}
static int package_index(int index) {
    return catalog.modern ? index-catalog.start : index;
}

static void choose(int index) {
    int i = package_index(index);
    if (i < 0 || i >= n_packages)
        return;
    if (packages[i].installed)
        app_open_id(packages[i].id);
    else
        send_frame('I', packages[i].id);
}
static void invoke(int i) {
    if (i < 0 || i >= n_actions)
        return;
    char cmd[2140] = "";
    append(cmd, sizeof cmd, actions[i].id);
    append(cmd, sizeof cmd, "\t");
    append(cmd, sizeof cmd, input);
    send_frame('W', cmd);
}
#ifdef AGENTICOS_LINUX
#include "../linux/ui/surface.h"
#include "../linux/ui/controls.h"
#include "../linux/ui/collection.h"
#include "../linux/ui/input-text.h"
#include "../linux/shell/shell-menu.h"
#include "../linux/ui/theme-runtime.h"

static struct ControlRect package_launch_button(int right,int y,bool installed) {
    int width = installed ? 40 : text_width(tr(T_install))+20;
    if (!installed && width < 80) width = 80;
    return (struct ControlRect){right-8-width,y+7+catalog_extra(),width,36};
}
static struct ControlRect package_uninstall_button(int right,int y) {
    struct ControlRect launch = package_launch_button(right,y,true);
    int width = text_width(tr(T_uninstall))+36;
    if (width < 90) width = 90;
    return (struct ControlRect){launch.x-6-width,launch.y,width,launch.h};
}
static struct ControlRect dock_pin_button(int right,int y) {
    struct ControlRect uninstall = package_uninstall_button(right,y);
    return (struct ControlRect){uninstall.x-46,uninstall.y,40,uninstall.h};
}
#endif
void app_pin_selected(void) {
#ifdef AGENTICOS_LINUX
    int index = package_index(selected);
    if (!running && index >= 0 && index < n_packages && packages[index].installed)
        shell_dock_pin_request(packages[index].id);
#endif
}
#ifdef AGENTICOS_LINUX
void app_move_dock_selected(int direction) {
    int index = package_index(selected);
    if (!running && index >= 0 && index < n_packages && packages[index].installed)
        shell_dock_shift(packages[index].id,direction);
}
#endif
static void app_status(int x, int y, int right, const char *status) {
#ifdef AGENTICOS_LINUX
    if ((!running && (catalog.pending || search.due)) || desktop_waiting("FILWZY\x18\x0f")) {
        linux_activity(x, y - 3, ACCENT);
        x += 27;
        status = tr(T_monitor_loading);
    }
#endif
    label(x, y, status, DIM, 1, right);
}

static void draw_package(int i,int index,int x,int end,int y) {
    int text_right = end-200;
    int text_left = x+12;
#ifdef AGENTICOS_LINUX
    bool installed = packages[i].installed;
    struct ControlRect launch = package_launch_button(end,y,installed);
    text_right = launch.x-10;
    if (index == selected) control_row(x,y,end-x,CATALOG_ROW-4,true);
    else control_card(x,y,end-x,CATALOG_ROW-4);
    if (installed) {
        struct ControlRect uninstall = package_uninstall_button(end,y);
        control_action(uninstall.x,uninstall.y,uninstall.w,IC_DELETE,tr(T_uninstall),false);
        control_icon_action(launch,IC_OPEN,T_open,true);
        text_right = uninstall.x-10;
        if (shell_dock_available()) {
            struct ControlRect pin = dock_pin_button(end,y);
            bool pinned = shell_dock_pinned(packages[i].id);
            text_right = pin.x-10;
            if (pinned || !shell_dock_full())
                control_icon_action(pin,IC_PIN,pinned ? T_app_dock_unpin : T_app_dock_pin,pinned);
            else {
                control_row(pin.x,pin.y,pin.w,pin.h,false);
                linux_icon(IC_PIN,pin.x+10,pin.y+8,20,DIM,0);
            }
        }
    } else {
        control_face(launch.x,launch.y,launch.w,launch.h,true);
        row_label(launch.x,launch.y,launch.w,launch.h,tr(T_install),PAPER,1,true);
    }
    if (text_right-x >= 92) {
        theme_app_icon(x+7,y+8+catalog_extra(),34,packages[i].id,packages[i].title);
        text_left = x+49;
    }
#else
    rect(x,y,end-x,CATALOG_ROW-4,index == selected ? TINT : PAPER);
    if (packages[i].installed) button(end-182,y+9,90,tr(T_uninstall),false);
    button(end-86,y+9,80,tr(packages[i].installed ? T_open : T_install),true);
#endif
    label(text_left,y+5,packages[i].title,INK,1,text_right);
    label(text_left,y+26+catalog_extra(),packages[i].id,DIM,1,text_right);
}


static int category_width(void) {
    int width = 128 + 6*catalog_extra();
#ifdef AGENTICOS_LINUX
    int required = text_width(tr(T_app_show_system_tools))+CONTROL_SWITCH_WIDTH+30;
    if (required > width) width = required;
#endif
    return width;
}
#define CATEGORY_WIDTH category_width()
static int catalog_list_x(void) { return SIDE+26+CATEGORY_WIDTH+12; }
static int catalog_last(void) { return catalog.total > catalog.visible ? catalog.total-catalog.visible : 0; }

static void set_catalog_top(int top) {
    catalog.top = top < 0 ? 0 : top > catalog_last() ? catalog_last() : top;
    if (selected < catalog.top || selected-catalog.top >= catalog.visible) selected = catalog.top;
    ensure_catalog_window();
}

static void select_category(int category) {
    if (category == catalog.category) return;
    catalog.category = category;
    clear_catalog_rows();
    request_catalog();
}

#ifdef AGENTICOS_LINUX
static struct ScrollBarInput catalog_scroll;
static struct ControlRect search_clear_box(int right) {
    return (struct ControlRect){right-82,80,36,36};
}
static struct ControlRect search_box(int right) {
    int left = right-332;
    int title_end = SIDE+40+2*text_width(tr(T_catalog));
    if (left < title_end) left = title_end;
    if (left > right-218) left = right-218;
    int end = *search.draft ? search_clear_box(right).x-6 : right-46;
    return (struct ControlRect){left,80,end-left,36};
}
char *app_search_editor(void) { return search.focused && !running ? search.draft : NULL; }
bool app_search_find(void) {
    if (running || catalog.legacy) return false;
    search.focused = true;
    input_caret_reset();
    desktop_invalidate();
    return true;
}
bool app_search_field(int x,int y,int width) {
    return !catalog.legacy && control_contains(search_box(width-24),x,y) && app_search_find();
}
void app_search_finish(void) {
    search.focused = false;
    if (search.due || strcmp(search.draft,search.query)) request_catalog();
    desktop_invalidate();
}
static void draw_search(int right,const char *candidates) {
    struct ControlRect box = search_box(right);
    bool focused = search.focused && window_focus() == WIN_APPS;
    int end = box.x+box.w-8;
    control_field(box.x,box.y,box.w,box.h,focused);
    linux_icon(IC_SEARCH,box.x+8,box.y+10,16,DIM,0);
    if (*search.draft) control_icon_action(search_clear_box(right),IC_CLOSE,T_hint_clear_search,false);
    if (focused && *candidates) {
        int preview = text_width(candidates)+6;
        if (preview > box.w/2) preview = box.w/2;
        label(end-preview,box.y+10,candidates,ACCENT,1,end);
        end -= preview;
    }
    input_draw_line(box.x+30,box.y+10,end,search.draft,tr(T_app_search),focused);
}
static struct ScrollBar catalog_bar(int w,int h) {
    return scroll_bar((struct ControlRect){w-46,CATALOG_TOP,22,h-CATALOG_TOP-84},
                      (size_t)catalog.total,(size_t)catalog.visible,(size_t)catalog.top);
}

void app_scroll(int x,int y,int w,int h,int lines) {
    if (!catalog.modern || running || x < catalog_list_x() || x >= w-24 || y < CATALOG_TOP || y >= h-84) return;
    scroll_bar_show(&catalog_scroll,hal.millis());
    set_catalog_top((int)scroll_step((size_t)catalog.top,(size_t)catalog_last(),lines));
    desktop_invalidate();
}

void app_scroll_hover(int x,int y,int w,int h) {
    if (catalog.modern && !running && scroll_bar_hover(catalog_bar(w,h),&catalog_scroll,x,y,hal.millis()))
        desktop_invalidate();
}

bool app_scroll_motion(int y,bool down,int w,int h) {
    if (!catalog_scroll.dragging) return false;
    if (!catalog.modern || running || window_focus() != WIN_APPS) {
        catalog_scroll.dragging = false;
        return false;
    }
    size_t next = (size_t)catalog.top;
    if (scroll_bar_motion(catalog_bar(w,h),&catalog_scroll,y,down,hal.millis(),&next))
        set_catalog_top((int)next);
    desktop_invalidate();
    return true;
}

void app_scroll_tick(uint64_t now) {
    if (!running && !catalog.legacy && window_get(WIN_APPS)->open) {
        if (strcmp(search.draft,search.query)) {
            strcpy(search.query,search.draft);
            clear_catalog_rows();
            catalog.pending = catalog.accepting = false;
            search.due = now+140;
            desktop_invalidate();
        } else if (search.due && now >= search.due) {
            request_catalog();
            desktop_invalidate();
        }
    }
    if (catalog.pending && now >= catalog.deadline) {
        catalog.pending = false;
        catalog.timed_out = true;
        desktop_invalidate();
    }
    if (scroll_bar_tick(&catalog_scroll,now)) desktop_invalidate();
}
#endif

#ifdef AGENTICOS_LINUX
static struct ControlRect system_tools_box(int h) {
    int height = 36+catalog_extra();
    return (struct ControlRect){SIDE+26,h-20-height,CATEGORY_WIDTH,height};
}
#endif

static int category_row_height(int h) {
#ifdef AGENTICOS_LINUX
    int available = (system_tools_box(h).y-8-CATALOG_TOP)/CATEGORY_COUNT;
    if (available < CATEGORY_ROW) return available > 0 ? available : 1;
#else
    (void)h;
#endif
    return CATEGORY_ROW;
}

static void draw_catalog(int w,int h,int left,int right,const char *status) {
    int rows = (h-CATALOG_TOP-84)/CATALOG_ROW;
    int visible = rows < 1 ? 1 : rows > CATALOG_WINDOW ? CATALOG_WINDOW : rows;
    if (visible != catalog.visible) {
        catalog.visible = visible;
        set_catalog_top(catalog.top);
    }
    int row_height = category_row_height(h), width = CATEGORY_WIDTH;
    int list = catalog_list_x(), end = right-22;
    for (int i = 0; i < CATEGORY_COUNT; ++i) {
        int y = CATALOG_TOP+i*row_height;
#ifdef AGENTICOS_LINUX
        control_row(left,y,width,row_height-2,i == catalog.category);
        row_label(left+10,y,width-20,row_height-2,tr(categories[i].title),INK,1,false);
#else
        if (i == catalog.category) rect(left,y,width,row_height-2,TINT);
        label(left+8,y+5,tr(categories[i].title),INK,1,left+width-4);
#endif
    }
    if (catalog_window_ready()) {
        for (int row = 0; row < visible && row+catalog.top < catalog.total; ++row) {
            int index = catalog.top+row;
            draw_package(package_index(index),index,list,end,CATALOG_TOP+row*CATALOG_ROW);
        }
        if (!catalog.total && !catalog.pending
#ifdef AGENTICOS_LINUX
            && !search.due
#endif
        ) {
            unsigned empty = !catalog.modern || catalog.timed_out ? T_monitor_unavailable :
                categories[catalog.category].id == CATALOG_INSTALLED ? T_app_installed_empty : T_app_category_empty;
#ifdef AGENTICOS_LINUX
            if (empty != T_monitor_unavailable && *search.query) empty = T_app_search_empty;
#endif
            label(list+10,CATALOG_TOP+12,tr(empty),DIM,1,end);
        }
    } else if (!catalog.pending) label(list+10,CATALOG_TOP+12,tr(T_monitor_unavailable),DIM,1,end);
#ifdef AGENTICOS_LINUX
    if (categories[catalog.category].id == CATALOG_INSTALLED)
        control_switch_row(system_tools_box(h),tr(T_app_show_system_tools),catalog.show_system_tools,false);
    scroll_bar_draw(catalog_bar(w,h),&catalog_scroll);
    if (shell_dock_full()) status = tr(T_dock_full);
#else
    (void)w;
#endif
    char count[42] = "";
    if (catalog.total) {
        append_number(count,sizeof count,(unsigned)catalog.top+1);
        append(count,sizeof count,"–");
        int last = catalog.total-catalog.top < visible ? catalog.total : catalog.top+visible;
        append_number(count,sizeof count,(unsigned)last);
        append(count,sizeof count," / ");
        append_number(count,sizeof count,(unsigned)catalog.total);
    }
    label(list,h-49,count,DIM,1,end);
    app_status(list,h-76,right,status);
}

#ifdef AGENTICOS_LINUX
static struct ControlRect app_import_box(int right) { return (struct ControlRect){right-40,80,40,36}; }
static struct ControlRect app_library_box(int right) { return (struct ControlRect){right-40,78,40,36}; }
static struct ControlRect app_page_box(int left,int height,bool next) {
    return (struct ControlRect){left+(next ? 46 : 0),height-57,40,36};
}
static struct ControlRect app_commands_box(int right,int height,bool next) {
    return (struct ControlRect){right-(next ? 38 : 78),height-59,36,36};
}
#endif
void app_draw(int w, int h, const char *status, const char *candidates) {
    int x = SIDE + 26, end = w - 24;
    if (!running) {
#ifdef AGENTICOS_LINUX
        label(x,86,tr(T_catalog),INK,2,catalog.legacy ? end-50 : search_box(end).x-12);
        control_icon_action(app_import_box(end),IC_INSTALL,T_import_app,false);
#else
        label(x, 86, tr(T_catalog), INK, 2, end - 150);
        button(end - 136, 80, 136, tr(T_import_app), false);
#endif
        if (!catalog.legacy) {
#ifdef AGENTICOS_LINUX
            draw_search(end,candidates);
#endif
            draw_catalog(w,h,x,end,status);
            return;
        }
        label(x, CATALOG_TOP+2, tr(T_app_hint), DIM, 1, end);
        for (int i = 0; i < n_packages; i++) draw_package(i,i,x,end,LEGACY_TOP+i*LEGACY_ROW);
#ifdef AGENTICOS_LINUX
        if (page > 0) control_icon_action(app_page_box(x,h,false),IC_BACK,T_previous,false);
        if (page+1 < pages) control_icon_action(app_page_box(x,h,true),IC_FORWARD,T_next,false);
        int page_label = x+98;
#else
        button(x, h - 57, 96, tr(T_previous), false);
        button(x + 103, h - 57, 80, tr(T_next), false);
        int page_label = x+199;
#endif
        char index[32] = "";
        append_number(index, sizeof index, page + 1);
        append(index, sizeof index, " / ");
        append_number(index, sizeof index, pages);
        label(page_label, h - 49, index, DIM, 1, end);
#ifdef AGENTICOS_LINUX
        if (shell_dock_full()) status = tr(T_dock_full);
#endif
        app_status(x, h - 83, end, status);
        return;
    }
#ifdef AGENTICOS_LINUX
    label(x,82,title,INK,2,end-50);
    control_icon_action(app_library_box(end),IC_APPS,T_library,false);
#else
    label(x, 82, title, INK, 2, end - 125);
    button(end - 109, 78, 109, tr(T_library), false);
#endif
    int top = 140, bottom = h - 193, total = 0;
    for (int i = 0; i < n_fields; i++)
        total = wrap(x, total + 22, end, fields[i].value, 1, 0, INK) + 12;
    max_offset = total > (bottom - top) ? total - (bottom - top) : 0;
    if (offset > max_offset)
        offset = max_offset;
#ifdef AGENTICOS_LINUX
    if (n_fields && bottom > top) control_card(x - 8, top - 7, end - x + 16, bottom - top + 12);
#endif
    int y = top - offset;
    for (int i = 0; i < n_fields; i++) {
        if (y >= top && y + 16 < bottom)
            label(x, y, fields[i].label, ACCENT, 1, end);
        y = wrap(x, y + 22, end, fields[i].value, top, bottom, INK) + 12;
    }
    app_status(x, bottom + 9, end, status);
    rect(x, h - 150, end - x, 70, LINE);
    rect(x + 1, h - 149, end - x - 2, 68, PAPER);
    if (input[0]) {
#ifdef AGENTICOS_LINUX
        desktop_wrap_input(x + 10, h - 138, end - 12, input, h - 141, h - 100,
                           desktop_clipboard_editor() == input);
#else
        int lines = wrap(x + 10, 0, end - 12, input, 1, 0, INK);
        int yy = h - 140 - (lines > 40 ? lines - 40 : 0);
        wrap(x + 10, yy, end - 12, input, h - 140, h - 96, INK);
#endif
    } else {
#ifdef AGENTICOS_LINUX
        input_draw_line(x + 10, h - 138, end - 12, input, tr(T_app_draft),
                   desktop_clipboard_editor() == input);
#else
        label(x + 10, h - 135, tr(T_app_draft), DIM, 1, end);
#endif
    }
    if (*candidates)
        label(x + 10, h - 100, candidates, ACCENT, 1, end);
    int bw = (end - x - 82) / 3;
    for (int i = 0; i < 3 && action_page + i < n_actions; i++)
        button(x + i * bw, h - 59, bw - 4, actions[action_page + i].label, i == 0);
#ifdef AGENTICOS_LINUX
    if (action_page >= 3) control_icon_action(app_commands_box(end,h,false),IC_BACK,T_previous,false);
    if (action_page+3 < n_actions) control_icon_action(app_commands_box(end,h,true),IC_FORWARD,T_next,false);
#else
    if (n_actions > 3) {
        button(end - 78, h - 59, 36, "<", false);
        button(end - 38, h - 59, 36, ">", false);
    }
#endif
}
static void click_package(int index,int mx,int my,int right,int y) {
    int i = package_index(index);
    if (i < 0 || i >= n_packages || my-y >= CATALOG_ROW-4) return;
    selected = index;
#ifdef AGENTICOS_LINUX
    bool installed = packages[i].installed;
    if (installed && shell_dock_available() && control_contains(dock_pin_button(right,y),mx,my)) {
        app_pin_selected();
    } else if (control_contains(package_launch_button(right,y,installed),mx,my)) choose(index);
    else if (installed && control_contains(package_uninstall_button(right,y),mx,my)) send_frame('Z',packages[i].id);
#else
    if (mx >= right-86) choose(index);
    else if (mx >= right-182 && packages[i].installed) send_frame('Z',packages[i].id);
#endif
}

void app_pick_import(void) {
#ifdef AGENTICOS_LINUX
    window_open(WIN_APPS);
    file_picker_open_app(WIN_APPS,".");
#else
    send_frame('Y',"");
#endif
}

bool app_click(int mx, int my, int w, int h) {
    int x = SIDE + 26, end = w - 24;
    if (mx < x || mx > end)
        return false;
    if (!running) {
#ifdef AGENTICOS_LINUX
        if (control_contains(app_import_box(end),mx,my))
#else
        if (my >= 80 && my < 112 && mx >= end - 136)
#endif
            app_pick_import();
        else if (!catalog.legacy) {
#ifdef AGENTICOS_LINUX
            if (*search.draft && control_contains(search_clear_box(end),mx,my)) {
                desktop_discard_input();
                search.draft[0] = 0;
                app_search_finish();
                return true;
            }
            if (app_search_field(mx,my,w)) return true;
            if (search.focused) {
                desktop_commit_input();
                app_search_finish();
            }
            if (categories[catalog.category].id == CATALOG_INSTALLED && control_contains(system_tools_box(h),mx,my)) {
                catalog.show_system_tools = !catalog.show_system_tools;
                clear_catalog_rows();
                request_catalog();
                return true;
            }
#endif
            int row_height = category_row_height(h);
            if (mx < x+CATEGORY_WIDTH && my >= CATALOG_TOP && my < CATALOG_TOP+CATEGORY_COUNT*row_height) {
                select_category((my-CATALOG_TOP)/row_height);
                return true;
            }
#ifdef AGENTICOS_LINUX
            size_t next = (size_t)catalog.top;
            if (scroll_bar_press(catalog_bar(w,h),&catalog_scroll,mx,my,hal.millis(),&next)) {
                set_catalog_top((int)next);
                return true;
            }
#endif
            int list = catalog_list_x(), right = end-22;
            if (mx >= list && mx < right && my >= CATALOG_TOP && catalog_window_ready()) {
                int row = (my-CATALOG_TOP)/CATALOG_ROW;
                if (row < catalog.visible && row < catalog.total-catalog.top)
                    click_package(catalog.top+row,mx,my,right,CATALOG_TOP+row*CATALOG_ROW);
            }
        } else if (my >= LEGACY_TOP && my < LEGACY_TOP + LEGACY_ROW * n_packages) {
            int i = (my - LEGACY_TOP) / LEGACY_ROW;
            click_package(i,mx,my,end,LEGACY_TOP+LEGACY_ROW*i);
        }
#ifdef AGENTICOS_LINUX
        else if (page > 0 && control_contains(app_page_box(x,h,false),mx,my)) request_page(page-1);
        else if (page+1 < pages && control_contains(app_page_box(x,h,true),mx,my)) request_page(page+1);
    } else if (control_contains(app_library_box(end),mx,my)) app_catalog();
    else if (action_page >= 3 && control_contains(app_commands_box(end,h,false),mx,my)) action_page -= 3;
    else if (action_page+3 < n_actions && control_contains(app_commands_box(end,h,true),mx,my)) action_page += 3;
    else if (my >= h-59 && my < h-27 && mx < end-82)
        invoke(action_page + (mx-x)/((end-x-82)/3));
#else
        else if (my >= h - 57 && my < h - 25) {
            if (mx < x + 96)
                request_page(page - 1);
            else if (mx >= x + 103 && mx < x + 183)
                request_page(page + 1);
        }
    } else if (my >= 78 && my < 110 && mx >= end - 109)
        app_catalog();
    else if (my >= h - 59 && my < h - 27) {
        if (mx >= end - 78) {
            if (mx < end - 40 && action_page >= 3)
                action_page -= 3;
            else if (mx >= end - 38 && action_page + 3 < n_actions)
                action_page += 3;
        } else
            invoke(action_page + (mx - x) / ((end - x - 82) / 3));
    }
#endif
    return true;
}
static void uninstall_selected(void) {
    int i = package_index(selected);
    if (i >= 0 && i < n_packages && packages[i].installed) send_frame('Z',packages[i].id);
}

bool app_key(unsigned scan) {
    if (!running) {
        if (!catalog.legacy) {
            if (scan == KEY_F5) {
                request_catalog();
            } else if (scan == KEY_LEFT || scan == KEY_RIGHT) {
                int step = scan == KEY_LEFT ? CATEGORY_COUNT-1 : 1;
                select_category((catalog.category+step)%CATEGORY_COUNT);
            } else if (scan == KEY_ENTER || scan == KEY_KP_ENTER) {
                choose(selected);
            } else if (scan == KEY_DELETE) {
                uninstall_selected();
            } else if (scan == KEY_DOWN || scan == KEY_UP) {
                int next = selected+(scan == KEY_DOWN ? 1 : -1);
                if (next >= 0 && next < catalog.total) {
                    int top = catalog.top;
                    if (next < top) top = next;
                    else if (next-top >= catalog.visible) top = next-catalog.visible+1;
                    set_catalog_top(top);
                    selected = next;
                }
            } else if (scan == KEY_PAGEUP || scan == KEY_PAGEDOWN) {
                int top = catalog.top;
                if (scan == KEY_PAGEUP) top -= catalog.visible;
                else top += catalog.visible < catalog.total-top ? catalog.visible : catalog.total-top;
                set_catalog_top(top);
            } else if (scan == KEY_HOME || scan == KEY_END) {
                set_catalog_top(scan == KEY_HOME ? 0 : catalog_last());
            }
#ifdef AGENTICOS_LINUX
            if (scan == KEY_PAGEUP || scan == KEY_PAGEDOWN || scan == KEY_HOME || scan == KEY_END ||
                scan == KEY_DOWN || scan == KEY_UP) scroll_bar_show(&catalog_scroll,hal.millis());
#endif
            return true;
        }
        if (scan == KEY_DOWN && selected + 1 < n_packages)
            selected++;
        else if (scan == KEY_UP && selected > 0)
            selected--;
        else if (scan == KEY_PAGEUP)
            request_page(page - 1);
        else if (scan == KEY_PAGEDOWN)
            request_page(page + 1);
        else if (scan == KEY_ENTER)
            choose(selected);
        else if (scan == KEY_DELETE)
            uninstall_selected();
        return true;
    }
    if (scan == KEY_ESCAPE) {
        app_catalog();
        return true;
    }
    if (scan == KEY_PAGEUP) {
        offset = offset > 100 ? offset - 100 : 0;
        return true;
    }
    if (scan == KEY_PAGEDOWN) {
        offset += 100;
        return true;
    }
    if (scan == KEY_ENTER) {
        invoke(action_page);
        return true;
    }
    return false;
}
