#define _POSIX_C_SOURCE 200809L
#include "../linux/webview/protocol.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static uint64_t monotonic_ms(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int transfer(int fd, void *data, size_t bytes, int output) {
  unsigned char *next = data;
  while (bytes) {
    struct pollfd event = {fd, output ? POLLOUT : POLLIN, 0};
    int ready = poll(&event, 1, 600000);
    if (ready < 0 && errno == EINTR)
      continue;
    if (ready <= 0)
      return 0;
    ssize_t len = output ? write(fd, next, bytes) : read(fd, next, bytes);
    if (len < 0 && errno == EINTR)
      continue;
    if (len <= 0)
      return 0;
    next += len;
    bytes -= (size_t)len;
  }
  return 1;
}

#include "webview_shader_capture.h"
#include "webview_shader_scene.h"

static int send_packet(int fd, unsigned type, unsigned x, unsigned y,
                       const char *body) {
  struct WebPacket p = {type, x, y, body ? (unsigned)strlen(body) : 0};
  return transfer(fd, &p, sizeof p, 1) &&
         (!p.bytes || transfer(fd, (void *)body, p.bytes, 1));
}

static int negotiate(int fd, uint64_t start, int clipboard, int motion, int cycle) {
  struct WebPacket p;
  if (!transfer(fd, &p, sizeof p, 0) || p.type != WEB_READY || p.bytes)
    return 0;
  if (clipboard && !(p.x & WEB_KEY_CONTROL_SUPPORT)) return 0;
  if (motion && !(p.x & WEB_REDUCED_MOTION_SUPPORT)) {
    fputs("WebKit 未提供動態效果能力。\n",stderr);
    return 0;
  }
  printf("WebKit 已就緒，耗時 %llu ms\n", (unsigned long long)(monotonic_ms() - start));
  unsigned features = p.x & (WEB_RLE_SUPPORT | WEB_DIRECT_LOAD);
  if (cycle) {
    if (!(p.x & WEB_RLE_SUPPORT) || !(p.x & WEB_RAW_DELTA_SUPPORT)) return 0;
    features |= WEB_RAW_DELTA_SUPPORT;
  }
  return !features || send_packet(fd, WEB_FEATURES, features, 0, NULL);
}

enum Scene { SIMPLE, CLIPBOARD, SYSTEM_THEME, MOTION, MOTION_NORMAL, GRAPHICS,
             TRAIN_CARD, TRAIN_CONTROLS, TRAIN_SURFACE, TRAIN_CHOICES };
/* --graphics tests/webview_graphics/controls.html tests/webview_graphics/controls.js 啟動器 [參數...] */
enum { FIXTURE_BYTES = 256 * 1024 };
static char graphics_page[FIXTURE_BYTES + 1], graphics_script[FIXTURE_BYTES + 1];

static int read_document(const char *path, char *document, size_t limit) {
  FILE *file = fopen(path, "rb");
  if (!file) {
    perror(path);
    return 0;
  }
  size_t bytes = fread(document, 1, limit, file);
  int ok = bytes && !memchr(document, 0, bytes) && fgetc(file) == EOF && !ferror(file);
  document[bytes] = 0;
  fclose(file);
  if (!ok)
    fprintf(stderr, "無法讀取測試文件 %s，須提供 1 至 %u 位元組的文字。\n", path, (unsigned)limit);
  return ok;
}

/* 實際 WebKit Canvas 從高色差切換至單點更新、剛好減半的色段與純色。
 * 只協商完整色段及連續原始差分，避免依賴其他差分格式的選擇順序。 */
