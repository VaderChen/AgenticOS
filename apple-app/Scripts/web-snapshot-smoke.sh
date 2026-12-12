#!/bin/sh
# 在 Apple Silicon Mac 驗證 WebView 快照轉換、靜止判斷與重新更新。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-snapshot.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
xcrun clang -O3 -Wall -Wextra -Werror Scripts/web-pixels-smoke.c -o "$work/pixels"
"$work/pixels"
{
    printf 'import Foundation\nimport Accelerate\nimport CoreGraphics\n'
    sed -n '/^    private final class SnapshotBitmap {/,/^    }$/p' Sources/GuestWebViewHost.swift
    sed -n '/^    private actor SnapshotRenderer {/,/^    }$/p' Sources/GuestWebViewHost.swift
    sed -n '/^    private struct Outgoing {/,/^    }$/p' Sources/GuestWebViewHost.swift
    sed -n '/^    private static func configureSendBuffer(/,/^    }$/p' Sources/GuestWebViewHost.swift | sed 's/private static func/func/'
    sed -n '/^    private static func snapshotInterval(/,/^    }$/p' Sources/GuestWebViewHost.swift | sed 's/private static func/func/'
    cat <<'SWIFT'
final class WakeProbe {
    var timer: Timer?
    var resizingStillPage = false
    var unchangedSince: TimeInterval?
    var lastSnapshot: TimeInterval = 1
    var requests = 0
    func scheduleSnapshot() { requests += 1 }
SWIFT
    sed -n '/^    private var unchangedDuration:/,/^    }$/p' Sources/GuestWebViewHost.swift
    sed -n '/^    private func wakeSnapshots(/,/^    }$/p' Sources/GuestWebViewHost.swift | sed 's/private func/func/'
    cat <<'SWIFT'
}

func checkCadence() {
    for hz in [24.0, 60, 120] {
        let period = 1 / hz
        func interval(_ still: Double, _ resizing: Bool, _ hasFrame: Bool = true) -> Double {
            snapshotInterval(period: period, still: still, resizingStillPage: resizing, hasFrame: hasFrame)
        }
        precondition(interval(0, true, false) == period)
        precondition(interval(0, true) == max(period, 0.08))
        precondition(interval(0, false) == period)
        precondition(interval(0.1, false) == max(period, 1 / 30.0))
        precondition(interval(0.6, true) == 0.25 && interval(0.6, false) == 0.25)
    }
    let probe = WakeProbe()
    probe.unchangedSince = 0
    for resizing in [true, true, false] {
        let pending = Timer(timeInterval: 1, repeats: false) { _ in }
        probe.timer = pending
        probe.wakeSnapshots(resizing: resizing)
        precondition(!pending.isValid && probe.timer == nil && probe.unchangedSince == nil)
        precondition(probe.resizingStillPage == resizing)
    }
    probe.wakeSnapshots(resizing: true)
    precondition(!probe.resizingStillPage && probe.requests == 4)
    // 同尺寸剛出現重複畫格就開始縮放，第一個新尺寸仍須立即排程。
    probe.unchangedSince = probe.lastSnapshot
    probe.wakeSnapshots(resizing: true)
    precondition(probe.resizingStillPage && probe.requests == 5)
    probe.wakeSnapshots()
    precondition(!probe.resizingStillPage && probe.requests == 6)
    print("縮放重複畫格、持續動畫與閒置節拍檢查通過")
}
checkCadence()

func checkTransmission(tune: Bool) {
    var pair = [Int32](repeating: -1, count: 2)
    precondition(socketpair(AF_UNIX, SOCK_STREAM, 0, &pair) == 0)
    defer { close(pair[0]); close(pair[1]) }
    precondition(fcntl(pair[0], F_SETFL, O_NONBLOCK) == 0)
    var initial = Int32(WEB_RAW_DELTA_MAX + MemoryLayout<WebPacket>.size)
    precondition(setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &initial, socklen_t(MemoryLayout<Int32>.size)) == 0)
    if tune { configureSendBuffer(pair[0]) }
    precondition(AOS_WEB_NATIVE_SIZE_SUPPORT == 4096)
    precondition(aos_web_size(1920, 1200) && !aos_web_size(1920, 1201))
    precondition(!aos_web_size(0, 10) && !aos_web_size(2049, 1))
    let size = Int(AOS_WEB_MAX_PIXELS) * 4
    let packet = Outgoing(header: WebPacket(type: UInt32(WEB_FRAME), x: 1920, y: 1200, bytes: UInt32(size)),
                          payload: Data((0..<size).map { UInt8(truncatingIfNeeded: $0) }))
    var expected = withUnsafeBytes(of: packet.header) { Data($0) }
    expected.append(packet.payload)
    var output = Data(count: packet.size)
    var offset = 0, calls = 0
    while offset < packet.size {
        let sent = packet.write(to: pair[0], offset: offset)
        precondition(sent > 0)
        let received = output.withUnsafeMutableBytes { (bytes: UnsafeMutableRawBufferPointer) in
            recv(pair[1], bytes.baseAddress!.advanced(by: offset), sent, MSG_WAITALL)
        }
        precondition(received == sent)
        offset += sent
        calls += 1
    }
    precondition(output == expected)
    var actual: Int32 = 0
    var length = socklen_t(MemoryLayout<Int32>.size)
    precondition(getsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &actual, &length) == 0)
    precondition(actual >= initial)
    if tune {
        // 再以相同系統直接查證可接受的最大值，允許較低的系統限制。
        var full = Int32(packet.size)
        if setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &full, length) == 0 {
            precondition(actual >= full && calls == 1)
        }
    } else {
        precondition(calls > 1)
    }
    print("完整快照傳送通過，調整緩衝區", tune, "寫入次數", calls)
}
checkTransmission(tune: false)
checkTransmission(tune: true)

