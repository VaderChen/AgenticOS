#!/bin/sh
# 在 Apple Silicon Mac 驗證 WebView 快照轉換、靜止判斷與重新更新。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-snapshot.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
xcrun clang -O3 -Wall -Wextra -Werror Scripts/web-pixels-smoke.c -o "$work/pixels"
"$work/pixels"
xcrun -sdk macosx metal -c Native/iPadDesktop.metal -o "$work/web.air"
xcrun -sdk macosx metallib "$work/web.air" -o "$work/default.metallib"
{
    printf 'import Metal\nimport Foundation\nimport Accelerate\nimport CoreGraphics\nimport os\n'
    sed -n '/^final class WebSnapshotUsage:/,/^}/p' Sources/GuestWebViewHost.swift
    sed -n '/^    private final class SnapshotMetal {/,/^    private func publish(/{ /^    private func publish(/!p; }' Sources/GuestWebViewHost.swift
    sed -n '/^    private struct Outgoing {/,/^    }$/p' Sources/GuestWebViewHost.swift
    sed -n '/^    private static func configureSendBuffer(/,/^    }$/p' Sources/GuestWebViewHost.swift | sed 's/private static func/func/'
    sed -n '/^    private static func snapshotInterval(/,/^    }$/p' Sources/GuestWebViewHost.swift | sed 's/private static func/func/'
    cat <<'SWIFT'
private extension SnapshotRenderer {
    // 避免 Swift 6.4 在 checkResize 展開跨 actor 的選擇性回傳值時使最佳化器中斷。
    @inline(never)
    func render(_ image: CGImage, width: Int, height: Int, previous: Data?) -> Data? {
        let update = prepare(image, width: width, height: height, prior: .raw(previous ?? Data()),
                             still: previous != nil, delta: true, spans: true)
        guard case let .frame(frame, _, _) = update else { return nil }
        return frame
    }
}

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
        precondition(snapshotInterval(period: period, still: 0.6, resizingStillPage: false,
                                      hasFrame: true, contended: true) == 0.25 + min(period, 1.0 / 60))
        precondition(snapshotInterval(period: period, still: 0, resizingStillPage: false,
                                      hasFrame: true, contended: true) == period)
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

    // 4 MiB 縮至 3 MiB，首張仍應重用舊空間。第二張像素相同才能直接更換基準。
    for change in [false, true] {
        let usage = WebSnapshotUsage()
        let page = SnapshotRenderer(usage: usage)
        let mib = 1024 * 1024
        var large: Data? = await page.render(image(1024,1024,40), width: 1024, height: 1024, previous: nil)
        let original = large!.withUnsafeBytes { UInt(bitPattern: $0.baseAddress!) }
        large = nil
        let short = image(1024,768,77)
        let prior = await page.render(short, width: 1024, height: 768, previous: nil)!
        precondition(usage.current.bytes == 4*mib && prior.withUnsafeBytes { UInt(bitPattern: $0.baseAddress!) } == original)
        let next = await page.prepare(change ? image(1024,768,190) : short, width: 1024, height: 768,
                                      prior: .raw(prior), still: false, delta: true, spans: true)
        switch next {
        case .compactBaseline(.raw(let data))?:
            precondition(!change && data == prior)
            precondition(data.withUnsafeBytes { UInt(bitPattern: $0.baseAddress!) } != original)
        case .frame(let data, _, _)?:
            precondition(change && data.first == 190 && data.count == prior.count)
        default: preconditionFailure("縮小後未建立正確基準")
        }
        precondition(prior.first == 77 && prior[prior.count - 2] == 77 && usage.current.bytes == 7*mib)
    }
    print("持有縮放前的配置、相同像素換小與變動畫格送出通過")
}
await checkResize()