static int verify_frame_cycle(int fd) {
  enum { W = 800, H = 480, N = W * H };
  static uint32_t pixels[N], body[N];
  const char *html = "<!doctype html><style>body{margin:0}canvas{display:block}</style>"
      "<canvas width=800 height=480></canvas><script src='/app.js'></script>";
  const char *script =
      "const c=document.querySelector('canvas'),ctx=c.getContext('2d'),n=c.width*c.height;"
      "let step=0;function paint(){const im=ctx.createImageData(c.width,c.height),p=im.data;"
      "for(let i=0;i<n;i++){const j=step===3?Math.min(i,n/4-1):step===5?0:i;"
      "p[i*4]=32+(step===2?1:step);p[i*4+1]=j>>8&255;"
      "p[i*4+2]=(j&255)^(step===2&&i===n/2?1:0);p[i*4+3]=255;}"
      "ctx.putImageData(im,0,0);}c.onclick=()=>{step++;paint()};paint();";
  if (!send_packet(fd, WEB_SCRIPT, 0, 0, script) || !send_packet(fd, WEB_LOAD, W, H, html))
    return 0;
  int have_base = 0;
  unsigned step = 0;
  for (unsigned frame = 0; frame < 64; ++frame) {
    struct WebPacket p;
    if (!transfer(fd, &p, sizeof p, 0) || !web_valid_frame(&p) ||
        p.x != W || p.y != H || p.bytes > sizeof body ||
        !transfer(fd, body, p.bytes, 0)) return 0;
    unsigned flags = p.type & ~(WEB_FRAME | WEB_FRAME_DMA);
    if (flags == WEB_RAW_DELTA_FLAG) {
      unsigned length = p.bytes / 4 - 1;
      if (!have_base || body[0] > N - length) return 0;
      memcpy(pixels + body[0], body + 1, length * 4);
    } else if (flags == WEB_RLE_FLAG) {
      if (!web_unpack_runs(pixels, N, body, p.bytes / 4)) return 0;
      have_base = 0;
    } else {
      if (flags || p.bytes != sizeof pixels) return 0;
      memcpy(pixels, body, sizeof pixels);
      have_base = 1;
    }
    if (!send_packet(fd, WEB_ACK, 0, 0, NULL)) return 0;
    /* 頁面載入和點擊之間可能收到尚未更新的合成畫格。 */
    unsigned red = 32 + (step == 2 ? 1 : step);
    if (((pixels[0] >> 16) & 255) != red ||
        (step == 2 && !(pixels[N / 2] & 1))) continue;
    for (unsigned i = 0; i < N; ++i) {
      unsigned j = step == 5 ? 0 : step == 3 && i >= N / 4 ? N / 4 - 1 : i;
      unsigned expected = (red << 16) | ((j & 65535) ^ (step == 2 && i == N / 2));
      if ((pixels[i] & 0xffffff) != expected) {
        fprintf(stderr, "階段 %u 像素 %u 預期 %06x，收到 %08x。\n", step, i, expected, pixels[i]);
        return 0;
      }
    }
    printf("畫格 %u 逐像素核對通過，格式 %u，%u 位元組。\n", step, flags, p.bytes);
    const unsigned sizes[] = {N * 4, N * 4, 8, N * 2, N * 4, 8};
    unsigned format = step == 2 ? WEB_RAW_DELTA_FLAG : step == 3 || step == 5 ? WEB_RLE_FLAG : 0;
    if (flags != format || p.bytes != sizes[step]) return 0;
    if (++step == sizeof sizes / sizeof sizes[0]) return 1;
    if (!send_packet(fd, WEB_TAP, W / 2, H / 2, NULL)) return 0;
  }
  return 0;
}

