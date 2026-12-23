#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

// PRESENT 逐幀協商。第一欄保留舊版 RLE，第二欄只在客體保留前一幀時請求局部更新。
namespace aos_present {
constexpr uint32_t RLE = 0x31454c52;
constexpr uint32_t ROWS = 0x41520000;
constexpr uint32_t ROW_MASK = 0xffff;
constexpr size_t MAX_HISTORY = 1920 * 1080 * 4;

// 兩端保留相同的原始 RGBA。局部更新只允許完整列，完全相同時傳零列。
struct Rows {
    uint32_t first = 0, count = 0;
    bool parse(uint32_t tag, size_t bytes, size_t w, size_t h) {
        if ((tag & ~ROW_MASK) != ROWS || !w || w > 4096 || !h || h > 4096)
            return false;
        first = tag & ROW_MASK;
        size_t stride = w * 4;
        if (first >= h || bytes % stride || bytes / stride > h - first || (!bytes && first))
            return false;
        count = uint32_t(bytes / stride);
        return true;
    }
};
inline Rows changed(const uint8_t *last, const uint8_t *next, uint32_t w, uint32_t h) {
    size_t stride = size_t(w) * 4;
    uint32_t begin = 0;
    auto same = [&](size_t y) { return !memcmp(last+y*stride, next+y*stride, stride); };
    while (begin < h && same(begin)) ++begin;
    if (begin == h) return {};
    while (h > begin && same(h-1)) --h;
    return {begin, h-begin};
}
constexpr uint32_t REPEAT = 1u << 31;
constexpr size_t MAX_ENCODED = 512 * 1024;

static inline uint32_t word(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, sizeof v);
    return v;
}

// 每段以一個 32 位元像素數開頭。最高位表示只送一個重複的像素。
// 直接重用通道的收送緩衝區。相片等高變化畫面超出預算時提前退回原格式。
static inline bool encode(const uint8_t *src, size_t bytes, std::vector<uint8_t> &out) {
    out.clear();
    if (bytes < 1024 || bytes % 4 || bytes / 4 >= REPEAT)
        return false;
    const size_t limit = std::min(MAX_ENCODED, bytes / 4 * 3);
    auto append = [&](size_t start, size_t length, bool repeat) {
        size_t n = repeat ? 4 : length;
        if (out.size() + 4 + n > limit)
            return false;
        uint32_t header = uint32_t(length / 4) | (repeat ? REPEAT : 0);
        size_t p = out.size();
        out.resize(p + 4 + n);
        memcpy(out.data() + p, &header, 4);
        memcpy(out.data() + p + 4, src + start, n);
        return true;
    };
    size_t literal = 0;
    for (size_t i = 0; i + 12 <= bytes;) {
        uint32_t pixel = word(src + i);
        if (pixel != word(src + i + 4) || pixel != word(src + i + 8)) {
            i += 4;
            if (i - literal + out.size() > limit)
                return false;
            continue;
        }
        if (i > literal && !append(literal, i - literal, false))
            return false;
        size_t begin = i;
        i += 12;
        while (i < bytes && word(src + i) == pixel)
            i += 4;
        if (!append(begin, i - begin, true))
            return false;
        literal = i;
    }
    return literal == bytes || append(literal, bytes - literal, false);
}

static inline bool decode(const uint8_t *src, size_t bytes, uint8_t *dst, size_t capacity) {
    if (!bytes || bytes > MAX_ENCODED || bytes % 4 || bytes >= capacity || capacity % 4)
        return false;
    while (bytes) {
        if (bytes < 8)
            return false;
        uint32_t header = word(src);
        size_t count = header & ~REPEAT;
        if (!count || count > capacity / 4)
            return false;
        size_t n = count * 4;
        size_t payload = header & REPEAT ? 4 : n;
        if (payload > bytes - 4)
            return false;
        if (header & REPEAT) {
            uint32_t pixel = word(src + 4);
            for (size_t i = 0; i < n; i += 4)
                memcpy(dst + i, &pixel, 4);
        } else {
            memcpy(dst, src + 4, n);
        }
        dst += n;
        capacity -= n;
        src += 4 + payload;
        bytes -= 4 + payload;
    }
    return !capacity;
}
} // namespace aos_present