// 由同一份來源分別產生 CPU 與 Metal 畫格，檢查最後一組未滿 32 個像素的遮罩。
func checkMetal(width: Int, height: Int, bgra: Bool, opaque: Bool = false) {
    let row = width * 4 + 12, count = width * height
    var source = Data(repeating: 213, count: row * height)
    source.withUnsafeMutableBytes { (bytes: UnsafeMutableRawBufferPointer) in
        for y in 0..<height {
            for x in 0..<width {
                let offset = y * row + x * 4
                let alpha = opaque ? UInt8.max : UInt8(truncatingIfNeeded: x * 13 + y * 71)
                bytes[offset] = alpha / 2
                bytes[offset + 1] = alpha / 3
                bytes[offset + 2] = alpha / 7
                bytes[offset + 3] = alpha
            }
        }
    }
    func image() -> CGImage {
        let bits = bgra ? CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.premultipliedFirst.rawValue
                        : CGImageAlphaInfo.premultipliedLast.rawValue
        return CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: row,
                       space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGBitmapInfo(rawValue: bits),
                       provider: CGDataProvider(data: source as CFData)!, decode: nil, shouldInterpolate: false,
                       intent: .defaultIntent)!
    }
    let first = SnapshotBitmap(width: width, height: height)!
    let second = SnapshotBitmap(width: width, height: height)!
    let cpu = SnapshotBitmap(width: width, height: height, useMetal: false)!
    precondition(first.metal != nil && second.metal != nil && cpu.metal == nil)
    let prior = first.render(image(), width: width, height: height, previous: nil)!
    // 同時跨過四像素、遮罩、SIMD 群組、執行緒群組與換列邊界。
    let changes = [0, 1, 3, 4, 31, 32, 33, 63, 64, 127, 128, 511, 512, width - 1, width, count - 2, count - 1]
        + Array(stride(from: 768, to: 896, by: 3))
    // 最後一個向量的填充刻意不同，不得計入畫面差異。
    let padding = (4 - count % 4) % 4 * 4
    if padding > 0 {
        memset(first.metal!.contents().advanced(by: count * 4), 0, padding)
        memset(second.metal!.contents().advanced(by: count * 4), 73, padding)
    }
    var expected = [UInt32](repeating: 0, count: (count + 31) / 32)
    for i in changes {
        let offset = (i / width) * row + (i % width) * 4
        source[offset] = 0
        source[offset + 1] = 0
        source[offset + 2] = 0
        source[offset + 3] = 255
        expected[i / 32] |= 1 << (i % 32)
    }
    let changed = image()
    let reference = cpu.render(changed, width: width, height: height, previous: nil)!
    let result = second.render(changed, width: width, height: height, previous: nil, comparison: first.metal)!
    precondition(result == reference && result != prior)
    let mask = UnsafeBufferPointer(start: second.changeMask!, count: expected.count)
    precondition(mask.elementsEqual(expected))
    let span = aos_web_mask_span(mask.baseAddress, UInt32(count))
    precondition(span.start == 0 && span.count == count)
    // 先將遮罩填滿，再傳入相同圖片。每個字都應改寫為零，兩張舊圖也都要保留。
    let usage = WebSnapshotUsage()
    let third = SnapshotBitmap(width: width, height: height, usage: usage)!
    memset(third.metal!.contents().advanced(by: third.capacity), 255, expected.count * 4)
    let same = third.render(changed, width: width, height: height, previous: nil, comparison: second.metal)!
    precondition(same == reference && aos_web_mask_span(third.changeMask!, UInt32(count)).count == 0)
    precondition(result == reference && prior != reference)
    // 以獨立的暫存驗證低頻探測沒有重建相同畫格。接著換圖須照常產生結果。
    let probe = SnapshotBitmap(width: width, height: height, usage: usage)!
    let still = probe.render(changed, width: width, height: height, previous: same, comparison: third.metal)
    precondition(still == nil && probe.changeSpan?.count == 0 && probe.changeMask != nil)
    let next = probe.render(changed, width: width, height: height, previous: prior, comparison: first.metal)
    precondition(next == reference && probe.changeSpan?.count == UInt32(count))
    let (counts, gpu) = usage.sample()
    precondition(counts.metalFrames == 3 && counts.metalFailures == 0)
    precondition(gpu.count == 3 && gpu.p95_us > 0 && gpu.max_us == gpu.p95_us)
    print("Metal 與 CPU 逐像素、位元遮罩及尾端核對通過", width, height, bgra ? "BGRA" : "RGBA", opaque ? "不透明" : "混合透明度")
}
// 成功但未提供有效硬體時間仍算一次成功；失敗不應計入計時。
let timed = WebSnapshotUsage()
timed.completedGPU(success: true, start: 0, end: 0)
timed.completedGPU(success: false, start: 1, end: 2)
let (totals, metrics) = timed.sample()
precondition(totals.metalFrames == 1 && totals.metalFailures == 1 && metrics.count == 0)
for bgra in [false, true] {
    for width in 1509...1512 {
        checkMetal(width: width, height: 947, bgra: bgra)
    }
    checkMetal(width: 1511, height: 947, bgra: bgra, opaque: true)
    checkMetal(width: 1920, height: 1200, bgra: bgra)
}

