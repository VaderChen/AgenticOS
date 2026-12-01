#include "strings.h"
#define _POSIX_C_SOURCE 200809L
#include "app-view.h"
#include "font.h"
#include "hardware-status.h"
#include "audio-control.h"
#include "icons.h"
#include "shell-menu.h"
#include "terminal.h"
#include "monitor-view.h"
#include "plan-view.h"
#include "browser/client.h"
#include "surface.h"
#include "webview/client.h"
#include "windows.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <ifaddrs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
enum View { CLOSED, TYPING, WIFI };
static enum View mode;
static char ssid[33], pass[65], notice[100];
static bool password_field, shifted, symbols, hw_shift;
static char wifi_state[96], battery[24], clock_value[32];
static bool wifi_ready, wifi_joining;
static unsigned signal_bars = 3;
static char networks[64][33];
static int netpage;
static bool first_wifi;
static int nnet;
static bool confirm_logout;
static int display_brightness = -1, brightness_offset = -1, pending_brightness = -1;
static int speech_rate = 100, speech_offset = -1;
static unsigned long usage[3];
static char model_name[96];
/* wpa_cli 以跳脫序列傳回非 ASCII 的 SSID，連線時使用原始位元組。 */
static bool wifi_name(const char *s, char out[33]) {
  size_t n = 0;
  while (*s) {
    unsigned char value = (unsigned char)*s++;
    if (value == '\\') {
      if (*s == 'x' && isxdigit((unsigned char)s[1]) &&
          isxdigit((unsigned char)s[2])) {
        char hex[3] = {s[1], s[2], 0};
        value = (unsigned char)strtoul(hex, NULL, 16);
        s += 3;
      } else if (*s == '\\' || *s == '"')
        value = (unsigned char)*s++;
      else
        return false;
    }
    if (value < 32 || value == 127 || n == 32)
      return false;
    out[n++] = (char)value;
  }
  out[n] = 0;
  return n != 0;
}
static bool has_usage;
static uint64_t submitted_at;
void linux_usage_frame(const char *text) {
  has_usage =
      sscanf(text, "%lu\t%lu\t%lu", &usage[0], &usage[1], &usage[2]) == 3;
  desktop_invalidate();
}
void linux_model_frame(const char *text) {
  snprintf(model_name, sizeof model_name, "%s", text);
}
void linux_wifi_open(void) {
  mode = CLOSED;
  notice[0] = 0;
  password_field = false;
  window_open(WIN_WIFI);
}
static const char *letters[] = {"1234567890", "qwertyuiop", "asdfghjkl",
                                "zxcvbnm"};
static const char *marks[] = {"!@#$%^&*()", "-_=+[]{}<>", ";:'\"/\\|`~",
                              ",.? "};

