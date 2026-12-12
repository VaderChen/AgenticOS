#!/bin/sh
# 只替換遠端網頁載入，避免測試使用 Netflix 帳號或觸發鑰匙圈。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-embedded.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
sed -n '3,/^#endif$/p' Sources/DesktopWorkspace.swift | sed '/^#endif$/d; /web.load(URLRequest(url: URL(string:"https:\/\/www.netflix.com/d' >"$work/test.swift"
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
    @MainActor static func main() {
        _ = NSApplication.shared
        let canvas = DesktopCanvas(frame:CGRect(x:0,y:0,width:800,height:600))
        let window = NSWindow(contentRect:canvas.bounds, styleMask:.borderless, backing:.buffered, defer:false)
        window.contentView = canvas
        let host = DesktopMediaSurface()
        host.canvas = canvas
        let profile = UUID()
        func receive(_ text:String) {
            host.receive(text, profile:profile,
                installation:DesktopInstallation(guestRoot:URL(fileURLWithPath:CommandLine.arguments[1])),
                volumes:DesktopVolumes(grants:[]))
        }
        receive("netflix")
        receive("rect 50 80 600 360 800 600")
        guard let web = canvas.subviews.first as? WKWebView else { fatalError("缺少內嵌網頁") }
        precondition(web.window === window && web.frame == CGRect(x:50,y:80,width:600,height:360))
        precondition(canvas.hitTest(NSPoint(x:60,y:550)) === canvas)
        receive("hide")
        precondition(web.isHidden)
        receive("rect 80 100 400 300 800 600")
        precondition(!web.isHidden && web.frame == CGRect(x:80,y:100,width:400,height:300))
        receive("close")
        precondition(canvas.subviews.isEmpty && web.window == nil)
        print("Netflix 內嵌、標題列命中、隱藏、移動與關閉通過")
    }
}
SWIFT
xcrun swiftc -parse-as-library "$work/test.swift" -o "$work/test"
"$work/test" "$work"
