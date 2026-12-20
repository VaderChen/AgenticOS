#!/bin/sh
# 直接編譯原型桌面使用的畫格槽與正式同步程式，保留舊影像以模擬延後繪製。
set -eu
cd "$(dirname "$0")/../.."
work=$(mktemp -d "${TMPDIR:-/tmp}/aos-provider.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
cat >"$work/source.c" <<'C'
#include "DesktopBridge.c"
void paint(unsigned y, unsigned rows, unsigned color) {
    for (size_t row=y; row<y+rows; ++row)
        for (size_t x=0;x<AOS_DESKTOP_WIDTH;++x)
            panel_pixels[row*AOS_DESKTOP_WIDTH+x]=color;
    damage_rows(y, rows);
    publish_desktop_snapshot();
}
C
cat >"$work/bridge.h" <<'C'
#include "DesktopBridge.h"
void paint(unsigned, unsigned, unsigned);
C
{
  echo 'import AppKit'
  sed -n '/^private final class PrototypePixels {/,/^private final class PrototypeFrames {/p; /^private final class PrototypeFrames {/,/^}/ { /^private final class PrototypeFrames {/!p; }' apple-app/Sources/DesktopCanvas.swift
  cat <<'SWIFT'
@main struct Check {
    static func pixel(_ image: CGImage, _ row: Int) -> UInt32 {
        let data = image.dataProvider!.data!
        return withExtendedLifetime(data) {
            UnsafeRawPointer(CFDataGetBytePtr(data)!).load(fromByteOffset: row * image.bytesPerRow, as: UInt32.self)
        }
    }
    @MainActor static func main() {
        let frames = PrototypeFrames()
        precondition(frames.next() == nil)
        paint(0, 768, 1)
        var held: [CGImage] = []
        autoreleasepool {
            let first = frames.next()!
            precondition(first.top == 0 && first.bottom == 768)
            held.append(first.image)
            for i in 2...3 {
                paint(UInt32(i), 1, UInt32(i))
                let change = frames.next()!
                precondition(change.top == i && change.bottom == i+1)
                held.append(change.image)
            }
            paint(45, 24, 4)
            precondition(frames.next() == nil)
            precondition(pixel(held[0], 2) == 1 && pixel(held[1], 2) == 2)
            precondition(pixel(held[1], 3) == 1 && pixel(held[2], 3) == 3)
        }
        held.removeFirst()
        autoreleasepool {
            let next = frames.next()!
            precondition(next.top == 45 && next.bottom == 69)
            precondition(pixel(next.image, 2) == 2 && pixel(next.image, 3) == 3)
            precondition(pixel(next.image, 68) == 4 && pixel(next.image, 69) == 1)
            precondition(pixel(held[1], 68) == 1)
        }
        held.removeAll()
        precondition(frames.next() == nil)
        print("三槽保留、延遲釋放、跳幀補齊及局部重繪通過")
    }
}
SWIFT
} >"$work/provider.swift"
clang -O2 -Ibuild -Iapple-app/Native -c "$work/source.c" -o "$work/source.o"
swiftc -parse-as-library -O -module-cache-path "$work/modules" -Iapple-app/Native -import-objc-header "$work/bridge.h" "$work/provider.swift" "$work/source.o" -Xlinker -dead_strip -o "$work/check"
"$work/check"
