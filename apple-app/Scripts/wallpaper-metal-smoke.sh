#!/bin/sh
# 在 Mac 的實體 GPU 上檢查桌布輸出的像素、列方向和兩個輪替緩衝區。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-wallpaper.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
xcrun -sdk macosx metal -c Native/iPadDesktop.metal -o "$work/desktop.air"
xcrun -sdk macosx metallib "$work/desktop.air" -o "$work/default.metallib"
{
    printf 'import CoreImage\nimport Metal\n'
    sed -n '/^private final class MetalWallpaperFrames {/,/^}/p' Sources/GuestWallpaper.swift
    cat <<'SWIFT'

func check(_ width: Int, _ height: Int) {
    let device = MTLCreateSystemDefaultDevice()!
    let queue = device.makeCommandQueue()!
    let renderer = MetalWallpaperFrames(width: width, height: height)!
    let color = CGColorSpace(name: CGColorSpace.sRGB)!
    let bounds = CGRect(x: 0, y: 0, width: width, height: height)
    let count = width * height * 4
    let readback = device.makeBuffer(length: count, options: .storageModeShared)!
    var slots: [ObjectIdentifier] = []
    var sizes: [ObjectIdentifier: Int] = [:]
    var previous: (any MTLBuffer, Data)?
    func pixels(_ buffer: any MTLBuffer) -> Data {
        let command = queue.makeCommandBuffer()!
        let blit = command.makeBlitCommandEncoder()!
        blit.copy(from: buffer, sourceOffset: 0, to: readback, destinationOffset: 0, size: count)
        blit.endEncoding()
        command.commit()
        command.waitUntilCompleted()
        precondition(command.status == .completed)
        return Data(bytes: readback.contents(), count: count)
    }
    for phase in 0..<6 {
        var data = Data(count: count)
        for i in 0..<count {
            data[i] = i % 4 == 3 ? 255 : UInt8(truncatingIfNeeded: i * 37 + i / 19 + phase * 7)
        }
        let image = CIImage(bitmapData: data, bytesPerRow: width * 4, size: bounds.size,
                            format: .BGRA8, colorSpace: color)
        let (output, changed) = renderer.render(image, bounds: bounds, colorSpace: color)!
        precondition(changed)
        if let (last, reference) = previous {
            precondition(last !== output && pixels(last) == reference)
        }
        // 重複次數超過一輪，不能覆寫目前已交付的緩衝區。
        for _ in 0..<4 {
            let duplicate = renderer.render(image, bounds: bounds, colorSpace: color)!
            precondition(!duplicate.changed && duplicate.pixels === output)
        }
        slots.append(ObjectIdentifier(output))
        sizes[ObjectIdentifier(output)] = output.allocatedSize
        precondition(pixels(output) == data)
        previous = (output, data)
    }
    let expected = 2
    precondition(sizes.count == expected && slots.enumerated().allSatisfy { $1 == slots[$0 % expected] })
    print("輸出配置", width, height, sizes.count, sizes.values.reduce(0, +))
    // 每次只改一個色彩位元，包含不滿一個 SIMD 群組的列尾和跨步邊界。
    var data = Data(repeating: 255, count: count)
    func submit() -> Bool {
        let image = CIImage(bitmapData: data, bytesPerRow: width * 4, size: bounds.size,
                            format: .BGRA8, colorSpace: color)
        return renderer.render(image, bounds: bounds, colorSpace: color)!.changed
    }
    precondition(submit())
    for i in [0, 31, 32, 4095, 4096, width*height/2, width*height-1] where i < width*height {
        data[4*i] ^= 1
        precondition(submit())
        precondition(!submit())
    }
    print("像素、重複畫格、單一位元變動及緩衝區輪替通過", width, height)
}

for (width, height) in [(640,360), (518,360), (517,359), (360,250), (1,1)] {
    check(width, height)
}
SWIFT
} > "$work/main.swift"
xcrun swiftc "$work/main.swift" -O -o "$work/check"
"$work/check"
