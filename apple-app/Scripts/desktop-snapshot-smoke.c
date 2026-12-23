// 在專案根目錄編譯 clang -O2 -Ibuild -Wl,-dead_strip apple-app/Scripts/desktop-snapshot-smoke.c
#include "../Native/DesktopBridge.c"
#include <assert.h>
#include <stdio.h>

static uint32_t fast[PIXELS], slow[PIXELS], full[PIXELS];
static const size_t stride = AOS_DESKTOP_WIDTH * sizeof(uint32_t);

static uint64_t read_frame(uint32_t *pixels, uint64_t after, size_t first, size_t end) {
    size_t top, bottom;
    uint64_t next = aos_desktop_sync_pixels(pixels, after, &top, &bottom);
    assert(next == revision && top == first && bottom == end);
    assert(!memcmp(pixels, panel_pixels, sizeof panel_pixels));
    return next;
}

static unsigned notifications;
static void notified(void) { ++notifications; }

int main(void) {
    Display screen = {.width=AOS_DESKTOP_WIDTH,.height=AOS_DESKTOP_HEIGHT,
                      .stride=AOS_DESKTOP_WIDTH,.pixels=panel_pixels};
    display = &screen; width = screen.width; height = screen.height;
    desktop_pixels = panel_pixels; canvas = slow;
    // 同時涵蓋跨區塊的連續變更、短尾列與未對齊的列距。
    uint8_t a[67*7]={0}, b[67*7]={0}, changed[68];
    memset(changed, 9, sizeof changed);
    a[63*7+6] = a[64*7] = a[66*7+6] = 1;
    assert(aos_snapshot_scan(a,b,7,67,changed)==3);
    for (int y=0; y<67; ++y) assert(changed[y] == (y==63 || y==64 || y==66));
    assert(changed[67]==9);
    assert(!publish_desktop_snapshot() && revision == 0);
    static uint8_t rgb[PIXELS * 3];
    assert(!aos_desktop_copy_rgb(rgb, sizeof rgb));
    damage_screen();
    panel_pixels[0] = 0xab123456;
    assert(publish_desktop_snapshot() == sizeof snapshot);
    assert(!aos_desktop_copy_rgb(rgb, sizeof rgb - 1));
    assert(aos_desktop_copy_rgb(rgb, sizeof rgb));
    assert(rgb[0] == 0x12 && rgb[1] == 0x34 && rgb[2] == 0x56);
    uint64_t recent = read_frame(fast, 0, 0, AOS_DESKTOP_HEIGHT);
    uint64_t previous = read_frame(slow, 0, 0, AOS_DESKTOP_HEIGHT);
    assert(!publish_desktop_snapshot());
    read_frame(fast, recent, AOS_DESKTOP_HEIGHT, 0);

    for (size_t y = 100; y < 124; ++y) panel_pixels[y*AOS_DESKTOP_WIDTH+952] = 42;
    damage_rows(100, 16);
    damage_rows(108, 16);
    size_t written = publish_desktop_snapshot();
    assert(written == 24 * stride);
    size_t top, bottom;
    memcpy(full, fast, sizeof full);
    size_t read = aos_snapshot_copy((uint8_t *)full, (const uint8_t *)snapshot, stride,
                                    AOS_DESKTOP_HEIGHT, row_versions, recent, revision, &top, &bottom);
    assert(read == written && top == 100 && bottom == 124);
    assert(!memcmp(full, panel_pixels, sizeof full));
    printf("24 列變更，兩段複製合計 %zu / %zu 位元組\n", written + read, sizeof snapshot * 2);
    recent = read_frame(fast, recent, 100, 124);
    panel_pixels[PIXELS-1] = 99;
    panel_pixels[0] = 0;
    damage_rows(0, 1);
    damage_rows(AOS_DESKTOP_HEIGHT-1, 18);
    damage_rows(AOS_DESKTOP_HEIGHT, 1);
    assert(publish_desktop_snapshot() == 2 * stride);
    recent = read_frame(fast, recent, 0, AOS_DESKTOP_HEIGHT);
    previous = read_frame(slow, previous, 0, AOS_DESKTOP_HEIGHT);
    assert(aos_desktop_pixels(full, 0) == recent && !memcmp(full, fast, sizeof full));
    memset(full, 0xff, sizeof full);
    read_frame(full, recent+1, 0, AOS_DESKTOP_HEIGHT);

    uint32_t seed = 7;
    for (int n = 1; n <= 200; ++n) {
        seed = seed * 1664525u + 1013904223u;
        size_t pos = seed % PIXELS, row = pos / AOS_DESKTOP_WIDTH;
        panel_pixels[pos] ^= 0xff;
        damage_rows(row, 1);
        assert(publish_desktop_snapshot() == stride);
        recent = read_frame(fast, recent, row, row+1);
        if (!(n % 7)) {
            previous = aos_desktop_sync_pixels(slow, previous, &top, &bottom);
            assert(!memcmp(slow, fast, sizeof slow));
        }
    }
    damage_screen();
    memset(panel_pixels, 0x33, sizeof panel_pixels);
    assert(publish_desktop_snapshot() == sizeof snapshot);
    recent = read_frame(fast, recent, 0, AOS_DESKTOP_HEIGHT);
    read_frame(slow, previous, 0, AOS_DESKTOP_HEIGHT);
    aos_desktop_observe(notified);
    aos_desktop_acknowledge(recent);
    for (int i=0; i<600; ++i) {
        assert(!publish_desktop_snapshot());
        notify_reader();
    }
    assert(!notifications);
    // 真實游標來回跨越上下邊界。每輪僅掃描清除和重畫範圍。
    for (int i=0; i<100; ++i) {
        mx = (i * 53) % width;
        my = i % 2 ? height-1 : 0;
        cursor();
        unsigned rows = 0;
        for (int y=0; y<height; ++y) rows += pending_rows[y];
        assert(rows > 0 && rows <= 34);
        assert(publish_desktop_snapshot() > 0);
        assert(!memcmp(snapshot, panel_pixels, sizeof snapshot));
        notify_reader();
    }
    assert(notifications == 1);
    aos_desktop_acknowledge(recent);
    notify_reader();
    assert(notifications == 2);
    aos_desktop_acknowledge(aos_desktop_revision());
    notify_reader();
    assert(notifications == 2);
    // UI 每輪只收 32 筆，驗證即使停止繪圖，剩餘訊息仍會喚醒讀者。
    for (int i=0; i<33; ++i) send_frame('^', "test");
    char payload[16];
    notify_reader();
    assert(notifications == 3);
    for (int i=0; i<32; ++i) assert(aos_desktop_receive(payload,sizeof payload) == '^');
    aos_desktop_acknowledge(revision);
    notify_reader();
    assert(notifications == 4 && aos_desktop_has_messages());
    assert(aos_desktop_receive(payload,sizeof payload) == '^');
    assert(!aos_desktop_has_messages());
    aos_desktop_acknowledge(revision);
    notify_reader();
    assert(notifications == 4);
    puts("靜止零通知、跨界游標、通知合併、跳幀重試及訊息續讀通過");
    puts("跳幀、分散列、首尾像素、完整截圖及全畫面比對通過");
}