static const char *row(int i) { return symbols ? marks[i] : letters[i]; }
static bool inside(int x, int y, int left, int top, int w, int h) {
  return x >= left && x < left + w && y >= top && y < top + h;
}
static int bound(int value, int low, int high) {
  return value < low ? low : value > high ? high : value;
}
static bool config_save(void) {
  size_t a = strlen(ssid), b = strlen(pass);
  if (!a) {
    snprintf(notice, sizeof notice, "%s", tr(T_wifi_pick));
    return false;
  }
  if ((b && b < 8) ||
      (b == 64 && strspn(pass, "0123456789abcdefABCDEF") != 64)) {
    snprintf(notice, sizeof notice, "%s", tr(T_wifi_length));
    return false;
  }
  snprintf(notice, sizeof notice, "%s", tr(T_wifi_save_failed));
  char tmp[] = "/run/agenticos-wifi/request.XXXXXX";
  int fd = mkstemp(tmp);
  if (fd < 0)
    return false;
  FILE *f = fdopen(fd, "w");
  if (!f) {
    close(fd);
    unlink(tmp);
    return false;
  }
  bool ok = fprintf(f, "%s\n%s\n", ssid, pass) > 0 && !fflush(f) && !fsync(fd);
  if (fclose(f))
    ok = false;
  if (!ok || rename(tmp, "/run/agenticos-wifi/request")) {
    unlink(tmp);
    return false;
  }
  memset(pass, 0, sizeof pass);
  return true;
}
static void character(char c) {
  if(window_focus()==WIN_MONITOR && monitor_editing()){monitor_character(c);return;}
  if (mode == WIFI) {
    char *s = password_field ? pass : ssid;
    size_t n = strlen(s), cap = password_field ? sizeof pass : sizeof ssid;
    if (c == '\b') {
      if (n)
        erase_char(s);
    } else if (n + 1 < cap && c >= 32 && c < 127) {
      s[n] = c;
      s[n + 1] = 0;
    }
  } else {
    static const char plain[] = "\0\0331234567890-=\b\tqwertyuiop[]"
                                "\n\0asdfghjkl;'\x60\0\\zxcvbnm,./\0*\0 ";
    static const char upper[] = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}"
                                "\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
    for (size_t i = 1; i < sizeof plain - 1; i++) {
      if (plain[i] == c) {
        on_key(i, true);
        on_key(i, false);
        break;
      }
      if (upper[i] == c) {
        on_key(KEY_LEFT_SHIFT, true);
        on_key(i, true);
        on_key(i, false);
        on_key(KEY_LEFT_SHIFT, false);
        break;
      }
    }
  }
}
static void remember_setup(void) {
  FILE *f = fopen("/etc/agenticos/wifi-onboarded", "w");
  if (f)
    fclose(f);
}
static void done(void) {
  mode = CLOSED;
  shifted = symbols = false;
}
static void join_wifi(void) {
  if (!config_save())
    return;
  submitted_at = hal.millis();
  snprintf(notice, sizeof notice, "%s", tr(T_wifi_connecting_notice));
  done();
}
static void keyboard_accept(void) {
  if (mode != WIFI) {
    if(window_focus()==WIN_MONITOR && monitor_editing() && monitor_next())return;
    if(window_focus()==WIN_TERMINAL) terminal_bytes("\r");
    else if(window_focus()==WIN_BROWSER) browser_enter();
    else if(window_focus()==WIN_PLANS && plan_editor()) plan_submit();
    done();
  }
  else if (password_field)
    join_wifi();
  else {
    password_field = true;
    shifted = symbols = false;
  }
}
static void boxed(int x, int y, int w, int h, const char *s, bool active) {
  rounded(x, y + 1, w, h, 7, 0xcbd0d6);
  rounded(x, y, w, h - 1, 7, active ? ACCENT : 0xf2f3f5);
  label(x + 6, y + (h - 16) / 2, s, active ? PAPER : INK, 1, x + w - 2);
}
static void field(int x, int y, int w, int h, const char *txt, bool focus) {
  rounded(x - 1, y - 1, w + 2, h + 2, 8, focus ? ACCENT : 0xc4c9d1);
  rounded(x + 1, y + 1, w - 2, h - 2, 7, PAPER);
  label(x + 8, y + (h - 16) / 2, txt, INK, 1, x + w - 6);
}
static void status_line(char *s, size_t cap) {
  FILE *f = fopen("/run/agenticos-wifi/status", "r");
  if (f) {
    if (fgets(s, (int)cap, f))
      s[strcspn(s, "\r\n")] = 0;
    fclose(f);
  }
}
static void ipv4(char *out, size_t size) {
  char interface[64];
  linux_wireless_interface(interface, sizeof interface);
  struct ifaddrs *all = NULL;
  if (getifaddrs(&all))
    return;
  for (struct ifaddrs *p = all; p; p = p->ifa_next)
    if (p->ifa_addr && p->ifa_addr->sa_family == AF_INET &&
        !strcmp(p->ifa_name, interface)) {
      inet_ntop(AF_INET, &((struct sockaddr_in *)p->ifa_addr)->sin_addr, out,
                size);
      break;
    }
  freeifaddrs(all);
}
void linux_open_panel(enum WinId id) {
  done();
  if (id == WIN_WIFI) {
    linux_wifi_open();
    return;
  }
  if (id==WIN_MONITOR) monitor_open();
  if (id==WIN_TERMINAL) terminal_open();
  if (id==WIN_BROWSER) browser_open();
  if (id==WIN_PLANS) plan_view_open();
  if (id == WIN_APPS)
    app_catalog();
  if (id == WIN_USAGE) {
    has_usage = false;
    send_frame('g', "");
  }
  if (id == WIN_ACCOUNT)
    confirm_logout = false;
  if (id == WIN_DISPLAY)
    display_brightness = linux_brightness();
  window_open(id);
}
static bool option_panel(enum WinId id) {
  return id == WIN_INPUT || id == WIN_LANGUAGE || id == WIN_VOICE;
}
static unsigned option_count(enum WinId id) {
  return id == WIN_INPUT ? 3 : UI_LANGUAGE_COUNT + (id == WIN_VOICE);
}
static unsigned selected_option(enum WinId id) {
  return id == WIN_INPUT   ? (unsigned)desktop_cangjie()
         : id == WIN_VOICE ? (desktop_voice_follows_system() ? 0 : desktop_voice_locale() + 1)
                           : desktop_locale();
}
enum { OPTION_TOP = 8, OPTION_ROW = 44, VOICE_OPTION_TOP = 100, TRACK_INSET = 26, RATE_Y = 48 };
static void draw_track(int w, int y, int fill) {
  int span = w - 2 * TRACK_INSET;
  int knob = TRACK_INSET + fill;
  rounded(TRACK_INSET, y - 3, span, 6, 3, LINE);
  if (fill > 0) rounded(TRACK_INSET, y - 3, fill, 6, 3, ACCENT);
  rounded(knob - 11, y - 10, 22, 22, 11, 0xb4bdc8);
  rounded(knob - 10, y - 10, 20, 20, 10, PAPER);
}
static void drag_speech_to(int x, int w) {
  int span = w - 2 * TRACK_INSET;
  speech_offset = bound(x - TRACK_INSET, 0, span);
  speech_rate = 50 + 5 * ((speech_offset * 20 + span / 2) / span);
}
static void save_speech_rate(void) {
  char value[8];
  snprintf(value, sizeof value, "%d", speech_rate);
  send_frame('>', value);
}
void linux_speech_rate_frame(const char *text) {
  int rate = atoi(text);
  if (rate >= 50 && rate <= 150 && speech_offset < 0) speech_rate = rate;
}
static void option_content(enum WinId id, int w) {
  const char *inputs[] = {"ABC", tr(T_cangjie), tr(T_show_keyboard)};
  int top = id == WIN_VOICE ? VOICE_OPTION_TOP : OPTION_TOP;
  if (id == WIN_VOICE) {
    char value[16];
    snprintf(value, sizeof value, "%d.%02d×", speech_rate / 100, speech_rate % 100);
    label(16, 12, tr(T_speech_rate), INK, 1, w - 80);
    label(w - 70, 12, value, DIM, 1, w - 10);
    int fill = speech_offset >= 0 ? speech_offset : (w - 2 * TRACK_INSET) * (speech_rate - 50) / 100;
    draw_track(w, RATE_Y, fill);
    label(16, 75, tr(T_voice_language), DIM, 1, w - 12);
  }
  for (unsigned i = 0; i < option_count(id); ++i) {
    int y = top + (int)i * OPTION_ROW;
    rounded(10, y, w - 20, OPTION_ROW - 4, 8, 0xeff1f4);
    const char *name = id == WIN_INPUT ? inputs[i] : id == WIN_VOICE && i == 0
                       ? tr(T_follow_system) : desktop_locale_name(i - (id == WIN_VOICE));
    label(22, y + 11, name, INK, 1, w - 50);
    if (i == selected_option(id))
      linux_icon(IC_CHECK, w - 41, y + 11, 19, ACCENT, 0);
  }
}
static void option_hit(enum WinId id, int x, int y, int w) {
  int top = id == WIN_VOICE ? VOICE_OPTION_TOP : OPTION_TOP;
  if (id == WIN_VOICE && inside(x, y, 12, RATE_Y - 22, w - 24, 44)) {
    drag_speech_to(x, w);
    return;
  }
  if (x < 10 || x >= w - 10 || y < top)
    return;
  unsigned index = (unsigned)(y - top) / OPTION_ROW;
  if (index >= option_count(id) ||
      (y - top) % OPTION_ROW >= OPTION_ROW - 4)
    return;
  window_close(id);
  if (id == WIN_LANGUAGE)
    desktop_set_language(index);
  else if (id == WIN_VOICE)
    desktop_set_voice(index ? index - 1 : UI_LANGUAGE_COUNT);
  else if (index == 2)
    mode = window_focus() == WIN_WIFI ? WIFI : TYPING;
  else if (index != (unsigned)desktop_cangjie()) {
    on_key(KEY_F2, true);
    on_key(KEY_F2, false);
  }
}
enum {
  BRIGHTNESS_INSET = TRACK_INSET, BRIGHTNESS_Y = 48,
  SCREEN_OFF_Y = 78, SCREEN_OFF_HEIGHT = 44
};
static void draw_brightness(int w) {
  label(16, 10, tr(T_brightness), INK, 1, w - 66);
  if (display_brightness < 0) {
    label(16, BRIGHTNESS_Y - 8, tr(T_brightness_unavailable), DIM, 1, w - 16);
    return;
  }
  char percent[12];
  snprintf(percent, sizeof percent, "%d%%", display_brightness);
  label(w - 56, 10, percent, DIM, 1, w - 12);
  int span = w - 2 * BRIGHTNESS_INSET;
  int fill = brightness_offset >= 0 ? brightness_offset : (span * (display_brightness - 1) + 49) / 99;
  draw_track(w, BRIGHTNESS_Y, fill);
}
static void drag_brightness_to(int x, int w) {
  int span = w - 2 * BRIGHTNESS_INSET;
  int offset = x - BRIGHTNESS_INSET;
  if (offset < 0) offset = 0;
  if (offset > span) offset = span;
  int percent = 1 + (offset * 99 + span / 2) / span;
  brightness_offset = offset;
  if (percent != display_brightness) {
    display_brightness = percent;
    pending_brightness = percent;
  }
}
/* 一輪輸入可能包含多筆移動，背光只需要最後一個目標值。 */
static void apply_pending_brightness(void) {
  if (pending_brightness < 0)
    return;
  if (!linux_set_brightness(pending_brightness)) {
    display_brightness = linux_brightness();
    brightness_offset = -1;
    desktop_invalidate();
  }
  pending_brightness = -1;
}
static void window_content(enum WinId id, int w, int h) {
  if(id==WIN_MONITOR){monitor_draw(w,h);return;}
  if(id==WIN_TERMINAL){terminal_draw(w,h);return;}
  if(id==WIN_BROWSER){browser_draw(w,h);return;}
  if(id==WIN_PLANS){plan_view_draw(w,h);return;}
  if (id == WIN_CONTENT) {
    app_view_draw(w, h);
    return;
  }
  if (id == WIN_WIFI) {
    int half = w / 2;
    label(15, 12, wifi_state, INK, 1, w - 15);
    char address[48] = "";
    ipv4(address, sizeof address);
    if (address[0])
      label(w - 160, 12, address, DIM, 1, w - 6);
    label(16, 49, tr(T_ssid), DIM, 1, half - 6);
    field(16, 71, half - 28, 35, ssid, !password_field);
    label(16, 122, tr(T_password), DIM, 1, half - 6);
    char mask[65];
    size_t n = strlen(pass);
    memset(mask, '*', n);
    mask[n] = 0;
    field(16, 145, half - 28, 35, mask, password_field);
    boxed(16, 205, 128, 36, tr(T_connect), true);
    label(16, 258, notice, INK, 1, half);
    label(half + 12, 48, tr(T_nearby), DIM, 1, w - 12);
    int base = netpage * 6;
    for (int i = 0; i < 6 && base + i < nnet; i++)
      boxed(half + 12, 71 + i * 34, half - 30, 30, networks[base + i], false);
    if (nnet > 6) {
      boxed(half + 12, 282, 65, 28, "<", false);
      boxed(half + 84, 282, 65, 28, ">", false);
    }
  } else if (id == WIN_SETTINGS || id == WIN_ABOUT) {
    shell_settings_draw(id, w);
  } else if (option_panel(id)) {
    option_content(id, w);
  } else if (id == WIN_ACCOUNT) {
    const char *account = desktop_account_label();
    label(16, 12, *account ? account : tr(T_signed_out), INK, 1, w - 12);
    label(16, 42, confirm_logout ? tr(T_remove_credentials) : model_name, DIM,
          1, w - 12);
    boxed(16, 90, w - 32, 42,
          *account
              ? (confirm_logout ? tr(T_confirm_signout) : tr(T_local_signout))
              : tr(T_signin),
          confirm_logout);
  } else if (id == WIN_USAGE) {
    const char *labels[] = {tr(T_thread_total), tr(T_agent_total),
                            tr(T_tool_total)};
    for (int i = 0; i < 3; i++) {
      char number[24] = "—";
      if (has_usage)
        snprintf(number, sizeof number, "%lu", usage[i]);
      label(16, 12 + i * 44, labels[i], DIM, 1, w - 100);
      label(w - 76, 12 + i * 44, number, INK, 1, w - 10);
    }
  } else if (id == WIN_APPS || id == WIN_CONSOLE) {
    const struct Window *p = window_get(id);
    linux_viewport(p->x + 2 - SIDE, p->y + 36 - 65, p->x + 2, p->y + 36, w, h);
    if (id == WIN_APPS)
      app_draw(w + SIDE, h + 65, "", "");
    else
      console_draw(w + SIDE, h + 65, "");
  } else if(id==WIN_VOLUME){
    int volume=linux_volume();
    if(volume<0){label(16,25,tr(T_audio_missing),DIM,1,w-12);return;}
    char percent[12];snprintf(percent,sizeof percent,"%d%%",volume);
    label(w-72,13,percent,INK,1,w-12);
    rounded(12,40,44,44,12,TINT);linux_icon(IC_VOLUME,20,48,27,INK,volume);
    int left=70,track=w-left-26,knob=left+track*volume/100;
    rounded(left,60,track,6,3,LINE);
    if(knob>left)rounded(left,60,knob-left,6,3,ACCENT);
    rounded(knob-8,55,16,16,8,ACCENT);
    label(16,103,tr(T_volume_hint),DIM,1,w-12);
  } else if(id==WIN_DISPLAY){
    draw_brightness(w);
    boxed(16, SCREEN_OFF_Y, w - 32, SCREEN_OFF_HEIGHT, tr(T_screen_off), false);
    label(16, 132, tr(linux_has_power_key() ? T_wake_key : T_wake_input), DIM, 1, w - 12);
  } else if (id == WIN_POWER) {
    label(16, 18, tr(T_power_level), DIM, 1, w - 12);
    label(178, 18, battery, INK, 2, w - 8);
    char a[72] = "";
    linux_battery_value("status", a, sizeof a);
    label(16, 68, tr(T_power_state), DIM, 1, w - 12);
    label(178, 68,
          tr(!strcmp(a, "Charging")       ? T_charging
             : !strcmp(a, "Discharging")  ? T_discharging
             : !strcmp(a, "Full")         ? T_battery_full
             : !strcmp(a, "Not charging") ? T_not_charging
                                          : T_unknown),
          INK, 1, w - 8);
  } else if (id == WIN_TIME) {
    time_t t = time(NULL);
    struct tm tm;
    char a[80] = "";
    if (localtime_r(&t, &tm))
      strftime(a, sizeof a, "%Y-%m-%d  %H:%M:%S", &tm);
    label(16, 20, a, INK, 2, w - 8);
    if (localtime_r(&t, &tm))
      strftime(a, sizeof a, "%Z  UTC%z", &tm);
    label(16, 76, a, DIM, 1, w - 8);
  }
}
static void window_hit(enum WinId id, int x, int y, int w, int h) {
  if(id==WIN_MONITOR){if(monitor_tap(x,y,w,h))mode=TYPING;return;}
  if(id==WIN_PLANS){if(plan_view_tap(x,y,w,h))mode=TYPING;return;}
  if(id==WIN_BROWSER){if(browser_tap(x,y,w,h))mode=TYPING;return;}
  if(id==WIN_TERMINAL){
    if(terminal_fd()<0) terminal_open();
    if(y>=h-39 && x>=w-78)terminal_scroll(x<w-43?5:-5);
    else if(y>=h-39 && x>=w-144 && x<w-78)terminal_interrupt();
    else mode=TYPING;
    return;
  }
  if (id == WIN_CONTENT) {
    app_view_tap(x, y, w, h);
    return;
  }
  int half = w / 2;
  if (id == WIN_WIFI) {
    if (inside(x, y, 16, 71, half - 28, 35)) {
      password_field = false;
      mode = WIFI;
    } else if (inside(x, y, 16, 145, half - 28, 35)) {
      password_field = true;
      mode = WIFI;
    } else if (inside(x, y, 16, 205, 128, 36))
      join_wifi();
    else if (x >= half + 12 && x < w - 16 && y >= 71 && y < 275) {
      int i = netpage * 6 + (y - 71) / 34;
      if (i < nnet && (y - 71) % 34 < 30) {
        if (strcmp(ssid, networks[i]))
          memset(pass, 0, sizeof pass);
        snprintf(ssid, sizeof ssid, "%s", networks[i]);
        password_field = true;
        mode = WIFI;
        notice[0] = 0;
      }
    } else if (inside(x, y, half + 12, 282, 65, 28) && netpage > 0)
      netpage--;
    else if (inside(x, y, half + 84, 282, 65, 28) && (netpage + 1) * 6 < nnet)
      netpage++;
  } else if(id==WIN_VOLUME){
    if(inside(x,y,12,40,44,44))linux_volume_mute();
    else if(inside(x,y,62,40,w-78,44)){
      int value=(x-70)*100/(w-96);
      linux_volume_set(value);
    }
    desktop_invalidate();
  } else if(id==WIN_DISPLAY){
    if (display_brightness >= 0 && inside(x, y, 12, BRIGHTNESS_Y - 22, w - 24, 44)) {
      drag_brightness_to(x, w);
    } else if (inside(x, y, 16, SCREEN_OFF_Y, w - 32, SCREEN_OFF_HEIGHT)) {
      window_close(WIN_DISPLAY);
      linux_set_screen(false);
    }
  } else if (id == WIN_SETTINGS) {
    shell_settings_tap(id, x, y, w);
  } else if (option_panel(id)) {
    option_hit(id, x, y, w);
  } else if (id == WIN_ACCOUNT && inside(x, y, 16, 90, w - 32, 42)) {
    if (!*desktop_account_label() || confirm_logout) {
      confirm_logout = false;
      on_key(KEY_F4, true);
      on_key(KEY_F4, false);
    } else
      confirm_logout = true;
  } else if (id == WIN_APPS) {
    int ah = h + 65;
    if (app_opened() && y + 65 >= ah - 150 && y + 65 < ah - 80)
      mode = TYPING;
    else
      app_click(x + SIDE, y + 65, w + SIDE, ah);
  } else if (id == WIN_CONSOLE) {
    if (x > w - 135 && y > h - 64)
      console_submit();
    else
      mode = TYPING;
  }
}
int linux_edit_target(void) {
  enum WinId id = window_focus();
  return id == WIN_APPS ? 1 : id == WIN_CONSOLE ? 2 : 0;
}
bool linux_window_motion(int x, int y, bool down, int w, int h) {
  (void)w;
  (void)h;
  if (speech_offset >= 0) {
    bool focused = window_focus() == WIN_VOICE;
    if (focused) {
      const struct Window *p = window_get(WIN_VOICE);
      drag_speech_to(x - p->x - 2, p->w - 4);
    }
    if (!down || !focused) {
      speech_offset = -1;
      save_speech_rate();
    }
    return true;
  }
  if (brightness_offset >= 0) {
    bool focused = window_focus() == WIN_DISPLAY;
    if (focused) {
      const struct Window *p = window_get(WIN_DISPLAY);
      drag_brightness_to(x - p->x - 2, p->w - 4);
    }
    if (!down || !focused) {
      apply_pending_brightness();
      brightness_offset = -1;
      display_brightness = linux_brightness();
    }
    return true;
  }
  return windows_move(x, y, down);
}
void linux_status_tap(int x, int w) { shell_bar_tap(x, w); }
void linux_surface_draw(int w, int h) {
  static bool first = true;
  windows_size(w, h);
  if (first) {
    first = false;
    first_wifi = access("/etc/agenticos/wifi-onboarded", F_OK) != 0 &&
                 access("/etc/agenticos/wifi-ready", F_OK) != 0;
    if (first_wifi)
      linux_wifi_open();
  }
  if (!desktop_simple()) shell_draw_dock(h);
  windows_draw(window_content);
  if (mode == CLOSED) {
    shell_draw_menu();
    return;
  }
  int top = h - 228, kw = (w - 20) / 10;
  if (mode == TYPING) {
    rect(0, top - 32, w, 32, PAPER);
    enum WinId focus=window_focus();
    if(focus==WIN_MONITOR)label(12,top-24,monitor_caption(),INK,1,w-16);
    else if(focus==WIN_TERMINAL || focus==WIN_BROWSER)label(12,top-24,window_title(focus),INK,1,w-16);
    else label(12, top - 24, desktop_editor(), INK, 1, w - 16);
  }
  if (mode == WIFI && *notice) {
    rect(0, top - 31, w, 31, PAPER);
    label(16, top - 24, notice, INK, 1, w - 12);
  }
  rect(0, top, w, h - top, NAV);
  for (int i = 0; i < 4; i++)
    for (int j = 0; row(i)[j]; j++) {
      char c = row(i)[j];
      if (shifted && c >= 'a' && c <= 'z')
        c -= 32;
      char txt[2] = {c, 0};
      boxed(10 + j * kw, top + 4 + i * 42, kw - 4, 37, txt, false);
    }
  const char *accept = mode != WIFI     ? tr(T_done)
                       : password_field ? tr(T_connect)
                                        : tr(T_next_step);
  const char *keys[] = {tr(T_shift), symbols ? "ABC" : "#+=", tr(T_space),
                        tr(T_backspace), accept};
  for (int j = 0; j < 5; j++)
    boxed(10 + j * (w - 20) / 5, top + 172, (w - 20) / 5 - 4, 45, keys[j],
          j == 4);
  shell_draw_menu();
}
bool linux_surface_tap(int x, int y, int w, int h) {
  windows_size(w, h);
  int top = h - 228, kw = (w - 20) / 10;
  if (shell_menu_tap(x, y))
    return true;
  if (mode != CLOSED && y >= top) {
    if (x < 10 || x >= w - 10)
      return true;
    if (y >= top + 172) {
      int k = (x - 10) * 5 / (w - 20);
      if (k == 0)
        shifted = !shifted;
      else if (k == 1)
        symbols = !symbols;
      else if (k == 2)
        character(' ');
      else if (k == 3)
        character('\b');
      else
        keyboard_accept();
      return true;
    }
    int r = (y - top - 4) / 42, col = (x - 10) / kw;
    if (y >= top + 4 && r >= 0 && r < 4 && col >= 0 &&
        (size_t)col < strlen(row(r))) {
      char c = row(r)[col];
      if (shifted && c >= 'a' && c <= 'z')
        c -= 32;
      character(c);
    }
    return true;
  }
  if (mode != CLOSED)
    mode = CLOSED;
  bool wifi_was_open = window_get(WIN_WIFI)->open;
  if (windows_press(x, y, window_hit)) {
    if (wifi_was_open && !window_get(WIN_WIFI)->open) {
      memset(pass, 0, sizeof pass);
      remember_setup();
      first_wifi = false;
    }
    return true;
  }
  if (desktop_simple() || desktop_mode_menu()) return false;
  if(shell_dock_tap(x,y,h))return true;
  if (inside(x, y, SIDE + 26 + 136, 12, 96, 32)) {
    window_open(WIN_APPS);
    app_catalog();
    return true;
  }
  if (inside(x, y, SIDE + 26 + 239, 12, 100, 32)) {
    window_open(WIN_CONSOLE);
    return true;
  }
  if (desktop_edit_hit(x, y)) {
    mode = TYPING;
    return true;
  }
  return false;
}
bool linux_surface_key(unsigned key, bool down) {
  if (window_focus() == WIN_VOICE && (key == KEY_LEFT || key == KEY_RIGHT)) {
    if (down) {
      speech_rate = bound(speech_rate + (key == KEY_RIGHT ? 5 : -5), 50, 150);
      save_speech_rate();
    }
    return true;
  }
  if (shell_menu_key(key, down))
    return true;
  if (key == KEY_F8 && down) {
    window_open(WIN_APPS);
    app_catalog();
    return true;
  }
  if (key == KEY_F9 && down) {
    window_open(WIN_CONSOLE);
    return true;
  }
  if(window_focus()==WIN_TERMINAL)return terminal_key(key,down);
  if(window_focus()==WIN_BROWSER)return browser_key(key,down);
  if(window_focus()==WIN_PLANS && plan_editor() && down && (key==KEY_ENTER || key==KEY_KP_ENTER)){plan_submit();done();return true;}
  if (app_view_key(key, down))
    return true;
  bool monitor_input=window_focus()==WIN_MONITOR && monitor_editing();
  if(window_focus()==WIN_MONITOR && !monitor_input)return true;
  if (mode != WIFI && !monitor_input)
    return false;
  if (key == KEY_LEFT_SHIFT || key == KEY_RIGHT_SHIFT) {
    hw_shift = down;
    return true;
  }
  if (!down)
    return true;
  if (key == KEY_ESCAPE) {
    mode = CLOSED;
    memset(pass, 0, sizeof pass);
    return true;
  }
  if (key == KEY_TAB) {
    if(monitor_input){if(!monitor_next())done();}else password_field = !password_field;
    return true;
  }
  if (key == KEY_ENTER || key == KEY_KP_ENTER) {
    keyboard_accept();
    return true;
  }
  static const char plain[] = "\0\0331234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;"
                              "'\x60\0\\zxcvbnm,./\0*\0 ";
  static const char upper[] =
      "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
  if (key < sizeof plain - 1)
    character((hw_shift ? upper : plain)[key]);
  return true;
}
static bool update_text(char *dest, size_t cap, const char *value) {
  if (!strcmp(dest, value))
    return false;
  snprintf(dest, cap, "%s", value);
  return true;
}
static uint64_t volume_feedback_until;
static int feedback_level;
void linux_volume_feedback(void) {
  feedback_level=linux_volume();
  volume_feedback_until=hal.millis()+1500;
  desktop_invalidate();
}
void linux_draw_volume_feedback(int width) {
  if(!volume_feedback_until)return;
  int x=width-278,y=10;
  rounded(x,y,202,42,14,0x465571);
  rounded(x+1,y+1,200,40,13,0x172235);
  linux_icon(IC_VOLUME,x+11,y+9,24,0xeef5ff,feedback_level);
  if(feedback_level<0){label(x+43,y+12,tr(T_audio_missing),0xeef5ff,1,x+197);return;}
  int length=feedback_level*97/100;
  rounded(x+44,y+18,97,6,3,0x4e6176);
  if(length>0)rounded(x+44,y+18,length,6,3,0x8de7dd);
  char value[12];snprintf(value,sizeof value,"%d%%",feedback_level);
  label(x+150,y+12,value,0xeef5ff,1,x+200);
}
void linux_status_poll(void) {
  apply_pending_brightness();
  terminal_poll(); browser_poll(); monitor_poll();
  webview_poll();
  static uint64_t next;
  uint64_t t = hal.millis();
  if(volume_feedback_until && t>=volume_feedback_until){
    volume_feedback_until=0;desktop_invalidate();
  }
  if (t < next)
    return;
  next = t + 1000;
  windows_refresh_loading(t);
  char raw[160] = "", data[96] = "", timebuf[32] = "", batbuf[24] = "";
  status_line(raw, sizeof raw);
  wifi_ready = !strncmp(raw, "online ", 7);
  wifi_joining = !strcmp(raw, "joining") || !strcmp(raw, "dhcp");
  FILE *signal_file = fopen("/run/agenticos-wifi/signal", "r");
  int db = 0;
  if (signal_file) {
    if (fscanf(signal_file, "%d", &db) == 1)
      signal_bars = db >= -60 ? 3 : db >= -75 ? 2 : 1;
    fclose(signal_file);
  }
  if (wifi_ready) {
    char name[33] = "";
    wifi_name(raw + 7, name);
    snprintf(data, sizeof data, "%s · %.60s", tr(T_connected), name);
  } else if (!strcmp(raw, "config_error"))
    snprintf(data, sizeof data, "%s", tr(T_wifi_apply_failed));
  else if (!strcmp(raw, "not_found"))
    snprintf(data, sizeof data, "%s", tr(T_wifi_join_failed));
  else if (!strcmp(raw, "no_lease"))
    snprintf(data, sizeof data, "%s", tr(T_wifi_no_lease));
  else if (!strcmp(raw, "wrong_key"))
    snprintf(data, sizeof data, "%s", tr(T_wifi_bad_key));
  else if (!strcmp(raw, "dhcp"))
    snprintf(data, sizeof data, "%s", tr(T_wifi_dhcp));
  else if (!strcmp(raw, "joining"))
    snprintf(data, sizeof data, "%s", tr(T_wifi_joining));
  else if (!strcmp(raw, "scanning"))
    snprintf(data, sizeof data, "%s", tr(T_wifi_scanning));
  else
    snprintf(data, sizeof data, "%s", tr(T_disconnected));
  time_t epoch = time(NULL);
  struct tm tm;
  if (localtime_r(&epoch, &tm))
    strftime(timebuf, sizeof timebuf, "%H:%M", &tm);
  char level[16];
  linux_battery_value("capacity", level, sizeof level);
  int value;
  if (sscanf(level, "%d", &value) == 1 && value >= 0 && value <= 100)
    snprintf(batbuf, sizeof batbuf, "%d%%", value);
  static int last_volume=-2;
  int volume=linux_volume();
  bool volume_changed=volume!=last_volume;last_volume=volume;
  bool change = update_text(wifi_state, sizeof wifi_state, data);
  change |= volume_changed;
  const struct Window *display = window_get(WIN_DISPLAY);
  if (display->open && !display->minimized && brightness_offset < 0) {
    int level = linux_brightness();
    change |= level != display_brightness;
    display_brightness = level;
  }
  change |= update_text(clock_value, sizeof clock_value, timebuf);
  change |= update_text(battery, sizeof battery, batbuf);
  if (window_get(WIN_WIFI)->open) {
    char nearby[64][33] = {{0}};
    int n = 0;
    FILE *f = fopen("/run/agenticos-wifi/networks", "r");
    if (f) {
      char entry[160];
      while (n < 64 && fgets(entry, sizeof entry, f)) {
        entry[strcspn(entry, "\r\n")] = 0;
        if (wifi_name(entry, nearby[n]))
          n++;
      }
      fclose(f);
    }
    if (n != nnet || memcmp(nearby, networks, sizeof nearby)) {
      memcpy(networks, nearby, sizeof nearby);
      nnet = n;
      if (netpage * 6 >= nnet)
        netpage = nnet ? (nnet - 1) / 6 : 0;
      change = true;
    }
  }
  if (submitted_at && (wifi_ready || wifi_joining ||
                       !strcmp(raw, "wrong_key") || t - submitted_at > 5000)) {
    submitted_at = 0;
    notice[0] = 0;
    change = true;
  }
  if (wifi_ready && first_wifi) {
    first_wifi = false;
    remember_setup();
    change = true;
  }
  if (change || window_focus() == WIN_TIME)
    desktop_invalidate();
}
void linux_status_draw(int w) {
  shell_draw_bar(w, clock_value,
                 wifi_ready     ? (int)signal_bars
                 : wifi_joining ? 0
                                : -1,
                 battery[0] ? atoi(battery) : -1,linux_volume());
}
