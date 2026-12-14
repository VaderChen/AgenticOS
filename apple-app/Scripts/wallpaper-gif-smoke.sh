#!/bin/sh
# 使用正式 GIF 播放器與 Metal 信箱，僅以本機 socket 接收端代替客體。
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

func check(shared: Bool, delta: Bool, still: Bool) {
    let red: UInt32 = 0xffff0000, blue: UInt32 = 0xff0000ff
    let colors = still ? Array(repeating:red,count:4) : [red,red,blue,blue,blue,red]
    let url = fixture(colors)
    let mailbox = AppleWallpaperMailbox()!
    let stream = shared ? AppleWallpaperStream(mailbox) : nil
    var fds = [Int32](repeating:-1,count:2)
    precondition(socketpair(AF_UNIX,SOCK_STREAM,0,&fds)==0)
    let readFD = fds[0], writeFD = fds[1]
    precondition(GuestWallpaper.prepareSocket(writeFD))
    let group = DispatchGroup()
    samples.withLock { $0=0 }
    DispatchQueue.global().async(group:group) {
        let frames = WallpaperFrames(writeFD,width:8,height:8,fill:true,delta:delta,stream:stream)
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
            let pixels = receive(64)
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
    print(shared ? "Metal" : delta ? "差異" : "完整",still ? "靜止" : "循環","取樣",count,"送出",seen.count,"時間",times.map { Int(($0-times[0])*1000) })
    fflush(stdout)
    if baseline { return }
    precondition(seen == (still ? [red] : [red,blue,red,blue,red,blue]))
    precondition(count <= (still ? 4 : 12))
    if !still {
        for (time,expected) in zip(times,[0,0.16,0.4,0.64,0.88,1.12]) {
            precondition(abs(time-times[0]-expected)<0.055)
        }
    }
}
for mode in [(true,false),(false,true),(false,false)] {
    for still in [true,false] { check(shared:mode.0,delta:mode.1,still:still) }
}
SWIFT
    if [ "$#" -eq 0 ]; then
        cat <<'SWIFT'
private extension WallpaperFrames {
    static func checkTimeline() {
        let url = fixture(Array(repeating:0xffff0000,count:70), delay:0.1)
        let source = CGImageSourceCreateWithURL(url as CFURL,nil)!
        var timeline = GIFTimeline(source,count:70)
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
SWIFT
    fi
} >"$work/main.swift"
xcrun swiftc -target "$(uname -m)-apple-macos14" -O -import-objc-header "$work/bridge.h" "$work/main.swift" "$work/mailbox.o" -o "$work/check"
"$work/check" "$work" "$@"
