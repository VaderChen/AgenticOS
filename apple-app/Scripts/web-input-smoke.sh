#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-input.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
{
    echo 'import AppKit
import WebKit'
    sed -n '/^final class SnapshotWebView:/,/^}/p' Sources/GuestWebViewHost.swift
    echo 'enum Probe {'
    sed -n '/^    private static let pointerScript = """/,/^        """$/p' Sources/GuestWebViewHost.swift | sed 's/private static/static/'
    cat <<'SWIFT'
}
@main struct InputTest {
    @MainActor static func main() async throws {
        _ = NSApplication.shared
        let parent = NSView(frame:NSRect(x:0,y:0,width:900,height:600))
        let configuration = WKWebViewConfiguration()
        configuration.userContentController.addUserScript(.init(source:Probe.pointerScript,
            injectionTime:.atDocumentStart,forMainFrameOnly:true,in:.defaultClient))
        let web = SnapshotWebView(frame:NSRect(x:83,y:72,width:640,height:400),configuration:configuration)
        parent.addSubview(web)
        precondition(parent.hitTest(NSPoint(x:100,y:90)) === parent && !web.acceptsFirstResponder)
        web.loadHTMLString("""
          <style>button {position:absolute;left:320px;top:120px;width:80px;height:50px}
          button:hover {background-color:rgb(1,2,3)}</style>
          <select style="position:absolute;left:40px;top:40px;width:150px" onchange="this.dataset.changed=this.value">
          <option>A</option><option disabled>B</option><option>C</option></select>
          <button onclick="this.textContent=event.clientX+','+event.clientY">x</button>
          """,baseURL:nil)
        for _ in 0..<300 {
            if !web.isLoading, (try? await web.evaluateJavaScript("document.readyState") as? String) == "complete" { break }
            try await Task.sleep(for:.milliseconds(20))
        }
        for kind in [WEB_POINTER_HOVER,WEB_EDITOR_POINTER_DOWN,WEB_EDITOR_POINTER_UP] {
            _ = try await web.callAsyncJavaScript("agenticosPointerEvent(k,350,141)",arguments:["k":kind],in:nil,in:.defaultClient)
        }
        let result = try await web.evaluateJavaScript("document.querySelector('button').textContent + getComputedStyle(document.querySelector('button')).backgroundColor")
        precondition(result as? String == "350,141rgb(1, 2, 3)")
        _ = try await web.callAsyncJavaScript("agenticosPointerEvent(k,-1,-1)",arguments:["k":WEB_POINTER_HOVER],in:nil,in:.defaultClient)
        let left = try await web.evaluateJavaScript("document.querySelectorAll('[data-aos-hover]').length")
        precondition(left as? Int == 0)
        for event in [[WEB_EDITOR_POINTER_DOWN,WEB_EDITOR_POINTER_UP],[WEB_TAP]] {
            for kind in event {
                _ = try await web.callAsyncJavaScript("agenticosPointerEvent(k,70,50)",arguments:["k":kind],in:nil,in:.defaultClient)
            }
            for kind in event {
                _ = try await web.callAsyncJavaScript("const r=document.querySelectorAll('[role=option]')[2].getBoundingClientRect(); agenticosPointerEvent(k,r.left+10,r.top+10)",arguments:["k":kind],in:nil,in:.defaultClient)
            }
            let changed = try await web.evaluateJavaScript("document.querySelector('select').dataset.changed")
            precondition(changed as? String == "C")
            _ = try await web.evaluateJavaScript("document.querySelector('select').selectedIndex=0;delete document.querySelector('select').dataset.changed")
        }
        print("快照不攔截滑鼠，懸停、點擊與離開座標測試通過")
    }
}
SWIFT
} >"$work/test.swift"
xcrun swiftc -parse-as-library -import-objc-header ../linux/webview/protocol.h "$work/test.swift" -o "$work/test"
"$work/test"
