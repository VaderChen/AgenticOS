#!/bin/sh
# 只替換遠端網頁載入，避免測試使用 Netflix 帳號或觸發鑰匙圈。
set -eu
if [ -n "${1:-}" ]; then
    bundle=$(cd "$1/Contents" && pwd -P)
    test -x "$bundle/Helpers/ffmpeg"
    export PATH="$bundle/Helpers:$PATH"
    export AGENTICOS_MEDIA_PROBE="$bundle/Helpers/ffmpeg"
fi
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-embedded.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
sed -n '3,/^#endif$/p' Sources/DesktopWorkspace.swift | sed '/^#endif$/d; /let player = AVPlayer(playerItem:item)/a\
        player.isMuted = true
 /web.load(URLRequest(url: service.homepage/d' >"$work/test.swift"
if grep -q 'web.load(' "$work/test.swift"; then exit 1; fi
cat >>"$work/test.swift" <<'SWIFT'
import UniformTypeIdentifiers
struct DesktopInstallation { let guestRoot: URL; var directory: URL { guestRoot } }
@MainActor final class DesktopCanvas: NSView {
    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { true }
    var panelRect: CGRect { bounds }
}
struct DesktopVolumes { var grants: [(mountPath:String,url:URL,disconnecting:Bool)] }
@main struct Probe {
    @MainActor static func main() async throws {
        _ = NSApplication.shared
        if let expected = ProcessInfo.processInfo.environment["AGENTICOS_MEDIA_PROBE"] {
            let helper = Bundle.main.bundleURL.appendingPathComponent("Contents/Helpers/ffmpeg")
            precondition(helper.resolvingSymlinksInPath() == URL(fileURLWithPath: expected).resolvingSymlinksInPath())
            precondition(FileManager.default.isExecutableFile(atPath: helper.path))
            print("使用 App 隨附的 FFmpeg")
        }
        let canvas = DesktopCanvas(frame:CGRect(x:0,y:0,width:800,height:600))
        let window = NSWindow(contentRect:canvas.bounds, styleMask:.borderless, backing:.buffered, defer:false)
        window.contentView = canvas
        let host = DesktopMediaSurface()
        host.canvas = canvas
        func receive(_ text:String) {
            host.receive(text,
                installation:DesktopInstallation(guestRoot:URL(fileURLWithPath:CommandLine.arguments[1])),
                volumes:DesktopVolumes(grants:[]))
        }
        let root = URL(fileURLWithPath:CommandLine.arguments[1])
        let session = StreamingSession(root:root)
        await session.ready()
        let cookie = HTTPCookie(properties:[.name:"Test",.value:"test-only",.domain:".netflix.com",
            .secure:"TRUE",.path:"/",.expires:Date().addingTimeInterval(3600),HTTPCookiePropertyKey("HttpOnly"):"TRUE"])!
        await session.store.httpCookieStore.setCookie(cookie)
        await session.save()
        let spotify = StreamingSession(root:root, service:.spotify)
        await spotify.ready()
        let separate = await spotify.store.httpCookieStore.allCookies()
        precondition(separate.isEmpty && spotify.service.accepts("accounts.spotify.com"))
        precondition(!spotify.service.accepts("netflix.com") && !spotify.service.accepts("notspotify.com"))
        let restored = StreamingSession(root:root)
        await restored.ready()
        let saved = await restored.store.httpCookieStore.allCookies()
        precondition(saved.count == 1 && saved[0].value == "test-only" && saved[0].isHTTPOnly)
        await withCheckedContinuation { done in restored.store.httpCookieStore.delete(saved[0]) { done.resume() } }
        await restored.save()
        let logout = StreamingSession(root:root)
        await logout.ready()
        let empty = await logout.store.httpCookieStore.allCookies()
        precondition(empty.isEmpty)
        print("登入狀態還原與登出清除通過")
        receive("spotify")
        receive("rect 50 80 600 360 800 600")
        guard let web = canvas.subviews.first?.subviews.first as? WKWebView else { fatalError("缺少內嵌網頁") }
        precondition(web.window === window && web.superview?.frame == CGRect(x:50,y:80,width:600,height:360))
        precondition(canvas.hitTest(NSPoint(x:60,y:550)) === canvas)
        precondition(!web.configuration.websiteDataStore.isPersistent)
        let key = host.webCryptoKey(web)
        precondition(key?.count == 16 && key == host.webCryptoKey(web))
        receive("rect 50 80 600 360 800 600 400 100 250 160 500 140 120 90")
        precondition(canvas.hitTest(NSPoint(x:540,y:420)) === canvas)
        precondition(canvas.hitTest(NSPoint(x:140,y:420)) !== canvas)
        precondition(web.superview?.layer?.mask != nil && !web.isHidden)
        receive("hide")
        precondition(web.isHidden)
        receive("rect 80 100 400 300 800 600")
        precondition(!web.isHidden && web.superview?.frame == CGRect(x:80,y:100,width:400,height:300))
        receive("close")
        precondition(canvas.subviews.isEmpty && web.window == nil)
        receive("spotify")
        receive("rect 50 80 600 360 800 600")
        let next = canvas.subviews.first!.subviews.first as! WKWebView
        precondition(host.webCryptoKey(next) != key && next.superview?.layer?.mask == nil)
        host.closeAll()
        if CommandLine.arguments.count > 2 {
            var events = [String]()
            var timeline = ""
            host.timelineReport = { timeline = $0 }
            host.audioReport = { events.append($0) }
            for (index, name) in ["music A.flac","music B.mp3","movie.mkv","轉碼.mkv"].enumerated() {
                if index < 2 {
                    let check = MediaConversion()
                    defer { check.cancel() }
                    let decoded = try await check.prepare(root.appendingPathComponent(name))
                    precondition(decoded.pathExtension == "caf",name)
                    let original = root.appendingPathComponent(name)
                    let cached = try await check.localCopy(original)
                    let bytes = try Data(contentsOf:cached)
                    let reference = try Data(contentsOf:original)
                    precondition(cached != original && bytes == reference)
                }
                receive("file \(index) /\(name)")
                receive("rect 50 80 600 360 800 600")
                var signal = false, video = false, switched = false, pauseChecked = false
                for step in 0..<220 {
                    try await Task.sleep(nanoseconds:100_000_000)
                    if let view = canvas.subviews.first?.subviews.first as? AVPlayerView {
                        precondition(view.controlsStyle == .inline)
                        if index == 1, !pauseChecked, let player=view.player, player.currentTime().seconds > 1 {
                            precondition(timeline.hasPrefix("timeline 1 0 2 ") && timeline.hasSuffix(" 1"))
                            receive("control 0 1 pause")
                            precondition(player.rate > 0)
                            player.pause()
                            let position=player.currentTime().seconds
                            try await Task.sleep(nanoseconds:4_000_000_000)
                            precondition(player.rate == 0 && abs(player.currentTime().seconds-position)<0.1)
                            pauseChecked = true
                            precondition(timeline.hasPrefix("timeline 1 0 3 "))
                            receive("control 1 1 pause")
                            precondition(timeline.hasPrefix("timeline 1 1 3 "))
                            receive("control 1 2 seek 999999")
                            precondition(timeline.hasPrefix("timeline 1 1 3 "))
                            for (serial,action,target) in [(2,"seek 3000",3.0),(3,"back 2000",1.0),(4,"forward 500",1.5)] {
                                receive("control 1 \(serial) \(action)")
                                for _ in 0..<50 {
                                    if timeline.hasPrefix("timeline 1 \(serial) 3 ") { break }
                                    try await Task.sleep(nanoseconds:20_000_000)
                                }
                                precondition(timeline.hasPrefix("timeline 1 \(serial) 3 "))
                                precondition(abs(player.currentTime().seconds-target)<0.05 && player.rate == 0)
                            }
                            // 同一輪主執行緒連續跳轉，最後的暫停不能提前確認舊位置。
                            receive("control 1 5 seek 3500")
                            receive("control 1 6 forward 750")
                            receive("control 1 7 back 250")
                            receive("control 1 8 resume")
                            receive("control 1 9 pause")
                            precondition(timeline.hasPrefix("timeline 1 4 3 "), "跳轉完成前回報了暫停位置")
                            for _ in 0..<100 {
                                if timeline.hasPrefix("timeline 1 9 3 ") { break }
                                try await Task.sleep(nanoseconds:20_000_000)
                            }
                            precondition(timeline.hasPrefix("timeline 1 9 3 "))
                            let positionMS = Int(timeline.split(separator:" ")[4])!
                            precondition(abs(positionMS-4000)<50 && player.rate == 0)
                            print("連續跳轉及暫停確認",timeline)
                            receive("control 1 10 resume")
                            receive("control 1 1 pause")
                            precondition(player.rate > 0 && timeline.hasPrefix("timeline 1 10 "))
                        }
                        if index < 2 {
                            precondition((view.player?.currentItem?.asset as? AVURLAsset)?.url.pathExtension == "caf")
                            if step.isMultiple(of:3) { receive("hide") }
                            receive("rect 50 80 \(550 + step % 40) 360 800 600 160 140 65 80")
                            precondition(view.frame.height == 350)
                        }
                        if let spectrum = view.contentOverlayView?.subviews.compactMap({ $0 as? MusicSpectrum }).first {
                            if !switched, let control = view.subviews.compactMap({ $0 as? NSSegmentedControl }).first {
                                let center = control.convert(NSPoint(x:control.bounds.midX,y:control.bounds.midY),to:view.superview)
                                let hit = view.hitTest(center)
                                precondition(hit === control || hit?.isDescendant(of:control) == true)
                                switched = true
                                precondition(control.segmentCount == 4)
                                precondition(control.effectiveAppearance.bestMatch(from:[.aqua,.darkAqua]) == .darkAqua)
                                for mode in 0...3 {
                                    control.selectedSegment = mode
                                    precondition(control.sendAction(control.action,to:control.target))
                                    precondition(UserDefaults.standard.integer(forKey:"AgenticOS.MusicVisual") == mode)
                                }
                                let original = root.appendingPathComponent(name)
                                if FileManager.default.fileExists(atPath:original.path) { try FileManager.default.removeItem(at:original) }
                            }
                            signal = signal || spectrum.samples.snapshot().contains { abs($0) > 0.001 }
                        }
                        video = video || view.isReadyForDisplay
                    }
                    if events.contains("ended \(index)") { break }
                }
                if index == 1 { precondition(pauseChecked) }
                print(name,events,signal,video)
                precondition(events == ["ended \(index)"] && (index < 2 ? signal && switched : video))
                events.removeAll()
                receive("close")
            }
            // 使用同一個票號重開，上一個項目的延遲通知仍須被忽略。
            var previous: AVPlayerItem?
            for _ in 0..<2 {
                receive("file 77 /movie.mkv")
                receive("rect 50 80 600 360 800 600")
                var playing: AVPlayerItem?
                for _ in 0..<100 {
                    try await Task.sleep(nanoseconds:50_000_000)
                    if let view = canvas.subviews.first?.subviews.first as? AVPlayerView,
                       let item = view.player?.currentItem, item.status == .readyToPlay {
                        playing = item
                        break
                    }
                }
                guard let playing else { fatalError("無法建立失敗通知測試") }
                if let previous {
                    NotificationCenter.default.post(name:AVPlayerItem.failedToPlayToEndTimeNotification,object:previous)
                    precondition(timeline != "timeline 77 0 7 0 0 0")
                    NotificationCenter.default.post(name:AVPlayerItem.failedToPlayToEndTimeNotification,object:playing)
                    precondition(timeline == "timeline 77 0 7 0 0 0")
                    NotificationCenter.default.post(name:AVPlayerItem.didPlayToEndTimeNotification,object:playing)
                    precondition(events.isEmpty)
                    print("播放途中失敗、舊項目通知隔離與曲終判斷通過")
                }
                previous = playing
                receive("close")
            }
        }
        print("Netflix 內嵌、標題列命中、隱藏、移動與關閉通過")
    }
}
SWIFT
probe="$work/test"
if [ -n "${bundle:-}" ]; then
    # 保留正式播放器的搜尋順序，讓測試執行檔與封裝後的工具共用同一個目錄結構。
    contents="$work/MediaProbe.app/Contents"
    mkdir -p "$contents/MacOS"
    cp "$bundle/Info.plist" "$contents/"
    ln -s "$bundle/Helpers" "$contents/Helpers"
    ln -s "$bundle/Frameworks" "$contents/Frameworks"
    probe="$contents/MacOS/$(plutil -extract CFBundleExecutable raw "$contents/Info.plist")"
fi
xcrun swiftc -parse-as-library "$work/test.swift" -o "$probe"
if command -v ffmpeg >/dev/null; then
    ffmpeg -loglevel error -f lavfi -i sine=duration=8 -ac 2 "$work/music A.flac"
    ffmpeg -loglevel error -f lavfi -i testsrc2=size=320x180:duration=2 -i "$work/music A.flac" -c:v libx264 -c:a aac -shortest "$work/movie.mkv"
    ffmpeg -loglevel error -i "$work/music A.flac" "$work/music B.mp3"
    ffmpeg -loglevel error -f lavfi -i testsrc2=size=320x180:duration=2 -i "$work/music B.mp3" -c:v ffv1 -c:a flac -shortest "$work/轉碼.mkv"
    "$probe" "$work" media
else
    "$probe" "$work"
fi
