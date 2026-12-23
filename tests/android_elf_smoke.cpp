// 僅供 android_native_smoke.py 現場建立、無外部相依的 ARM64 測試函式使用。
#include "elf_image.h"
#include <cstdio>
#include <string>

int main(int argc, char **argv) {
    static_assert(sizeof(void *) == 8);
    if (argc != 2) return 2;
    arc::ElfImage image;
    std::string error;
    if (!image.Load(argv[1], [](const char *) -> uint64_t { return 0; }, &error) ||
        !image.imports().empty() || !image.needed().empty() || !image.Protect(&error)) {
        std::fprintf(stderr, "無法載入測試函式庫 %s\n", error.c_str());
        return 1;
    }
    auto pc = image.Lookup("Java_org_example_Direct_pixel");
    if (!pc) return 3;
    auto *base = reinterpret_cast<char *>(image.base());
    __builtin___clear_cache(base, base + image.span());
    using Pixel = unsigned (*)(void *, void *, unsigned, unsigned);
    auto pixel = reinterpret_cast<Pixel>(pc);
    for (unsigned a = 0; a < 16; ++a) {
        for (unsigned b = 0; b < 16; ++b) {
            auto result = pixel(nullptr, nullptr, a, b);
            if (result != (0xff000000u | (a << 16) | (b << 8) | (a + b))) return 4;
        }
    }
    std::puts("ARM64 原生 ELF 已通過 256 組 JNI 整數運算");
}
