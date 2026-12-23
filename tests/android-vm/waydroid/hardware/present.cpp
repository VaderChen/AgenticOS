// 單獨檢查 GLES 回傳的像素內容與長度邊界，不需開啟 Android 或 GPU。
#include "../../../../linux/waydroid/hardware/present.h"
#include <cassert>
#include <random>
#include <cstdio>

using namespace aos_present;

int main() {
    std::mt19937 rng(124);
    Rows info;
    assert(info.parse(ROWS,0,1080,1920) && !info.count);
    assert(!info.parse(ROWS|1u,0,1080,1920));
    assert(!info.parse(ROWS|1920u,4320,1080,1920));
    assert(!info.parse(ROWS|1919u,8640,1080,1920));
    assert(!info.parse(ROWS,4319,1080,1920));
    assert(!info.parse(ROWS,0,0,1920));
    assert(!info.parse(RLE,4320,1080,1920));
    for (unsigned w: {1080u,1920u,13u}) {
        unsigned h=w==1080 ? 1920 : 1080;
        std::vector<uint8_t> last(w*h*4), current(last);
        for (unsigned i=0;i<64;++i) {
            if (i%5) {
                current[rng()%current.size()]^=1;
                current[rng()%current.size()]^=0x80;
            }
            Rows dirty=changed(last.data(),current.data(),w,h);
            assert((dirty.count==0)==(i%5==0));
            size_t bytes=size_t(dirty.count)*w*4;
            assert(info.parse(ROWS|dirty.first,bytes,w,h));
            size_t pos=size_t(info.first)*w*4;
            memcpy(last.data()+pos,current.data()+pos,bytes);
            assert(last==current);
        }
    }
    std::vector<uint8_t> packed, decoded;
    auto roundtrip = [&](const std::vector<uint32_t> &pixels, bool required) {
        auto p = reinterpret_cast<const uint8_t *>(pixels.data());
        size_t bytes = pixels.size() * 4;
        bool compressed = encode(p, bytes, packed);
        if (required)
            assert(compressed);
        if (!compressed)
            return false;
        assert(packed.size() <= MAX_ENCODED && packed.size() <= bytes * 3 / 4);
        decoded.assign(bytes + 2, 0x5a);
        assert(decode(packed.data(), packed.size(), decoded.data()+1, bytes));
        assert(!memcmp(p, decoded.data()+1, bytes));
        assert(decoded.front() == 0x5a && decoded.back() == 0x5a);
        assert(!decode(packed.data(), packed.size()-4, decoded.data()+1, bytes));
        assert(!decode(packed.data(), packed.size(), decoded.data()+1, bytes-4));
        return true;
    };
    assert(!roundtrip({1,2,3}, false));
    std::vector<uint32_t> hd(1920 * 1080, 0x336699aa);
    roundtrip(hd, true);
    assert(packed.size() == 8);
    hd.front() = 0;
    hd.back() = 0;
    roundtrip(hd, true);
    for (auto &v : hd)
        v = rng();
    assert(!roundtrip(hd, false));
    for (unsigned i=0; i<256; ++i) {
        std::vector<uint32_t> mixed;
        for (unsigned n=0; n<100; ++n) {
            mixed.insert(mixed.end(), rng()%32, rng());
            for (unsigned j=rng()%8; j; --j)
                mixed.push_back(rng());
        }
        roundtrip(mixed, true);
    }
    uint32_t bad[3] = {};
    for (auto first : {0u, REPEAT, REPEAT | 42u, 20u, 0xffffffffu}) {
        bad[0] = first;
        assert(!decode(reinterpret_cast<uint8_t *>(bad), 12, decoded.data(), 128));
    }
    assert(!decode(nullptr, 0, nullptr, 0));
    assert(!decode(nullptr, MAX_ENCODED + 4, nullptr, MAX_ENCODED * 2));
    puts("RGBA 逐位元比對、完整畫格回退與異常封包檢查通過");
}