// 使用有列尾填充、色彩不對稱且透明度各異的來源，逐像素核對白底合成。
func checkSourceRows() {
    for width in [3, 16, 17, 641] {
        let height = 19, row = width * 4 + 12
        for bgra in [false, true] {
            var bytes = [UInt8](repeating: 213, count: row * height)
            var expected = Data()
            for y in 0..<height {
                for x in 0..<width {
                    let alpha = (x * 23 + y * 53) % 256
                    let red = alpha / 2, green = alpha / 3, blue = alpha / 7
                    let i = y * row + x * 4
                    bytes[i] = UInt8(bgra ? blue : red)
                    bytes[i + 1] = UInt8(green)
                    bytes[i + 2] = UInt8(bgra ? red : blue)
                    bytes[i + 3] = UInt8(alpha)
                    for value in [blue, green, red, alpha] { expected.append(UInt8(value + 255 - alpha)) }
                }
            }
            let bits = bgra ? CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.premultipliedFirst.rawValue
                            : CGImageAlphaInfo.premultipliedLast.rawValue
            let image = CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32,
                bytesPerRow: row, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                bitmapInfo: CGBitmapInfo(rawValue: bits), provider: CGDataProvider(data: Data(bytes) as CFData)!,
                decode: nil, shouldInterpolate: false, intent: .defaultIntent)!
            let bitmap = SnapshotBitmap(width: width, height: height)!
            let output = bitmap.render(image, width: width, height: height, previous: nil)!
            precondition(output == expected)
            precondition(bitmap.render(image, width: width, height: height, previous: output) == nil)
            precondition(output == expected)
        }
    }
    print("RGBA、BGRA、透明度、列尾填充及原地轉換檢查通過")
}
checkSourceRows()

for width in [1, 17, 800, 1920] {
    let height = 47
    let first = SnapshotBitmap(width: width, height: height)!
    let second = SnapshotBitmap(width: width, height: height)!
    var pixels = [UInt8](repeating: 120, count: width * height * 4)
    func image() -> CGImage {
        CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32,
                bytesPerRow: width * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.premultipliedLast.rawValue),
                provider: CGDataProvider(data: Data(pixels) as CFData)!, decode: nil,
                shouldInterpolate: false, intent: .defaultIntent)!
    }
    let previous = first.render(image(), width: width, height: height, previous: nil)!
    precondition(second.render(image(), width: width, height: height, previous: Data()) == previous)
    precondition(second.render(image(), width: width, height: height, previous: previous) == nil)
    pixels[pixels.count - 2] = 30
    let changed = second.render(image(), width: width, height: height, previous: previous)!
    precondition(changed != previous && second.render(image(), width: width, height: height, previous: changed) == nil)
    precondition(previous.last == 255 && previous[previous.count - 4] == 255)
    precondition(changed[changed.count - 4] == 165)
    // 模擬客體持有兩張尚未送完的快照，確保背景轉換不覆寫它們。
    let renderer = SnapshotRenderer()
    let held = await renderer.render(image(), width: width, height: height, previous: nil)!
    let same = await renderer.render(image(), width: width, height: height, previous: held)
    precondition(same == nil && held == changed)
    pixels[pixels.count - 2] = 120
    let next = await renderer.render(image(), width: width, height: height, previous: held)!
    pixels[0] = 1
    let newest = await renderer.render(image(), width: width, height: height, previous: next)!
    precondition(held == changed && next == previous && newest != next)
    print("靜止比對、背景轉換與快照保留通過", width, height)
}
// 在舊畫格仍被引用時交替改變尺寸，並檢查回到原尺寸時能繼續使用相同記憶體。
func checkResize() async {
    let renderer = SnapshotRenderer()
    func image(_ w: Int, _ h: Int, _ value: UInt8) -> CGImage {
        var bytes = Data(repeating: value, count: w*h*4)
        for i in stride(from: 3, to: bytes.count, by: 4) { bytes[i] = 255 }
        return CGImage(width: w, height: h, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: w*4,
                space: CGColorSpace(name: CGColorSpace.sRGB)!,
                bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.premultipliedLast.rawValue),
                provider: CGDataProvider(data: bytes as CFData)!,
                decode: nil, shouldInterpolate: false, intent: .defaultIntent)!
    }
    let source = image(400,300,120)
    let first = await renderer.render(source, width: 400, height: 300, previous: nil)!
    let held = first.withUnsafeBytes { UInt(bitPattern: $0.baseAddress!) }
    var reusable: UInt?
    for (width,height) in [(401,300),(300,401),(77,59),(401,300)] {
        let frame = await renderer.render(image(41,31,255), width: width, height: height, previous: nil)!
        let address = frame.withUnsafeBytes { UInt(bitPattern: $0.baseAddress!) }
        precondition(address != held && (reusable == nil || reusable == address))
        precondition(frame.count == width*height*4 && frame[0] == 255 && frame[frame.count-2] == 255)
        reusable = address
    }
    let bigger = await renderer.render(image(1024,768,255), width: 1024, height: 768, previous: nil)!
    precondition(bigger.count == 1024*768*4 && bigger[0] == 255 && first[0] == 120)
    let invalid = await renderer.render(source, width: Int.max, height: 1, previous: nil)
    precondition(invalid == nil)
    print("縮放、換行距、擴充容量、拒絕越界與持有舊畫格檢查通過")
}
await checkResize()
SWIFT
} > "$work/main.swift"
xcrun swiftc -O -module-cache-path "$work/cache" -import-objc-header Native/SwiftBridge.h \
    "$work/main.swift" -o "$work/snapshot"
"$work/snapshot"
