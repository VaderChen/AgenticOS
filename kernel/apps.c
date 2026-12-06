#include "ui.h"
#include "strings.h"
#ifdef AGENTICOS_LINUX
#include "../linux/file-picker.h"
#endif
enum { CATALOG_WINDOW = 40, CATEGORY_COUNT = 7, CATALOG_TOP = 150, CATALOG_ROW = 54 };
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
    bool modern, legacy, pending, accepting;
} catalog = {.visible=6};
static void request_catalog(void);
static void ensure_catalog_window(void);
bool app_opened(void) { return running; }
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
    if (!catalog.accepting || !catalog_number(&s,'\t',&serial) || !catalog_number(&s,'\t',&category) ||
        !catalog_number(&s,'\t',&top) || !catalog_number(&s,'\t',&start) ||
        !catalog_number(&s,'\n',&total) || serial != catalog.serial || category != catalog.category ||
        start > top || top > total || top-start >= CATALOG_WINDOW) return;
    catalog.pending = catalog.legacy = false;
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
        running = true;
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
static void request_catalog(void) {
    if (catalog.serial == INT32_MAX) catalog.serial = 0;
    char request[80] = "C\t";
    append_number(request,sizeof request,(unsigned)++catalog.serial);
    append(request,sizeof request,"\t");
    append_number(request,sizeof request,(unsigned)catalog.category);
    append(request,sizeof request,"\t");
    append_number(request,sizeof request,(unsigned)catalog.top);
    append(request,sizeof request,"\t");
    append_number(request,sizeof request,(unsigned)catalog.visible);
    catalog.requested_top = catalog.top;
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
#include "../linux/surface.h"
#include "../linux/controls.h"
#include "../linux/collection.h"
#include "../linux/input-text.h"
#include "../linux/shell-menu.h"

static struct ControlRect dock_pin_button(int left, int right, int row_y) {
    int width = right-left >= 435 ? 140 : 42;
    return (struct ControlRect){right-190-width,row_y+9,width,36};
}
#endif
void app_pin_selected(void) {
#ifdef AGENTICOS_LINUX
    int index = package_index(selected);
    if (!running && index >= 0 && index < n_packages && packages[index].installed)
        shell_dock_pin_request(packages[index].id);
#endif
}
static void app_status(int x, int y, int right, const char *status) {
#ifdef AGENTICOS_LINUX
    if ((!running && catalog.pending) || desktop_waiting("FILWZY\x18\x0f")) {
        linux_activity(x, y - 3, ACCENT);
        x += 27;
        status = tr(T_monitor_loading);
    }
#endif
    label(x, y, status, DIM, 1, right);
}

static void draw_package(int i,int index,int x,int end,int y) {
    int text_right = end-200;
#ifdef AGENTICOS_LINUX
    if (index == selected) control_row(x,y,end-x,50,true);
    else control_card(x,y,end-x,50);
    if (packages[i].installed && shell_dock_available()) {
        struct ControlRect pin = dock_pin_button(x,end,y);
        bool pinned = shell_dock_pinned(packages[i].id);
        bool available = pinned || !shell_dock_full();
        unsigned caption = pinned ? T_app_dock_unpin : T_app_dock_pin;
        text_right = pin.x-10;
        if (available && pin.w > 42)
            control_action(pin.x,pin.y,pin.w,IC_BOOKMARK,tr(caption),pinned);
        else {
            control_row(pin.x,pin.y,pin.w,pin.h,pinned);
            linux_icon(IC_BOOKMARK,pin.x+11,pin.y+8,20,available ? ACCENT : DIM,0);
            if (available) control_hint(pin,caption);
            if (pin.w > 42) row_label(pin.x+35,pin.y,pin.w-40,pin.h,tr(caption),DIM,1,false);
        }
    }
#else
    rect(x,y,end-x,50,index == selected ? TINT : PAPER);
#endif
    label(x+12,y+5,packages[i].title,INK,1,text_right);
    label(x+12,y+26,packages[i].id,DIM,1,text_right);
    if (packages[i].installed) button(end-182,y+9,90,tr(T_uninstall),false);
    button(end-86,y+9,80,tr(packages[i].installed ? T_open : T_install),true);
}

static const unsigned category_titles[CATEGORY_COUNT] = {
    T_app_category_all,T_app_category_productivity,T_app_category_utilities,T_app_category_development,
    T_app_category_media,T_app_category_games,T_app_category_other,
};
enum { CATEGORY_WIDTH = 128, CATEGORY_ROW = 30 };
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
    catalog.top = catalog.total = catalog.start = n_packages = selected = 0;
    request_catalog();
}

#ifdef AGENTICOS_LINUX
static struct ScrollBarInput catalog_scroll;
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
    if (catalog.pending && now >= catalog.deadline) {
        catalog.pending = false;
        desktop_invalidate();
    }
    if (scroll_bar_tick(&catalog_scroll,now)) desktop_invalidate();
}
#endif