// 模擬四個靜止頁面，分別保留每頁的傳送基準，並使用不同像素偵測跨頁覆寫。
private extension SnapshotRenderer {
    @inline(never)
    func probe(_ image: CGImage, prior: Data, idle: Bool, contended: Bool = false) -> Data? {
        let update = prepare(image, width: image.width, height: image.height, prior: .raw(prior),
                             still: !prior.isEmpty, delta: true, spans: true, idle: idle)
        if case .idleContention? = update {
            precondition(contended)
            return nil
        }
        precondition(!contended)
        if case let .frame(frame, _, _) = update { return frame }
        return nil
    }
}

func checkSharing(_ width: Int, _ heights: [Int], usage: WebSnapshotUsage, pool: IdlePool) async {
    let renderers = heights.indices.map { _ in SnapshotRenderer(usage: usage, idlePool: pool) }
    func image(_ height: Int, gray: UInt8) -> CGImage {
        var bytes = Data(repeating: gray, count: width * height * 4)
        for i in stride(from: 3, to: bytes.count, by: 4) { bytes[i] = 255 }
        return CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: width*4,
                       space: CGColorSpace(name: CGColorSpace.sRGB)!,
                       bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.premultipliedLast.rawValue),
                       provider: CGDataProvider(data: bytes as CFData)!, decode: nil,
                       shouldInterpolate: false, intent: .defaultIntent)!
    }
    let images = heights.indices.map { image(heights[$0], gray: UInt8($0 + 10)) }
    var held = [Data]()
    for (i, renderer) in renderers.enumerated() {
        let first = await renderer.probe(images[i], prior: Data(), idle: false)!
        held.append(first)
        let same = await renderer.probe(images[i], prior: first, idle: false)
        precondition(same == nil)
    }
    let active = usage.current
    precondition(active.buffers == 8)
    for _ in 0..<4 {
        for i in renderers.indices {
            let same = await renderers[i].probe(images[i], prior: held[i], idle: true)
            precondition(same == nil)
        }
        precondition(usage.current.buffers == 5)
    }
    let shared = usage.current
    let capacities = heights.map { SnapshotBitmap.capacityFor(width: width, height: $0) }
    let largest = capacities.max()!
    let metal = width * heights.min()! >= WebSnapshotUsage.minimumMetalPixels
    let spareBytes = metal ? largest + largest / 32 : largest
    print("四頁快照配置", width, heights, active.bytes, shared.bytes)
    precondition(shared.bytes == active.bytes / 2 + spareBytes)
    if metal {
        precondition(shared.metalBytes == shared.bytes && shared.metalFrames == active.metalFrames + 16)
    } else {
        precondition(shared.metalBytes == 0)
    }
    let slot = pool.slot(for: largest)
    // 小視窗先探測時也要保留可供最大頁面使用的同一份暫存。
    weak var saved: SnapshotBitmap?
    slot.spare.withLockUnchecked { saved = $0 }
    precondition(saved?.capacity == largest)
    for i in renderers.indices.reversed() {
        let same = await renderers[i].probe(images[i], prior: held[i], idle: true)
        precondition(same == nil && slot.spare.withLockUnchecked { $0 === saved && saved != nil })
    }
    // 固定占住共用暫存，驗證別頁仍能獨立比對，競爭結束後收回額外配置。
    let release = DispatchSemaphore(value: 0)
    let finished = DispatchGroup()
    finished.enter()
    await withCheckedContinuation { (ready: CheckedContinuation<Void, Never>) in
        DispatchQueue.global().async {
            slot.spare.withLockUnchecked { spare in
                precondition(spare != nil)
                ready.resume()
                precondition(release.wait(timeout: .now() + 5) == .success)
            }
            finished.leave()
        }
    }
    let separate = await renderers[0].probe(images[0], prior: held[0], idle: true, contended: true)
    precondition(separate == nil && usage.current.buffers == 6)
    do {
        let urgent = await renderers[0].probe(image(heights[0], gray: 73), prior: held[0], idle: true)
        precondition(urgent?.first == 73 && urgent?.count == held[0].count)
    }
    release.signal()
    await withCheckedContinuation { ready in finished.notify(queue: .global()) { ready.resume() } }
    let merged = await renderers[0].probe(images[0], prior: held[0], idle: true)
    precondition(merged == nil && usage.current.buffers == 5)
    // 最小頁面借用大暫存後變更內容，只能回傳有效像素，不能夾帶上一頁的尾端。
    let small = heights.firstIndex(of: heights.min()!)!
    let changed = await renderers[small].probe(image(heights[small], gray: 37), prior: held[small], idle: true)!
    var expected = Data(repeating: 37, count: width * heights[small] * 4)
    for offset in stride(from: 3, to: expected.count, by: 4) { expected[offset] = 255 }
    precondition(changed == expected)
    // 同時更新，保留舊封包至下一輪完成。新畫格必須和對應頁面逐位元相等。
    let originals = held
    await withTaskGroup(of: Void.self) { group in
        for i in renderers.indices {
            group.addTask {
                let next = (i+1) % renderers.count
                let changed = await renderers[i].probe(images[next], prior: originals[i], idle: true)
                precondition(changed == originals[next])
                let again = await renderers[i].probe(images[i], prior: changed!, idle: false)
                precondition(again == originals[i] && changed == originals[next])
            }
        }
    }
    precondition(changed == expected)
    for i in originals.indices {
        precondition(originals[i].first == UInt8(i + 10) && originals[i].last == 255)
    }
    print("四頁靜止與同步更新通過", width, heights, active, shared)
}
let boundary = WebSnapshotUsage.minimumMetalPixels * 4
precondition(IdleSlot.group(for: boundary) != IdleSlot.group(for: boundary - 256 * 1024))
for (width, heights) in [(480, [320,320,320,320]), (1511, [947,947,947,947]),
                         (1024, [500,550,630,690]), (1536, [1121,1050,970,900])] {
    let usage = WebSnapshotUsage()
    let pool = IdlePool()
    await checkSharing(width, heights, usage: usage, pool: pool)
    withExtendedLifetime(pool) {
        precondition(usage.current.buffers == 0 && usage.current.bytes == 0)
    }
}
// 大視窗消失後，小視窗可以收回同組內多留的容量。有其他大視窗時不能縮小。
private func checkIdleResize(_ width: Int, _ height: Int, _ largeHeight: Int) async {
    let usage = WebSnapshotUsage(), pool = IdlePool()
    let page = SnapshotRenderer(usage: usage, idlePool: pool)
    let small = SnapshotBitmap.capacityFor(width: width, height: height)
    let large = SnapshotBitmap.capacityFor(width: width, height: largeHeight)
    let slot = pool.slot(for: small)
    precondition(small < large && slot === pool.slot(for: large))
    var bigger = (0..<2).map { _ in IdleSlot.Client(slot, capacity: large) }
    let source = Data(repeating: 255, count: width * height * 4)
    let image = CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32,
                        bytesPerRow: width*4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                        bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.premultipliedLast.rawValue),
                        provider: CGDataProvider(data: source as CFData)!, decode: nil,
                        shouldInterpolate: false, intent: .defaultIntent)!
    weak var original: SnapshotBitmap?
    slot.spare.withLockUnchecked {
        $0 = SnapshotBitmap(width: width, height: largeHeight, usage: usage)
        original = $0
    }
    for step in 0..<4 {
        if step == 1 || step == 2 { bigger.removeLast() }
        let result = await page.prepare(image, width: width, height: height, prior: .raw(source),
                                        still: true, delta: true, spans: true, idle: true, pack: true)
        if case .frame? = result { preconditionFailure("縮小暫存不應重送畫面") }
        slot.spare.withLockUnchecked { spare in
            precondition(spare?.capacity == (step < 2 ? large : small))
            if step < 2 { precondition(spare === original) } else { precondition(original == nil) }
        }
    }
    precondition(usage.current.buffers == 1)
    print("保留其他視窗所需的容量，離開後縮減共用暫存", large, small)
}
await checkIdleResize(640, 480, 680)
await checkIdleResize(1536, 900, 1080)