static int verify(int fd, enum Scene scene, uint64_t start, int wide) {
  struct WebPacket p;
  uint64_t tap_at = 0;
  int clicked = 0;
  int train = scene == TRAIN_CARD || scene == TRAIN_CONTROLS;
  int theme = scene == SYSTEM_THEME;
  int motion = scene == MOTION || scene == MOTION_NORMAL;
  int initial_reduce = scene == MOTION;
  unsigned width = train ? 480 : 320, height = train ? 280 : 200;
  if (wide) {
    width = 800;
    height = 480;
  }
  unsigned sample_x = train ? 72 : width / 2, sample_y = train ? 184 : height / 2;
  unsigned tap_x = sample_x, tap_y = sample_y;
  const char *tap_script = "const b=document.querySelector('button');"
      "b.onclick=()=>{b.style.background='#174ca2'};b.style.background='#339966'";
  const char *theme_script =
      "const b=document.querySelector('button'),p=document.querySelector('progress');"
      "const s=getComputedStyle(p),button=getComputedStyle(b);"
      "const card=document.querySelector('article'),d=card.querySelector('details'),summary=d.firstElementChild;"
      "const box=card.getBoundingClientRect(),r=summary.getBoundingClientRect();"
      "const inset=box.right-r.right;summary.click();const expanded=d.open;summary.click();"
      "const cardOK=getComputedStyle(card).borderRadius==='8px'&&inset>=12&&inset<=14&&expanded&&!d.open;"
      /* 以主題色票做獨立比對，避免改版時殘留舊的色彩常數。 */
      "const accent=getComputedStyle(document.documentElement).getPropertyValue('--aos-accent').trim();"
      "const swatch=document.createElement('span');swatch.style.color=accent;document.body.append(swatch);"
      "const expected=getComputedStyle(swatch).color;swatch.remove();"
      "const ok=CSS.supports('color',accent)&&cardOK&&s.animationName==='aos-wait'&&s.width==='20px'&&"
      "button.borderRadius==='8px'&&button.backgroundColor===expected;"
      "p.hidden=true;const hidden=s.display==='none'&&s.animationName==='none'&&!p.getClientRects().length&&"
      "getComputedStyle(card.querySelector('footer')).display==='none';"
      "p.hidden=false;const resumed=s.animationName==='aos-wait'&&p.getClientRects().length;"
      "p.value=.5;const complete=getComputedStyle(p).animationName!=='aos-wait';"
      "b.onclick=()=>{b.style.background='#174ca2'};"
      "b.style.background=ok&&hidden&&resumed&&complete?'#339966':'#ff0000';";
  const char *theme_page = "<!doctype html><meta charset=utf-8><style>"
      "body{margin:0}button{width:100vw;height:100vh}progress{position:absolute}"
      "</style><progress aria-label='載入中'></progress><button class=aos-primary></button>"
      "<article class=aos-card><h2>網路</h2><details><summary>詳細內容</summary>IPv6</details><footer hidden>操作</footer></article>"
      "<script src='/app.js'></script>";
  const char *page = theme ? theme_page :
      "<!doctype html><meta charset=utf-8><style>html,body,button{width:100%;height:"
      "100%;padding:0;margin:0;border:0}button{background:#676767}"
      "</style><button></button><script src='/app.js'></script>";
  const char *script = theme ? theme_script : tap_script;
  if (scene == SIMPLE) {
    /* 在跨越舊傳輸上限的測試腳本末端執行指令，可從畫素與點擊結果偵測截斷。 */
    const size_t prefix = FIXTURE_BYTES - strlen(tap_script);
    memset(graphics_script, ' ', prefix);
    memcpy(graphics_script + prefix, tap_script, strlen(tap_script) + 1);
    script = graphics_script;
  }
  unsigned ready_color = 0x339966, clicked_color = 0x174ca2;
  int clipboard = scene == CLIPBOARD;
  char training_page[sizeof shader_style + sizeof shader_controls + sizeof shader_card];
  char training_script[sizeof shader_paint + sizeof shader_script];
  if (clipboard) {
    page = "<!doctype html><meta charset=utf-8><style>html,body{height:100%;margin:0}</style>"
           "<body style='background:#339966'>"
           "<input id='source' value='繁體中文'><input id='target'><script src='/app.js'></script>";
    script = "const src=document.querySelector('#source'),dst=document.querySelector('#target');"
             "src.focus();src.select();"
             "src.addEventListener('keydown',e=>{if(e.ctrlKey&&e.key==='c')"
             "setTimeout(()=>{dst.focus();document.body.style.background='#6699ff'},150)});"
             "dst.addEventListener('input',()=>{document.body.style.background="
             "dst.value==='繁體中文'?'#174ca2':'#ff0000'});";
  } else if (motion) {
    page = "<!doctype html><meta charset=utf-8><style>"
           "body{margin:0;min-height:100vh;--motion:normal}"
           "@media(prefers-reduced-motion:reduce){body{--motion:reduced}}"
           "progress{display:none}"
           "</style><progress aria-label='載入中'></progress><script src='/app.js'></script>";
    script = "const body=document.body,progress=document.querySelector('progress');"
             "const preference=matchMedia('(prefers-reduced-motion: reduce)');"
             "const initial=preference.matches;let changes=0;"
             "function publish(){const reduced=preference.matches;"
             "const spinner=getComputedStyle(progress);"
             "const css=getComputedStyle(body).getPropertyValue('--motion').trim();"
             "const valid=css===(reduced?'reduced':'normal')&&"
             "spinner.animationName===(reduced?'none':'aos-wait')&&"
             "(reduced||parseFloat(spinner.animationDuration)===0.96)&&"
             "reduced===(changes===1?!initial:initial)&&changes<=2;"
             "const color=changes===2?'#6c3483':reduced?'#136946':'#15419c';"
             "body.style.backgroundColor=valid?color:'#ff0000';}"
             "preference.addEventListener('change',()=>{changes++;publish()});publish();";
    ready_color = initial_reduce ? 0x136946 : 0x15419c;
    clicked_color = 0x6c3483;
    if (!send_packet(fd, WEB_REDUCED_MOTION, (unsigned)initial_reduce, 0, NULL)) return 0;
  } else if (scene == GRAPHICS) {
    page = graphics_page;
    script = graphics_script;
    ready_color = 0xae00ff;
  } else if (train) {
    int controls = scene == TRAIN_CONTROLS;
    snprintf(training_page, sizeof training_page, "%s%s%s", shader_style,
             controls ? shader_controls : "", shader_card);
    snprintf(training_script, sizeof training_script, "%s%s", controls ? shader_paint : "", shader_script);
    page = training_page;
    script = training_script;
    ready_color = controls ? 0x657e3a : 0x21736a;
    clicked_color = controls ? 0x895d3b : 0x6536c1;
  } else if (scene == TRAIN_CHOICES) {
    sample_x = 1;
    sample_y = 1;
    tap_x = 40;
    tap_y = 70;
    page = shader_choices;
    script = shader_choices_script;
    ready_color = 0x598462;
    clicked_color = 0x95643e;
  } else if (scene == TRAIN_SURFACE) {
    page = shader_surface;
    script = shader_surface_script;
    ready_color = 0x339966;
    clicked_color = 0x174ca2;
  }
  if (!send_packet(fd, WEB_LANG, 0, 0, "zh-TW") ||
      !send_packet(fd, WEB_SCRIPT, 0, 0, script) ||
      !send_packet(fd, WEB_LOAD, width, height, page))
    return 0;
  while (transfer(fd, &p, sizeof p, 0)) {
    if (!web_valid_frame(&p))
      return 0;
    uint32_t *pixels = malloc(p.x * p.y * 4), *runs = NULL;
    if (!pixels)
      return 0;
    int ok;
    if (p.type & WEB_RLE_FLAG) {
      runs = malloc(p.bytes);
      ok = runs && transfer(fd, runs, p.bytes, 0) &&
           web_unpack_runs(pixels, p.x * p.y, runs, p.bytes / 4);
      free(runs);
    } else
      ok = transfer(fd, pixels, p.bytes, 0);
    int expected_size = p.x == width && p.y == height;
    unsigned color = ok && expected_size ? pixels[sample_y * width + sample_x] & 0xffffff : 0;
    if (scene == GRAPHICS && (color & 0xffff00) == 0xae0000) {
      unsigned blend = pixels[4 * width + 4] & 0xffffff;
      printf("繪圖能力=%02x CSS混色=%06x WebGL1指紋=%06x WebGL2指紋=%06x\n",
             color & 255, blend, pixels[4 * width + 24] & 0xffffff,
             pixels[4 * width + 44] & 0xffffff);
      if (color != ready_color) {
        fprintf(stderr, "繪圖功能不完整，缺少的能力位元=%02x。\n", (color ^ ready_color) & 255);
        ok = 0;
      }
      if (blend != 0xff00ff) {
        fprintf(stderr, "CSS 實際混色應為 ff00ff，收到 %06x。\n", blend);
        ok = 0;
      }
    }
    free(pixels);
    if (!ok || !send_packet(fd, WEB_ACK, 0, 0, NULL))
      return 0;
    /* 調整視窗後可能還有上一個尺寸的在途畫格。回覆 ACK，再等目標尺寸。 */
    if (!expected_size)
      continue;
    if (motion) {
      if (color == 0xff0000) {
        fputs("動態效果偏好、媒體查詢或等待環動畫狀態不一致。\n",stderr);
        return 0;
      }
      if (clicked == 0 && color == ready_color) {
        clicked = 1;
        if (!send_packet(fd, WEB_REDUCED_MOTION, (unsigned)!initial_reduce, 0, NULL)) return 0;
      } else if (clicked == 1 && color == (initial_reduce ? 0x15419c : 0x136946)) {
        clicked = 2;
        if (!send_packet(fd, WEB_REDUCED_MOTION, (unsigned)initial_reduce, 0, NULL)) return 0;
      } else if (clicked == 2 && color == clicked_color) {
        printf("WebKit 以減少動態效果%s啟動，靜止頁面連續兩次切換與等待環動畫狀態通過。\n",
               initial_reduce ? "開啟" : "關閉");
        return 1;
      }
      continue;
    }
    if (theme && color == 0xff0000) {
      fprintf(stderr, "WebView 系統樣式未套用到控制項或等待動畫。\n");
      return 0;
    }
    uint64_t frame_at = monotonic_ms();
    printf("%s 取樣像素 #%06x，畫格 %u 位元組，耗時 %llu ms\n",
           (p.type & ~WEB_RLE_FLAG) == WEB_FRAME_DMA ? "DMA-BUF" : "SHM", color,
           p.bytes, (unsigned long long)(frame_at - start));
    if (!clicked && color == ready_color) {
      clicked = 1;
      tap_at = monotonic_ms();
      printf("可操作首幀 %llu ms\n", (unsigned long long)(frame_at - start));
      if (clipboard) {
        if (!send_packet(fd,WEB_KEY_DOWN,54|WEB_KEY_CONTROL,'c',NULL) ||
            !send_packet(fd,WEB_KEY_UP,54|WEB_KEY_CONTROL,'c',NULL)) return 0;
      } else if (!send_packet(fd, WEB_TAP, tap_x, tap_y, NULL))
        return 0;
    } else if (clipboard && clicked == 1 && color == 0x6699ff) {
      clicked = 2;
      if (!send_packet(fd,WEB_KEY_DOWN,55|WEB_KEY_CONTROL,'v',NULL) ||
          !send_packet(fd,WEB_KEY_UP,55|WEB_KEY_CONTROL,'v',NULL)) return 0;
    } else if (clipboard && color == 0xff0000) {
      return 0;
    } else if (clicked && color == clicked_color) {
      printf("%s %llu ms\n", clipboard ? "WebView 複製貼上驗證通過" : "單次點擊到畫面更新",
             (unsigned long long)(frame_at - tap_at));
      return 1;
    }
  }
  return 0;
}