static void draw_catalog(int w,int h,int left,int right,const char *status) {
    int rows = (h-CATALOG_TOP-84)/CATALOG_ROW;
    int visible = rows < 1 ? 1 : rows > CATALOG_WINDOW ? CATALOG_WINDOW : rows;
    if (visible != catalog.visible) {
        catalog.visible = visible;
        set_catalog_top(catalog.top);
    }
    int list = catalog_list_x(), end = right-22;
    for (int i = 0; i < CATEGORY_COUNT; ++i) {
        int y = CATALOG_TOP+i*CATEGORY_ROW;
#ifdef AGENTICOS_LINUX
        control_row(left,y,CATEGORY_WIDTH,CATEGORY_ROW-2,i == catalog.category);
        row_label(left+10,y,CATEGORY_WIDTH-20,CATEGORY_ROW-2,tr(category_titles[i]),INK,1,false);
#else
        if (i == catalog.category) rect(left,y,CATEGORY_WIDTH,CATEGORY_ROW-2,TINT);
        label(left+8,y+5,tr(category_titles[i]),INK,1,left+CATEGORY_WIDTH-4);
#endif
    }
    if (catalog_window_ready()) {
        for (int row = 0; row < visible && row+catalog.top < catalog.total; ++row) {
            int index = catalog.top+row;
            draw_package(package_index(index),index,list,end,CATALOG_TOP+row*CATALOG_ROW);
        }
        if (!catalog.total && !catalog.pending) label(list+10,CATALOG_TOP+12,tr(T_app_category_empty),DIM,1,end);
    } else if (!catalog.pending) label(list+10,CATALOG_TOP+12,tr(T_monitor_unavailable),DIM,1,end);
#ifdef AGENTICOS_LINUX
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

void app_draw(int w, int h, const char *status, const char *candidates) {
    int x = SIDE + 26, end = w - 24;
    if (!running) {
        label(x, 86, tr(T_catalog), INK, 2, end - 150);
        button(end - 136, 80, 136, tr(T_import_app), false);
        if (catalog.modern) { draw_catalog(w,h,x,end,status); return; }
        label(x, 132, tr(T_app_hint), DIM, 1, end);
        for (int i = 0; i < n_packages; i++) draw_package(i,i,x,end,173+i*60);
        button(x, h - 57, 96, tr(T_previous), false);
        button(x + 103, h - 57, 80, tr(T_next), false);
        char index[32] = "";
        append_number(index, sizeof index, page + 1);
        append(index, sizeof index, " / ");
        append_number(index, sizeof index, pages);
        label(x + 199, h - 49, index, DIM, 1, end);
#ifdef AGENTICOS_LINUX
        if (shell_dock_full()) status = tr(T_dock_full);
#endif
        app_status(x, h - 83, end, status);
        return;
    }
    label(x, 82, title, INK, 2, end - 125);
    button(end - 109, 78, 109, tr(T_library), false);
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
    if (n_actions > 3) {
        button(end - 78, h - 59, 36, "<", false);
        button(end - 38, h - 59, 36, ">", false);
    }
}
static void click_package(int index,int mx,int my,int left,int right,int y) {
    int i = package_index(index);
    if (i < 0 || i >= n_packages || my-y >= 50) return;
    selected = index;
#ifdef AGENTICOS_LINUX
    if (packages[i].installed && shell_dock_available() &&
        control_contains(dock_pin_button(left,right,y),mx,my)) {
        app_pin_selected();
        return;
    }
#else
    (void)left;
#endif
    if (mx >= right-86) choose(index);
    else if (mx >= right-182 && packages[i].installed) send_frame('Z',packages[i].id);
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
        if (my >= 80 && my < 112 && mx >= end - 136)
            app_pick_import();
        else if (catalog.modern) {
            if (mx < x+CATEGORY_WIDTH && my >= CATALOG_TOP && my < CATALOG_TOP+CATEGORY_COUNT*CATEGORY_ROW) {
                select_category((my-CATALOG_TOP)/CATEGORY_ROW);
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
                    click_package(catalog.top+row,mx,my,list,right,CATALOG_TOP+row*CATALOG_ROW);
            }
        } else if (my >= 173 && my < 173 + 60 * n_packages) {
            int i = (my - 173) / 60;
            click_package(i,mx,my,x,end,173+60*i);
        } else if (my >= h - 57 && my < h - 25) {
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
    return true;
}
static void uninstall_selected(void) {
    int i = package_index(selected);
    if (i >= 0 && i < n_packages && packages[i].installed) send_frame('Z',packages[i].id);
}

bool app_key(unsigned scan) {
    if (!running) {
        if (catalog.modern) {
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