// 將四個已送達的畫面換成靜止格式。保留一份獨立參考圖，檢查差分與舊封包。
private func checkPacked(_ width: Int, _ height: Int, blueFirst: Bool, metal: Bool) async {
    let count = width * height, usage = WebSnapshotUsage(), pool = IdlePool()
    let pages = (0..<4).map { _ in SnapshotRenderer(useMetal: metal, usage: usage, idlePool: pool) }
    let options = blueFirst ? CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.premultipliedFirst.rawValue
                            : CGImageAlphaInfo.premultipliedLast.rawValue
    func image(_ n: Int, changed: Bool = false, dense: Bool = false) -> CGImage {
        var pixels = [UInt32](repeating: 0xff205080 + UInt32(n), count: count)
        // 混合透明度、短游程、同色區和尾組。混合部分約占全頁八分之一。
        for k in stride(from: 0, to: count, by: dense ? 1 : 128) {
            // 高細節圖的每個像素都不同，避免把週期性紋理當成不可縮減的照片。
            pixels[k] = dense ? 0xff000000 | UInt32(k) : 0x80201000 | UInt32(k % 127)
        }
        if changed {
            for i in [0,15,16,31,32,33,count-17,count-1] { pixels[i] ^= 0x10100 }
        }
        return CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: width*4,
                       space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGBitmapInfo(rawValue: options),
                       provider: CGDataProvider(data: pixels.withUnsafeBytes { Data($0) } as CFData)!,
                       decode: nil, shouldInterpolate: false, intent: .defaultIntent)!
    }
    let images = pages.indices.map { image($0) }
    var held = [SnapshotBase]()
    for (i,page) in pages.enumerated() {
        let first = await page.render(images[i], width: width, height: height, previous: nil)!
        held.append(.raw(first))
        _ = await page.prepare(images[i], width: width, height: height, prior: .raw(first),
                               still: true, delta: true, spans: true, idle: true)
    }
    let before = usage.current
    precondition(before.buffers == pages.count + 1)
    for (i,page) in pages.enumerated() {
        let packed = await page.prepare(images[i], width: width, height: height, prior: held[i],
                                        still: true, delta: true, spans: true, idle: true, pack: true)
        guard case let .compactBaseline(.packed(data))? = packed else { preconditionFailure("無法縮減基準") }
        held[i] = .packed(data)
    }
    let after = usage.current
    precondition(after.buffers == before.buffers && after.bytes < before.bytes / 2)
    precondition(after.metalBytes == (metal ? after.bytes : 0))
    precondition(after.packedCount == pages.count && after.originalBytes == count * 4 * pages.count)
    precondition(after.packedBytes <= after.originalBytes * 3 / 4 && after.packedBytes < after.bytes)
    precondition(after.reusedBytes > 0 && after.reusedBytes % 64 == 0)
    print("靜止原圖、索引與原色、重用原色位元組", after.originalBytes, after.packedBytes, after.reusedBytes)
    print("四頁靜止基準",width,height,blueFirst ? "BGRA" : "RGBA",metal ? "Metal" : "CPU",before.bytes,after.bytes)
    for (i,page) in pages.enumerated() {
        let same = await page.prepare(images[i], width: width, height: height, prior: held[i],
                                      still: true, delta: true, spans: true, idle: true, pack: true)
        if case .frame? = same { preconditionFailure("重送重複畫格") }
    }
    precondition(usage.current.buffers == before.buffers && usage.current.bytes == after.bytes)
    if metal { precondition(usage.current.metalFrames == after.metalFrames+4 && usage.current.metalFailures == 0) }
    for (i,page) in pages.enumerated() {
        let next = image(i, changed: true)
        let control = SnapshotRenderer(useMetal: false)
        let ref = await control.render(images[i],width:width,height:height,previous:nil)!
        let raw = await control.prepare(next,width:width,height:height,prior:.raw(ref),
                                        still:false,delta:true,spans:true)
        let changed = await page.prepare(next,width:width,height:height,prior:held[i],
                                         still:i%2==0,delta:true,spans:true,idle:i%2==0)
        guard case let .frame(pixels,kind,patch)? = changed,
              case let .frame(expect,_,_)? = raw else { preconditionFailure("漏掉變動") }
        precondition(pixels == expect && kind == WEB_FRAME | WEB_RAW_SPANS_FLAG)
        var restored = ref
        let status = restored.withUnsafeMutableBytes { dst in
            patch.withUnsafeBytes { src in
                web_apply_raw_spans(dst.bindMemory(to: UInt32.self).baseAddress, UInt32(count),
                                    src.bindMemory(to: UInt32.self).baseAddress, UInt32(patch.count / 4), nil)
            }
        }
        precondition(status == WEB_SPANS_CHANGED && restored == expect)
    }
    let dense = await pages[0].render(image(0, dense: true), width: width, height: height, previous: nil)!
    precondition(IdlePixels(dense, device: nil, usage: usage) == nil)
    held.removeAll()
    let cleared = usage.current
    precondition(cleared.packedCount == 0 && cleared.originalBytes == 0 &&
                 cleared.packedBytes == 0 && cleared.reusedBytes == 0)
    print("靜止後喚醒、差分還原、未滿一組的尾端與複雜圖像保留原圖通過")
}
for blue in [true,false] {
    await checkPacked(960,703,blueFirst:blue,metal:false)
    await checkPacked(1511,947,blueFirst:blue,metal:true)
}
SWIFT
} > "$work/main.swift"
xcrun swiftc -O -module-cache-path "$work/cache" -import-objc-header Native/SwiftBridge.h \
    "$work/main.swift" -o "$work/snapshot"
"$work/snapshot"

if [ "${1:-}" = --webkit ]; then
    # 只排除相依於桌布服務的外層容器，保留正式 WebKit、傳輸及差分處理。
    sed '/^final class GuestWebViewHost {/,/^@MainActor$/d' Sources/GuestWebViewHost.swift > "$work/delivery.swift"
    # 保留正式的 Matter 頁面呼叫，不引入整個本機工具視窗。
    sed -n '/^struct LocalToolFailure:/,/^}/p; /^actor LocalToolRunner {/,/^    func inventory(/{ /^    func inventory(/!p; }; /^    func matterPage(/,/^    }$/p' \
        Sources/LocalToolsWindow.swift >> "$work/delivery.swift"
    echo '}' >> "$work/delivery.swift"
    cat Scripts/web-delivery-smoke.swift >> "$work/delivery.swift"
    xcrun swiftc -O -module-cache-path "$work/cache" -import-objc-header Native/SwiftBridge.h \
        "$work/delivery.swift" -o "$work/delivery"
    "$work/delivery"
fi
