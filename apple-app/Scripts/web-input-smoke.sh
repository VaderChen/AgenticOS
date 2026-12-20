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
    sed -n '/^    private static let keyboardScript = """/,/^        """$/p' Sources/GuestWebViewHost.swift | sed 's/private static/static/'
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
        func check(_ script: String, _ label: String) async throws {
            let result = try await web.evaluateJavaScript(script)
            precondition(result as? Bool == true, label)
        }
        func key(_ symbol: Int, ctrl: Bool = false) async throws {
            _ = try await web.callAsyncJavaScript(Probe.keyboardScript,
                arguments: ["down":true,"symbol":symbol,"flags":ctrl ? 65536 : 0], in:nil, in:.page)
        }
        func typeText(_ value: String) async throws {
            try await key(97, ctrl:true)
            for code in value.utf8 { try await key(Int(code)) }
        }
        func tapField() async throws {
            _ = try await web.callAsyncJavaScript("""
                const r=document.getElementById('field').getBoundingClientRect()
                agenticosPointerEvent(k,r.left+12,r.top+10)
                """,arguments:["k":WEB_TAP],in:nil,in:.defaultClient)
        }
        for (type, original, next) in [
            ("datetime-local","2028-02-29T22:00","2028-03-01T01:05"),
            ("date","2028-02-29","2028-03-01"), ("time","22:00","01:05")] {
            _ = try await web.evaluateJavaScript("""
                document.body.innerHTML='<input id="field" aria-label="排班" type="\(type)" required value="\(original)">'
                window.updates=[]
                for(const name of ['input','change'])field.addEventListener(name,()=>window.updates.push(name))
                """)
            try await tapField()
            try await check("document.activeElement.matches('dialog[open] input')","日期欄位應開啟文字編輯器")
            try await typeText("2028-02-30")
            try await key(65293)
            try await check("document.activeElement.matches('input[aria-invalid=true]') && field.value==='\(original)' && !updates.length","無效日期不可覆蓋原值")
            try await typeText(next.replacingOccurrences(of:"T",with:" "))
            try await key(65293)
            try await check("!document.querySelector('dialog[open]') && field.value==='\(next)' && updates.join(',')==='input,change'","套用日期和時間")
            try await tapField()
            try await typeText("0")
            try await key(65307)
            try await check("!document.querySelector('dialog[open]') && updates.length===2 && field.value==='\(next)'","取消應保留原值")
            _ = try await web.evaluateJavaScript("field.readOnly=true")
            try await tapField()
            try await check("!document.querySelector('dialog[open]')","唯讀欄位不得編輯")
        }
        _ = try await web.evaluateJavaScript("document.body.innerHTML='<input id=field type=number value=23>';field.focus()")
        try await typeText("45")
        try await check("field.value==='45'","人數欄位的鍵盤輸入")
        print("跨夜、日期、時間、驗證、取消、唯讀和數字輸入通過")
        print("快照不攔截滑鼠，懸停、點擊與離開座標測試通過")
    }
}
SWIFT
} >"$work/test.swift"
xcrun swiftc -parse-as-library -import-objc-header ../linux/webview/protocol.h "$work/test.swift" -o "$work/test"
"$work/test"
