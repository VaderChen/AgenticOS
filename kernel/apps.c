#include "ui.h"
#include "strings.h"
static struct {
    char id[56], title[180];
    bool installed;
} packages[5];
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
void app_frame(char kind, const char *s) {
    switch (kind) {
    case 'f':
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
        if (n_packages < 5) {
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
void app_catalog(void) { request_page(page); }
void app_open_id(const char *id) {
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
static void choose(int i) {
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
    if (!running && selected < n_packages && packages[selected].installed)
        shell_dock_pin_request(packages[selected].id);
#endif
}
static void app_status(int x, int y, int right, const char *status) {
#ifdef AGENTICOS_LINUX
    if (desktop_waiting("FILWZY\x18")) {
        linux_activity(x, y - 3, ACCENT);
        x += 27;
        status = tr(T_monitor_loading);
    }
#endif
    label(x, y, status, DIM, 1, right);
}
void app_draw(int w, int h, const char *status, const char *candidates) {
    int x = SIDE + 26, end = w - 24;
    if (!running) {
        label(x, 86, tr(T_catalog), INK, 2, end - 150);
        button(end - 136, 80, 136, tr(T_import_app), false);
        label(x, 132, tr(T_app_hint), DIM, 1, end);
        for (int i = 0; i < n_packages; i++) {
            int y = 173 + i * 60;
            int text_right = end-200;
#ifdef AGENTICOS_LINUX
            if (i == selected) control_row(x, y, end - x, 50, true);
            else control_card(x, y, end - x, 50);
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
                    if (pin.w > 42)
                        row_label(pin.x+35,pin.y,pin.w-40,pin.h,tr(caption),DIM,1,false);
                }
            }
#else
            rect(x, y, end - x, 50, i == selected ? TINT : PAPER);
#endif
            label(x + 12, y + 5, packages[i].title, INK, 1, text_right);
            label(x + 12, y + 26, packages[i].id, DIM, 1, text_right);
            if (packages[i].installed)
                button(end - 182, y + 9, 90, tr(T_uninstall), false);
            button(end - 86, y + 9, 80, tr(packages[i].installed ? T_open : T_install), true);
        }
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
bool app_click(int mx, int my, int w, int h) {
    int x = SIDE + 26, end = w - 24;
    if (mx < x || mx > end)
        return false;
    if (!running) {
        if (my >= 80 && my < 112 && mx >= end - 136)
            send_frame('Y', "");
        else if (my >= 173 && my < 173 + 60 * n_packages) {
            int i = (my - 173) / 60;
            if ((my - 173) % 60 < 50) {
                selected = i;
#ifdef AGENTICOS_LINUX
                if (packages[i].installed && shell_dock_available() &&
                    control_contains(dock_pin_button(x,end,173+60*i),mx,my)) {
                    app_pin_selected();
                    return true;
                }
#endif
                if (mx >= end - 86)
                    choose(i);
                else if (mx >= end - 182 && packages[i].installed)
                    send_frame('Z', packages[i].id);
            }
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
bool app_key(unsigned scan) {
    if (!running) {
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
        else if (scan == KEY_DELETE && selected < n_packages && packages[selected].installed)
            send_frame('Z', packages[selected].id);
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
