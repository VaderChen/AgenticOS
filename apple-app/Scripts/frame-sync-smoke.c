#include "../Native/FrameSync.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static void check(size_t width, size_t padding) {
    const size_t height = 7, bytes = width * 4, pitch = bytes + padding;
    uint8_t *src = calloc(height, bytes), *dst = malloc(height * pitch);
    assert(src && dst);
    memset(dst, 0xab, height * pitch);
    assert(aos_sync_frame_pixels(dst, pitch, src, bytes, height, false) == height * bytes);
    assert(!aos_sync_frame_pixels(dst, pitch, src, bytes, height, true));
    for (size_t i = 0; i < width; ++i) {
        src[(i % height) * bytes + i * 4] ^= 1;
        size_t n = aos_sync_frame_pixels(dst, pitch, src, bytes, height, true);
        assert(n > 0 && n <= 64);
        assert(!memcmp(dst + i % height * pitch, src + i % height * bytes, bytes));
    }
    for (size_t i = 0; i < height * bytes; i += 79) src[i] ^= 2;
    assert(aos_sync_frame_pixels(dst, pitch, src, bytes, height, true));
    for (size_t y = 0; y < height; y++) {
        assert(!memcmp(dst + y * pitch, src + y * bytes, bytes));
        for (size_t x = bytes; x < pitch; x++) assert(dst[y * pitch + x] == 0xab);
    }
    memset(src, 0xff, height * bytes);
    assert(aos_sync_frame_pixels(dst, pitch, src, bytes, height, true) == height * bytes);
    assert(!aos_sync_frame_pixels(dst, pitch, src, bytes, height, true));
    free(dst);
    free(src);
}

// 來源與目標都可能未對齊。覆蓋區塊交界、短尾端與分隔的變更。
static void check_row(void) {
    uint8_t a[8195] = {0}, b[8199] = {0};
    uint8_t *src = a + 1, *dst = b + 3;
    const size_t bytes = 8193;
    for (size_t i = 1; i <= bytes; ++i) {
        src[i - 1] ^= 0xff;
        dst[i] = 0x7b;
        size_t n = aos_sync_pixel_row(dst, src, i);
        assert(n > 0 && n <= 64 && dst[i] == 0x7b && !memcmp(dst, src, i));
        dst[i] = 0;
    }
    src[0] ^= 1;
    src[4096] ^= 1;
    src[8191] ^= 1;
    assert(aos_sync_pixel_row(dst, src, 8192) == 192);
    assert(!memcmp(dst, src, bytes));
    src[7] ^= 1;
    src[4095] ^= 1;
    src[8192] ^= 1;
    assert(aos_sync_pixel_row(dst, src, bytes) == 129);
    assert(!memcmp(dst, src, bytes));
    // 第一個區塊沒有變動，後面只有分散寫入時也要準確保留中間的資料。
    src[1024] ^= 1;
    src[3000] ^= 1;
    src[8190] ^= 1;
    assert(aos_sync_pixel_row(dst, src, bytes) == 192);
    assert(!memcmp(dst, src, bytes));
    assert(!aos_sync_pixel_row(dst, src, bytes));
}

// 同一個 1 KiB 區塊內兩個變動點。驗證各種未對齊列尾與跨區塊的情形。
static void check_gaps(void) {
    uint8_t a[2053] = {0}, b[2055] = {0};
    uint8_t *src = a + 1, *dst = b + 3;
    for (size_t bytes = 129; bytes <= 2049; ++bytes) {
        for (size_t first = 0; first + 128 < bytes; first += 64) {
            src[first] ^= 1;
            src[bytes - 1] ^= 2;
            dst[bytes] = 0x7b;
            size_t expected = 64 + (bytes - 1) % 64 + 1;
            assert(aos_sync_pixel_row(dst, src, bytes) == expected);
            assert(!memcmp(dst, src, bytes) && dst[bytes] == 0x7b);
            dst[bytes] = 0;
        }
    }
    // 中間有第三處變更時，不得誤判為空隙。
    src[1] ^= 4;
    src[500] ^= 8;
    src[1023] ^= 16;
    assert(aos_sync_pixel_row(dst, src, 1024) == 3 * 64);
    assert(!memcmp(dst, src, 1024));
}

// 同一區塊的首尾與任一中段各改一點，短尾段不得多寫，下一輪應完全重用。
static void check_sparse(void) {
    uint8_t a[2052] = {0}, b[2054] = {0};
    uint8_t *src = a + 1, *dst = b + 3;
    for (size_t base = 0; base <= 1024; base += 1024) {
        for (size_t span = 129; span <= 1024; ++span) {
            const size_t bytes = base + span;
            const size_t tail = (span - 1) / 64 * 64;
            for (size_t pos = 64; pos < tail; pos += 64) {
                src[base] ^= 1;
                src[base + pos + span % 64] ^= 2;
                src[bytes - 1] ^= 4;
                dst[bytes] = 0xab;
                assert(aos_sync_pixel_row(dst, src, bytes) == 128 + span - tail);
                assert(!memcmp(dst, src, bytes) && dst[bytes] == 0xab);
                assert(aos_sync_pixel_row(dst, src, bytes) == 0);
                dst[bytes] = 0;
            }
        }
    }
    // 窄直線分隔的多個變動區段，包含每個區塊的中央取樣位置。
    for (size_t i = 0; i < 2048; i += 256) src[i] ^= 8;
    assert(aos_sync_pixel_row(dst, src, 2048) == 8 * 64);
    assert(!memcmp(dst, src, 2048));
}

// 同一向量通道內重複的差異不能抵消。逐一覆蓋未對齊位址和半區塊邊界。
static void check_block(void) {
    uint8_t a[AOS_SYNC_BLOCK + 16] = {0}, b[AOS_SYNC_BLOCK + 16] = {0};
    for (size_t n = 0; n < 16; ++n) {
        uint8_t *src = a + n, *dst = b + 15 - n;
        assert(aos_block_equal(dst, src));
        for (size_t i = 0; i < AOS_SYNC_BLOCK; ++i) {
            src[i] = 0x80;
            assert(!aos_block_equal(dst, src));
            src[i ^ 256] = 0x80;
            assert(!aos_block_equal(dst, src));
            src[i] = src[i ^ 256] = 0;
        }
    }
}

// 三個短色帶剛好命中列與區塊的首、中、尾，兩段空白仍應保留。
static void check_bands(void) {
    uint8_t a[15364] = {0}, b[15364] = {0};
    uint8_t *src = a + 1, *dst = b + 3;
    for (size_t width = 1024; width <= 15360; width += 1024) {
        for (unsigned mode = 0; mode < 2; mode++) {
            const size_t span = mode ? width : 1024;
            memset(src, 0, width);
            memset(dst, 0, width);
            for (size_t x = 0; x < width; x += span) {
                memset(src + x, 1, 16);
                memset(src + x + span / 2, 2, 16);
                memset(src + x + span - 16, 3, 16);
            }
            dst[width] = 0xab;
            assert(aos_sync_pixel_row(dst, src, width) == (width / span) * 192);
            assert(!memcmp(dst, src, width) && dst[width] == 0xab);
            assert(!aos_sync_pixel_row(dst, src, width));
        }
    }
}

int main(void) {
    check_bands();
    check_block();
    check_sparse();
    check_gaps();
    check_row();
    for (size_t w = 1; w <= 260; w++) {
        check(w, 0);
        check(w, 28);
    }
    check(1366, 40);
    check(3840, 0);
    puts("通過 522 組 CPU 桌面快照，已核對單點、分散、全幅更新及列尾填充");
}