int main(int argc, char **argv) {
  int sockets[2];
  const char *output = NULL;
  int cycle = argc > 2 && !strcmp(argv[1], "--frame-cycle");
  if (cycle) { argc--; argv++; }
  int clipboard = argc > 2 && !strcmp(argv[1],"--clipboard");
  if (clipboard) { argc--; argv++; }
  int motion = argc > 2 && !strcmp(argv[1],"--motion");
  int motion_normal = argc > 2 && !strcmp(argv[1],"--motion-normal");
  if (motion || motion_normal) { argc--; argv++; }
  int graphics = argc > 1 && !strcmp(argv[1], "--graphics");
  if (graphics) {
    if (argc < 5 || !read_document(argv[2], graphics_page, FIXTURE_BYTES) || !read_document(argv[3], graphics_script, FIXTURE_BYTES))
      return 2;
    argc -= 3;
    argv += 3;
  }
  int desktop_theme = argc > 2 && !strcmp(argv[1], "--theme-wide");
  int theme = desktop_theme || (argc > 2 && !strcmp(argv[1], "--theme"));
  if (theme) { argc--; argv++; }
  int wide = argc > 3 && !strcmp(argv[1], "--train-cache-wide");
  if (argc > 3 && (wide || !strcmp(argv[1], "--train-cache"))) {
    output = argv[2]; argc -= 2; argv += 2;
    if (socketpair(AF_UNIX,SOCK_STREAM,0,cache_channel)) return 2;
  }
  setbuf(stdout, NULL);
  signal(SIGPIPE, SIG_IGN);
  if (argc < 2 || socketpair(AF_UNIX, SOCK_STREAM, 0, sockets))
    return 2;
  pid_t child = fork();
  if (child < 0)
    return 2;
  if (!child) {
    if (output) {
      close(cache_channel[0]);
      if (dup2(cache_channel[1],8) < 0) _exit(126);
      if (cache_channel[1] != 8) close(cache_channel[1]);
    }
    close(sockets[0]);
    if (dup2(sockets[1], STDIN_FILENO) < 0 ||
        dup2(sockets[1], STDOUT_FILENO) < 0)
      _exit(126);
    close(sockets[1]);
    execvp(argv[1], argv + 1);
    _exit(127);
  }
  close(sockets[1]);
  if (output) close(cache_channel[1]);
  uint64_t start = monotonic_ms();
  enum Scene first = output ? TRAIN_CARD : graphics ? GRAPHICS : theme ? SYSTEM_THEME
                           : motion ? MOTION : motion_normal ? MOTION_NORMAL : clipboard ? CLIPBOARD : SIMPLE;
  int ok = negotiate(sockets[0],start,clipboard,motion || motion_normal,cycle) &&
           (cycle ? verify_frame_cycle(sockets[0]) : verify(sockets[0],first,start,desktop_theme));
  if (output) {
    /* 同一個 Mesa 寫入快取依序累積各場景；已存在的卡片著色器會直接命中。 */
    if (ok) ok = verify(sockets[0], TRAIN_CONTROLS, monotonic_ms(), 0);
    if (ok) ok = verify(sockets[0], TRAIN_SURFACE, monotonic_ms(), 0);
    if (ok) ok = verify(sockets[0], TRAIN_CHOICES, monotonic_ms(), 0);
    /* 跨到桌面寬度後，文字、控制項與圖層可能產生不同的軟體光柵程式。 */
    if (wide && ok) {
      ok = verify(sockets[0], TRAIN_CONTROLS, monotonic_ms(), 1) &&
           verify(sockets[0], TRAIN_CHOICES, monotonic_ms(), 1);
    }
    if (ok) ok = capture_cache(cache_channel[0], output);
    close(cache_channel[0]);
  }
  close(sockets[0]);
  kill(child, SIGTERM);
  while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {
  }
  return ok ? 0 : 1;
}
