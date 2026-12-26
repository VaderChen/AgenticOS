#include "DesktopBridge.h"
#include "DesktopPixels.h"
#include "../../kernel/system.h"
#include "../../linux/ui/input-text.h"
#include "DesktopSnapshot.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#undef AGENTICOS_PLATFORM_NAME
#define AGENTICOS_PLATFORM_NAME "Apple userspace"
// 用同一份桌面實作取得游標座標、編輯器與定格繪圖。硬體操作由下方 HAL 接手。
// 只有桌面執行緒會記錄和消耗待比對的列。合併重疊或相鄰的區間。
static uint8_t pending_rows[AOS_DESKTOP_HEIGHT];
static bool pending_pixels;
static void damage_rows(unsigned start, unsigned count) {
    if (start >= AOS_DESKTOP_HEIGHT || !count) return;
    if (count > AOS_DESKTOP_HEIGHT - start) count = AOS_DESKTOP_HEIGHT - start;
    memset(pending_rows + start, 1, count);
    pending_pixels = true;
}
#define DESKTOP_DAMAGE_ROWS damage_rows
#include "../../kernel/desktop.c"
#undef DESKTOP_DAMAGE_ROWS

enum { PIXELS = AOS_DESKTOP_WIDTH * AOS_DESKTOP_HEIGHT, QUEUE_SIZE = 128 };
enum EventKind { POINTER, KEY, TEXT, SCROLL, MESSAGE };
struct Event { enum EventKind kind; int first, second; bool down; char *text; };
struct Message { char type; char *text; };
static pthread_mutex_t host_lock = PTHREAD_MUTEX_INITIALIZER;
static struct Event inputs[QUEUE_SIZE];
static struct Message outputs[QUEUE_SIZE];
static unsigned input_start, input_count, output_start, output_count;
static uint32_t panel_pixels[PIXELS], snapshot[PIXELS];
static uint64_t revision, row_versions[AOS_DESKTOP_HEIGHT];
static void (*wake_reader)(void);
static bool wake_pending;
static uint64_t acknowledged;

void aos_desktop_observe(void (*wake)(void)) {
    pthread_mutex_lock(&host_lock);
    wake_reader = wake;
    wake_pending = false;
    pthread_mutex_unlock(&host_lock);
}

bool aos_desktop_has_messages(void) {
    pthread_mutex_lock(&host_lock);
    bool pending = output_count != 0;
    pthread_mutex_unlock(&host_lock);
    return pending;
}

uint64_t aos_desktop_revision(void) {
    pthread_mutex_lock(&host_lock);
    uint64_t latest = revision;
    pthread_mutex_unlock(&host_lock);
    return latest;
}

void aos_desktop_acknowledge(uint64_t displayed) {
    pthread_mutex_lock(&host_lock);
    acknowledged = displayed;
    wake_pending = false;
    pthread_mutex_unlock(&host_lock);
}

// 主執行緒忙碌時至多排入一次通知。未讀訊息及尚無可用槽的畫格在下一輪重試。
static void notify_reader(void) {
    void (*wake)(void) = NULL;
    pthread_mutex_lock(&host_lock);
    if (wake_reader && !wake_pending && (output_count || revision != acknowledged)) {
        wake = wake_reader;
        wake_pending = true;
    }
    pthread_mutex_unlock(&host_lock);
    if (wake) wake();
}

static uint64_t allocated_pages;
static int volume_fd = -1;
static BlockDevice volume_device;

static bool host_enqueue(struct Event event) {
    pthread_mutex_lock(&host_lock);
    bool accepted = volume_fd >= 0 && input_count < QUEUE_SIZE;
    if (accepted) {
        inputs[(input_start + input_count) % QUEUE_SIZE] = event;
        input_count++;
    }
    pthread_mutex_unlock(&host_lock);
    if (!accepted) free(event.text);
    return accepted;
}

