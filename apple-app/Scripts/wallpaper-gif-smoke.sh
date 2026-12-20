#!/bin/sh
# 使用正式 GIF 播放器、SVG 畫格傳送與 Metal 信箱，僅以本機 socket 接收端代替客體。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/aos-gif.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
{
    echo '#import <Metal/Metal.h>'
    sed -n '/^@interface AOSWallpaperMailbox /,/^void aos_wallpaper_end(/p' Native/iPadGraphics.m
    sed -n '/^void aos_wallpaper_end(/,/^}/p' Native/iPadGraphics.m | tail -n +2
    cat <<'OBJC'
uint32_t read_pixel(void *handle, uint32_t ticket) {
    AOSWallpaperMailbox *box = (__bridge AOSWallpaperMailbox *)handle;
    @synchronized (box) {
        if (box.ticket != ticket || !box.pending) abort();
        uint32_t pixel = *(const uint32_t *)box.pending.contents;
        box.pending = nil;
        box.acceptedTicket = ticket;
        return pixel;
    }
}
OBJC
} >"$work/mailbox.m"
xcrun clang -target "$(uname -m)-apple-macos14" -fobjc-arc -c "$work/mailbox.m" -o "$work/mailbox.o"
printf '#include "%s/Native/SwiftBridge.h"\nuint32_t read_pixel(void *, uint32_t);\n' "$PWD" >"$work/bridge.h"
{
    sed '/^@MainActor$/,$d; s/deinit { Darwin.close(fd) }/deinit { Darwin.close(fd); released.signal() }/; /guard let (frame, end) = timeline.sample/i\
            samples.withLock { $0 += 1 }
' "${1:-Sources/GuestWallpaper.swift}"
    echo '#endif'
    cat <<'SWIFT'
let samples = OSAllocatedUnfairLock(initialState: 0)
let cacheReady = OSAllocatedUnfairLock(initialState: false)
let released = DispatchSemaphore(value: 0)
let baseline = CommandLine.arguments.count > 2
func fixture(_ colors: [UInt32], delay: Double = 0.08) -> URL {
    let url = URL(fileURLWithPath: CommandLine.arguments[1]).appendingPathComponent("frames.gif")
    let dest = CGImageDestinationCreateWithURL(url as CFURL, "com.compuserve.gif" as CFString, colors.count, nil)!
    for color in colors {
        var pixels = [UInt32](repeating: color, count: 64)
        let image = pixels.withUnsafeMutableBytes {
            CGContext(data:$0.baseAddress,width:8,height:8,bitsPerComponent:8,bytesPerRow:32,
                      space:CGColorSpace(name: CGColorSpace.sRGB)!,
                      bitmapInfo:CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.premultipliedFirst.rawValue)!.makeImage()!
        }
        CGImageDestinationAddImage(dest,image,[kCGImagePropertyGIFDictionary:[kCGImagePropertyGIFDelayTime:delay]] as CFDictionary)
    }
    precondition(CGImageDestinationFinalize(dest))
    precondition(CGImageSourceGetCount(CGImageSourceCreateWithURL(url as CFURL,nil)!) == colors.count)
    return url
}

func check(shared: Bool, delta: Bool, still: Bool, large: Bool = false) {
    let red: UInt32 = 0xffff0000, blue: UInt32 = 0xff0000ff
    let loop = [red,red,blue,blue,blue,red]
    // 12 張 640 × 360 的 BGRA 畫格超過 8 MiB，必須持續解碼。
    let colors = still ? Array(repeating:red,count:4) : (large ? loop + loop : loop)
    let width = large ? 640 : 8, height = large ? 360 : 8
    let url = fixture(colors)
    let mailbox = AppleWallpaperMailbox()!
    let stream = shared ? AppleWallpaperStream(mailbox) : nil
    var fds = [Int32](repeating:-1,count:2)
    precondition(socketpair(AF_UNIX,SOCK_STREAM,0,&fds)==0)
    let readFD = fds[0], writeFD = fds[1]
    precondition(GuestWallpaper.prepareSocket(writeFD))
    let group = DispatchGroup()
    samples.withLock { $0=0 }
    cacheReady.withLock { $0=false }
    DispatchQueue.global().async(group:group) {
        let frames = WallpaperFrames(writeFD,width:width,height:height,fill:true,delta:delta,stream:stream)
        frames.playGIF(url)
    }
    func receive(_ words: Int) -> [UInt32] {
        var buffer = [UInt32](repeating:0,count:words)
        buffer.withUnsafeMutableBytes {
            precondition(recv(readFD,$0.baseAddress!,$0.count,MSG_WAITALL)==$0.count)
        }
        return buffer
    }
    var seen = [UInt32](), times = [Double]()
    let start = ProcessInfo.processInfo.systemUptime
    while true {
        var p = pollfd(fd:readFD,events:Int16(POLLIN),revents:0)
        let remaining = (times.first ?? start) + (still ? 1.0 : 1.24) - ProcessInfo.processInfo.systemUptime
        if remaining <= 0 || poll(&p,1,Int32(ceil(remaining*1000))) <= 0 { break }
        let header = receive(4)
        let pixel: UInt32
        if shared {
            precondition(header[0] == MEDIA_WALLPAPER_SHARE)
            pixel = read_pixel(mailbox.handle,header[3])
            var ack = UInt8(MEDIA_WALLPAPER_ACK)
            precondition(write(readFD,&ack,1)==1)
        } else {
            precondition(header[0] == MEDIA_FRAME)
            let pixels = receive(width * height)
            precondition(pixels.allSatisfy { $0 == pixels[0] })
            pixel = pixels[0]
        }
        times.append(ProcessInfo.processInfo.systemUptime)
        seen.append(pixel)
    }
    if still && !baseline {
        precondition(group.wait(timeout:.now()) == .success)
        precondition(released.wait(timeout:.now()) == .timedOut)
    }
    Darwin.close(readFD)
    precondition(released.wait(timeout:.now()+2) == .success)
    precondition(group.wait(timeout:.now()+2) == .success)
    let count = samples.withLock { $0 }
    print(shared ? "Metal" : delta ? "差異" : "完整",still ? "靜止" : large ? "超過快取上限" : "循環","取樣",count,"送出",seen.count,"時間",times.map { Int(($0-times[0])*1000) })
    fflush(stdout)
    if baseline { return }
    precondition(cacheReady.withLock { $0 } == !large)
    precondition(seen == (still ? [red] : [red,blue,red,blue,red,blue]))
    precondition(count <= (still ? 4 : large ? 16 : 12))
    if !still {
        for (time,expected) in zip(times,[0,0.16,0.4,0.64,0.88,1.12]) {
            precondition(abs(time-times[0]-expected)<0.055)
        }
    }
}
for mode in [(true,false),(false,true),(false,false)] {
    for still in [true,false] { check(shared:mode.0,delta:mode.1,still:still) }
    if !baseline { check(shared:mode.0,delta:mode.1,still:false,large:true) }
}
SWIFT
    if [ "$#" -eq 0 ]; then
        cat <<'SWIFT'
private enum LastReply: String, CaseIterable {
    case disconnect = "斷線", invalid = "無效確認", premature = "未接收就確認"
}
private extension WallpaperFrames {
    // 模擬每次都重繪整張。核對客體重建的像素，並檢查實際的陣列位址是否輪替或共用。
    static func checkTransfer(delta: Bool, cached: Bool) {
        let width = 517
        var fds = [Int32](repeating: -1, count: 2)
        precondition(socketpair(AF_UNIX, SOCK_STREAM, 0, &fds) == 0)
        let receiver = fds[0]
        defer { Darwin.close(receiver) }
        precondition(GuestWallpaper.prepareSocket(fds[1]))
        let frames = WallpaperFrames(fds[1], width: width, height: 1, fill: true, delta: delta)
        func receive(_ length: Int) -> [UInt32] {
            var result = [UInt32](repeating: 0, count: length)
            result.withUnsafeMutableBytes {
                precondition(recv(receiver, $0.baseAddress, $0.count, MSG_WAITALL) == $0.count)
            }
            return result
        }
        func address(_ a: [UInt8]) -> UInt { a.withUnsafeBytes { UInt(bitPattern: $0.baseAddress!) } }
        var guest = [UInt32](repeating: 0, count: width)
        var expected = guest
        var slots = Set<UInt>()
        for span in [0..<width, 0..<1, 516..<517, 127..<130, 9..<511, 0..<width] {
            for i in span { expected[i] &+= 1 }
            let pixels = expected.withUnsafeBytes { Array($0) }
            let before: UInt
            if cached {
                before = address(pixels)
                precondition(frames.publishCached(pixels) == .changed)
                precondition(frames.publishCached(pixels) == .unchanged)
            } else {
                func redraw() {
                    frames.bytes.withUnsafeMutableBytes { dest in pixels.withUnsafeBytes { dest.copyMemory(from: $0) } }
                }
                redraw()
                before = address(frames.bytes)
                precondition(frames.publish(deduplicate: true) == .changed)
                redraw()
                precondition(frames.publish(deduplicate: true) == .unchanged)
                slots.insert(before)
                precondition(address(frames.bytes) != before)
            }
            precondition(before == address(frames.previous))
            let header = receive(4)
            if delta && span.count < width {
                precondition(header == [UInt32(MEDIA_WALLPAPER_PATCH), UInt32(span.lowerBound), UInt32(span.count), 0])
                guest.replaceSubrange(span, with: receive(span.count))
            } else {
                precondition(header == [UInt32(MEDIA_FRAME), UInt32(width), 1, 0])
                guest = receive(width)
            }
            precondition(guest == expected)
        }
        if !cached { precondition(slots.count == 2) }
        frames.stop()
        let last = frames.previous
        let blank = [UInt8](repeating: 0, count: width * 4)
        frames.bytes = blank
        precondition((cached ? frames.publishCached(blank) : frames.publish(deduplicate: true)) == .closed)
        precondition(frames.previous == last)
        print(delta ? "差異" : "完整", cached ? "共用快取" : "兩格輪替", "首尾像素、跨區段、重複格與傳送失敗通過")
    }

    static func checkBitmap(_ reply: LastReply) {
        let width = 17, height = 9, size = width * height * 4
        var fds = [Int32](repeating: -1, count: 2)
        precondition(socketpair(AF_UNIX, SOCK_STREAM, 0, &fds) == 0)
        let receiver = fds[0], sender = fds[1]
        defer { Darwin.close(receiver) }
        precondition(GuestWallpaper.prepareSocket(sender))
        let mailbox = AppleWallpaperMailbox()!
        let frames = WallpaperFrames(sender, width: width, height: height, fill: true, delta: true,
                                     stream: AppleWallpaperStream(mailbox))
        let group = DispatchGroup()
        DispatchQueue.global().async(group: group) {
            let info = CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.premultipliedFirst.rawValue
            let context = CGContext(data: nil, width: width, height: height, bitsPerComponent: 8,
                                    bytesPerRow: width * 4, space: frames.colorSpace, bitmapInfo: info)!
            var reference = [UInt8](repeating: 0, count: size)
            var slots = [ObjectIdentifier]()
            for index in 0...8 {
                // 半透明底圖，只有最後一個像素變動。
                context.clear(frames.area)
                context.setFillColor(red: 1, green: 0, blue: 0, alpha: 0.5)
                context.fill(frames.area)
                context.setFillColor(red: 0, green: 0, blue: CGFloat(index % 2), alpha: 1)
                context.fill(CGRect(x: width - 1, y: 0, width: 1, height: 1))
                let image = context.makeImage()!
                let result = frames.publishSVG(image)
                if index == 8 { precondition(result == .closed); return }
                precondition(result == .changed && frames.bytes.isEmpty && frames.previous.isEmpty)
                let last = frames.lastBitmap!
                reference.withUnsafeMutableBytes {
                    precondition(frames.renderBitmap(image, in: frames.area, at: $0.baseAddress))
                    precondition(memcmp(last.contents(), $0.baseAddress!, size) == 0)
                }
                if index < 2 { slots.append(ObjectIdentifier(last)) }
                else { precondition(ObjectIdentifier(last) == slots[index % 2]) }
                precondition(frames.publishSVG(image) == .unchanged)
                precondition(frames.bitmapBuffers.count == 2)
            }
        }
        for index in 0...8 {
            var p = pollfd(fd: receiver, events: Int16(POLLIN), revents: 0)
            precondition(poll(&p, 1, 2000) == 1)
            var words = [UInt32](repeating: 0, count: 4)
            words.withUnsafeMutableBytes {
                precondition(recv(receiver, $0.baseAddress, $0.count, MSG_WAITALL) == 16)
            }
            precondition(words[0] == MEDIA_WALLPAPER_SHARE && words[1] == width && words[2] == height)
            if index != 8 || reply != .premature { _ = read_pixel(mailbox.handle, words[3]) }
            if index == 8 && reply == .disconnect { shutdown(receiver, SHUT_RDWR); break }
            var ack = index == 8 && reply == .invalid ? UInt8(0) : UInt8(MEDIA_WALLPAPER_ACK)
            precondition(write(receiver, &ack, 1) == 1)
        }
        precondition(group.wait(timeout: .now() + 2) == .success)
        print("SVG 透明混合、單像素變動、去重、兩格輪替與", reply.rawValue, "通過")
    }

    static func checkTimeline() {
        let url = fixture(Array(repeating:0xffff0000,count:70), delay:0.1)
        var timeline = GIFTimeline(url)!
        _ = timeline.sample(at:6.95,alive:{ true })
        // 跳格比對不能推斷中間畫格相同。
        timeline.recordDuplicate(65,after:61)
        precondition(timeline.hold(frame:61,end:6.2).last == 61)
        for i in [63,64,65,65,69,0,1] { timeline.recordDuplicate(i,after:(i+69)%70) }
        let mid = timeline.hold(frame:62,end:6.3)
        let wrap = timeline.hold(frame:68,end:6.9)
        precondition(mid.last == 65 && abs(mid.until-6.6)<0.001)
        precondition(wrap.last == 1 && abs(wrap.until-7.2)<0.001)
        for i in 2...66 { timeline.recordDuplicate(i,after:i-1) }
        precondition(timeline.hold(frame:66,end:6.7).until.isFinite)
        timeline.recordDuplicate(67,after:66)
        precondition(timeline.hold(frame:66,end:6.7).until.isInfinite)
        print("跨 64 格、首尾相接、重複紀錄與跳格保護通過")
    }
}
WallpaperFrames.checkTimeline()
for delta in [false, true] {
    for cached in [false, true] { WallpaperFrames.checkTransfer(delta: delta, cached: cached) }
}
for reply in LastReply.allCases { WallpaperFrames.checkBitmap(reply) }
SWIFT
    fi
} >"$work/main.swift"
if [ "$#" -eq 0 ]; then
    # 直接觀察播放迴圈，確認整輪都有資料才釋放來源，後續循環持續使用已快取畫格。
    sed -i '' '/let hold = timeline.hold(frame: frame, end: end)/i\
            precondition(missing == cache.filter { $0 == nil }.count)\
            precondition((timeline.source == nil) == (cacheLoop && missing == 0))\
            if cacheLoop && missing == 0 {\
                precondition(bytes.isEmpty && bitmapBuffers.isEmpty)\
                cacheReady.withLock { $0 = true }\
            }
' "$work/main.swift"
fi
xcrun swiftc -target "$(uname -m)-apple-macos14" -O -import-objc-header "$work/bridge.h" "$work/main.swift" "$work/mailbox.o" -o "$work/check"
"$work/check" "$work" "$@"
