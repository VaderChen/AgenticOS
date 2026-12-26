#include "system.h"
#include "ui.h"
#include "strings.h"
#ifdef AGENTICOS_LINUX
#include "../linux/ui/collection.h"
#include "../linux/ui/surface.h"
static struct ControlRect run_button(int width,int height) {
    return (struct ControlRect){width-64,height-49,40,36};
}
bool console_run_hit(int x,int y,int width,int height) {
    return control_contains(run_button(width,height),x,y);
}
#endif
static char line[2049], previous[2049], output[RESULT_BYTES];
static int scroll;
char *console_input(void) { return line; }
void console_scroll(int delta) {
    scroll += delta;
    if (scroll < 0)
        scroll = 0;
}
void console_submit(void) {
    if (!*line)
        return;
    static char work[sizeof line];
    memcpy(work, line, length(line) + 1);
    memcpy(previous, line, length(line) + 1);
    char *cmd = work;
    while (*cmd == ' ')
        cmd++;
    char *rest = cmd;
    while (*rest && *rest != ' ')
        rest++;
    if (*rest)
        *rest++ = 0;
    while (*rest == ' ')
        rest++;
    bool quoted = *rest == '"';
    char *path = quoted ? ++rest : rest;
    while (*rest && (quoted ? *rest != '"' : *rest != ' '))
        rest++;
    const char *err = 0;
    if (quoted && !*rest)
        err = "unclosed_quote";
    if (*rest)
        *rest++ = 0;
    while (*rest == ' ')
        rest++;
    if (!err)
        err = system_run(cmd, path, rest, output);
    if (err) {
        output[0] = 0;
        append(output, sizeof output, "error: ");
        append(output, sizeof output, err);
    }
    if (!*output)
        append(output, sizeof output, "OK");
    line[0] = 0;
    scroll = 0;
    send_frame('c', output);
}
void console_draw(int width, int height, const char *candidates) {
    int x = SIDE + 26, end = width - 24, bottom = height - 135;
    label(x, 80, tr(T_console), INK, 2, end);
    label(x, 121, tr(T_console_hint), DIM, 1, end);
    rect(x, 155, end - x, bottom - 155, PAPER);
    label(x + 12, 167, *previous ? previous : "help", ACCENT, 1, end - 12);
    if (!*previous && !*output)
        system_run("help", "", "", output);
    const char *result = output;
    int extent = wrap(x + 12, 0, end - 12, result, 1, 0, INK);
    int max_scroll = extent - (bottom - 204);
    if (max_scroll < 0)
        max_scroll = 0;
    if (scroll > max_scroll)
        scroll = max_scroll;
    wrap(x + 12, 196 - scroll, end - 12, result, 195, bottom - 4, INK);
    rect(x, bottom + 12, end - x, 62, LINE);
    rect(x + 1, bottom + 13, end - x - 2, 60, PAPER);
    label(x + 10, bottom + 22, ">", ACCENT, 1, end);
#ifdef AGENTICOS_LINUX
    desktop_wrap_input(x + 30, bottom + 22, end - 10, line, bottom + 18, bottom + 70,
                       desktop_clipboard_editor() == line);
#else
    int lines = wrap(x + 30, 0, end - 10, line, 1, 0, INK);
    int y = bottom + 22 - (lines > 40 ? lines - 40 : 0);
    wrap(x + 30, y, end - 10, line, bottom + 18, bottom + 70, INK);
#endif
#ifdef AGENTICOS_LINUX
    struct ControlRect run = run_button(width,height);
    label(x,bottom+85,candidates,DIM,1,run.x-8);
    control_icon_action(run,IC_PLAY,T_execute,true);
#else
    label(x, bottom + 85, candidates, DIM, 1, end - 110);
    button(end - 100, height - 49, 100, tr(T_execute), true);
#endif
}