static bool host_enqueue_text(struct Event event, const char *text) {
    if (!text || strnlen(text, AOS_FRAME_LIMIT + 1) > AOS_FRAME_LIMIT) return false;
    event.text = strdup(text);
    return event.text && host_enqueue(event);
}

bool aos_desktop_pointer(int x, int y, bool down) {
    x = x < 0 ? 0 : (x < AOS_DESKTOP_WIDTH ? x : AOS_DESKTOP_WIDTH - 1);
    y = y < 0 ? 0 : (y < AOS_DESKTOP_HEIGHT ? y : AOS_DESKTOP_HEIGHT - 1);
    return host_enqueue((struct Event){.kind = POINTER, .first = x, .second = y, .down = down});
}

bool aos_desktop_key(unsigned key) {
    return key <= 126 && host_enqueue((struct Event){.kind = KEY, .first = (int)key});
}

uint8_t aos_desktop_key_character(unsigned key, bool shift) {
    return (uint8_t)text_key(key, shift);
}

bool aos_desktop_text(const char *text) {
    return host_enqueue_text((struct Event){.kind = TEXT}, text);
}

bool aos_desktop_scroll(int lines) {
    if (lines < -32) lines = -32;
    if (lines > 32) lines = 32;
    return host_enqueue((struct Event){.kind = SCROLL, .first = lines});
}

bool aos_desktop_message(char type, const char *text) {
    return host_enqueue_text((struct Event){.kind = MESSAGE, .first = type}, text);
}

static void host_events(void) {
    struct Event batch[QUEUE_SIZE];
    pthread_mutex_lock(&host_lock);
    unsigned count = input_count;
    for (unsigned i = 0; i < count; i++) batch[i] = inputs[(input_start + i) % QUEUE_SIZE];
    input_start = (input_start + count) % QUEUE_SIZE;
    input_count = 0;
    pthread_mutex_unlock(&host_lock);
    for (unsigned i = 0; i < count; i++) {
        const struct Event event = batch[i];
        switch (event.kind) {
        case POINTER: on_mouse(event.first - mx, event.second - my, event.down); break;
        case KEY: on_key((unsigned)event.first, true); on_key((unsigned)event.first, false); break;
        case TEXT: if (!busy) on_frame('V', event.text); break;
        case SCROLL: {
            if (console) {
                console_scroll(event.first * 20);
                break;
            }
            unsigned key = event.first < 0 ? KEY_UP : KEY_DOWN;
            for (int n = abs(event.first); n > 0; n--) { on_key(key, true); on_key(key, false); }
            break;
        }
        case MESSAGE: on_frame((char)event.first, event.text); break;
        }
        free(event.text);
    }
}

void serial_poll(void) { /* 訊息以同一執行緒中的完整 frame 交付。 */ }

void send_frame(char type, const char *text) {
    switch (type) {
    case '^': case 'c': case 'Q': case 'N': case 'O': case 'L': case 'A': case 'X':
    case '?': case 'V': case 'G': case 'J': case 'r': case '@': case '\a': break;
    default: return;
    }
    char *copy = strndup(text, AOS_FRAME_LIMIT);
    if (!copy) return;
    pthread_mutex_lock(&host_lock);
    if (output_count < QUEUE_SIZE) {
        outputs[(output_start + output_count) % QUEUE_SIZE] = (struct Message){type, copy};
        output_count++;
        copy = NULL;
    }
    pthread_mutex_unlock(&host_lock);
    free(copy);
}

int aos_desktop_receive(char *payload, size_t capacity) {
    if (!payload || !capacity) return 0;
    pthread_mutex_lock(&host_lock);
    if (!output_count) {
        pthread_mutex_unlock(&host_lock);
        return 0;
    }
    struct Message message = outputs[output_start];
    output_start = (output_start + 1) % QUEUE_SIZE;
    output_count--;
    pthread_mutex_unlock(&host_lock);
    strlcpy(payload, message.text, capacity);
    free(message.text);
    return (unsigned char)message.type;
}

static size_t publish_desktop_snapshot(void) {
    // 桌面執行緒是唯一寫入者。先在鎖外比較，讓畫面讀取及輸入佇列不必等候。
    if (!pending_pixels) return 0;
    pending_pixels = false;
    const size_t stride = AOS_DESKTOP_WIDTH * sizeof(*panel_pixels);
    size_t changes = 0;
    for (size_t y = 0; y < AOS_DESKTOP_HEIGHT;) {
        if (!pending_rows[y]) { ++y; continue; }
        size_t first = y++;
        while (y < AOS_DESKTOP_HEIGHT && pending_rows[y]) ++y;
        changes += aos_snapshot_scan((const uint8_t *)panel_pixels + first * stride,
                                     (const uint8_t *)snapshot + first * stride,
                                     stride, y - first, pending_rows + first);
    }
    if (changes) {
        pthread_mutex_lock(&host_lock);
        uint64_t previous = revision++;
        for (size_t y = 0; y < AOS_DESKTOP_HEIGHT; ++y)
            if (pending_rows[y]) row_versions[y] = revision;
        memset(pending_rows, 0, sizeof pending_rows);
        size_t top, bottom;
        size_t copied = aos_snapshot_copy((uint8_t *)snapshot, (const uint8_t *)panel_pixels, stride,
                          AOS_DESKTOP_HEIGHT, row_versions, previous, revision, &top, &bottom);
        pthread_mutex_unlock(&host_lock);
        return copied;
    }
    return 0;
}

static void host_idle(void) {
    publish_desktop_snapshot();
    notify_reader();
    const struct timespec pause = {.tv_nsec = 16666667};
    nanosleep(&pause, NULL);
}

uint64_t aos_desktop_sync_pixels(uint32_t *destination, uint64_t after, size_t *top, size_t *bottom) {
    return aos_desktop_sync_frame(destination, after, after, top, bottom);
}

uint64_t aos_desktop_sync_frame(uint32_t *destination, uint64_t stored, uint64_t displayed,
                                size_t *top, size_t *bottom) {
    pthread_mutex_lock(&host_lock);
    uint64_t latest = revision;
    *top = AOS_DESKTOP_HEIGHT;
    *bottom = 0;
    if (displayed != latest) {
        aos_snapshot_copy((uint8_t *)destination, (const uint8_t *)snapshot,
                          AOS_DESKTOP_WIDTH * sizeof(*snapshot), AOS_DESKTOP_HEIGHT,
                          row_versions, stored, latest, top, bottom);
        if (!displayed || displayed > latest) {
            *top = 0;
            *bottom = AOS_DESKTOP_HEIGHT;
        } else if (stored != displayed) {
            // 槽位可能落後數幀，或先前建立影像失敗而超前。僅重繪螢幕尚未顯示的列。
            size_t first = 0, end = AOS_DESKTOP_HEIGHT;
            while (first < end && row_versions[first] <= displayed) ++first;
            while (end > first && row_versions[end-1] <= displayed) --end;
            *top = first;
            *bottom = end;
        }
    }
    pthread_mutex_unlock(&host_lock);
    return latest;
}

uint64_t aos_desktop_pixels(uint32_t *destination, uint64_t after) {
    pthread_mutex_lock(&host_lock);
    uint64_t latest = revision;
    if (latest != after) memcpy(destination, snapshot, sizeof snapshot);
    pthread_mutex_unlock(&host_lock);
    return latest;
}

bool aos_desktop_copy_rgb(void *destination, size_t capacity) {
    if (!destination || capacity < PIXELS * 3) return false;
    pthread_mutex_lock(&host_lock);
    bool available = revision != 0;
    if (available) aos_pack_rgb(destination, (const uint8_t *)snapshot, PIXELS);
    pthread_mutex_unlock(&host_lock);
    return available;
}

static uint64_t host_millis(void) {
    struct timespec time = {0};
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * 1000 + (uint64_t)time.tv_nsec / 1000000;
}

static void host_init(void) {}
static void host_trace(const char *text) { (void)text; }
static void host_cpu_info(char *out, unsigned capacity) { append(out, capacity, "Apple userspace"); }

const Hardware hal = {
#ifdef __aarch64__
    .arch = "ARM64",
#else
    .arch = "X64",
#endif
    .keyboard = "Apple events", .serial = "in-process frames", .init = host_init,
    .poll_input = host_events, .idle = host_idle, .trace = host_trace,
    .cpu_info = host_cpu_info, .millis = host_millis,
};

enum { HOST_PAGE = 4096, HOST_PAGE_LIMIT = 32768 };
void *allocate_pages(size_t pages) {
    if (!pages || pages > HOST_PAGE_LIMIT - allocated_pages) return NULL;
    void *block = NULL;
    if (posix_memalign(&block, HOST_PAGE, (pages + 1) * HOST_PAGE)) return NULL;
    *(size_t *)block = pages;
    allocated_pages += pages;
    return (char *)block + HOST_PAGE;
}

bool release_pages(void *memory) {
    if (!memory) return false;
    char *block = (char *)memory - HOST_PAGE;
    allocated_pages -= *(size_t *)block;
    free(block);
    return true;
}

uint64_t memory_pages(bool available) { return available ? HOST_PAGE_LIMIT - allocated_pages : HOST_PAGE_LIMIT; }

static bool disk_transfer(bool writing, uint64_t block, unsigned sectors, void *buffer) {
    if (block > volume_device.sectors || sectors > volume_device.sectors - block) return false;
    off_t offset = (off_t)(block * SECTOR);
    size_t remaining = (size_t)sectors * SECTOR;
    char *bytes = buffer;
    while (remaining) {
        ssize_t result = writing ? pwrite(volume_fd, bytes, remaining, offset) : pread(volume_fd, bytes, remaining, offset);
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0) return false;
        bytes += result;
        offset += result;
        remaining -= (size_t)result;
    }
    return true;
}

static bool disk_flush(void) { return fsync(volume_fd) == 0; }
const BlockDevice *platform_disk(void) { return &volume_device; }

static void *run_desktop(void *unused) {
    (void)unused;
    static Display screen = {.width = AOS_DESKTOP_WIDTH, .height = AOS_DESKTOP_HEIGHT,
        .stride = AOS_DESKTOP_WIDTH, .pixels = panel_pixels, .usable_mib = (HOST_PAGE_LIMIT * HOST_PAGE) >> 20};
    desktop(&screen);
}

int aos_desktop_start(const char *path) {
    pthread_mutex_lock(&host_lock);
    if (volume_fd >= 0) { pthread_mutex_unlock(&host_lock); return EALREADY; }
    int fd = open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    int result = fd < 0 ? errno : 0;
    if (fd >= 0) {
        struct stat info;
        char header[sizeof "AgenticFS-v1"];
        if (fstat(fd, &info) != 0) result = errno;
        else if (!S_ISREG(info.st_mode) || info.st_size != (2 << 20)) result = EINVAL;
        else if (flock(fd, LOCK_EX | LOCK_NB) != 0) result = errno;
        else if (pread(fd, header, sizeof header, 0) != sizeof header ||
                 memcmp(header, "AgenticFS-v1", sizeof header)) result = EINVAL;
        else {
            volume_fd = fd;
            volume_device = (BlockDevice){(uint64_t)info.st_size / SECTOR, disk_transfer, disk_flush};
            pthread_t worker;
            result = pthread_create(&worker, NULL, run_desktop, NULL);
            if (!result) pthread_detach(worker);
            else volume_fd = -1;
        }
        if (result) close(fd);
    }
    pthread_mutex_unlock(&host_lock);
    return result;
}
