import AppKit
import WebKit

// Mac 版與 AgenticOS 共用本機介面及解碼引擎。檔案路徑只由系統選擇器提供。
final class REA: NSObject, NSApplicationDelegate, WKScriptMessageHandlerWithReply, WKNavigationDelegate {
    private var window: NSWindow!
    private var selected: URL?
    private var busy = false
    private let root = Bundle.main.resourceURL!
    private let smoke = CommandLine.arguments.contains("--smoke")

    func applicationDidFinishLaunching(_ note: Notification) {
        let config = WKWebViewConfiguration()
        config.websiteDataStore = .nonPersistent()
        config.userContentController.addScriptMessageHandler(self, contentWorld: .page, name: "documentEditor")
        let view = WKWebView(frame: NSRect(x: 0, y: 0, width: 980, height: 680), configuration: config)
        view.navigationDelegate = self
        window = NSWindow(contentRect: view.frame, styleMask: [.titled, .closable, .resizable, .miniaturizable],
                          backing: .buffered, defer: false)
        window.title = "REA"
        window.minSize = NSSize(width: 420, height: 460)
        window.contentView = view
        window.center()
        let menu = NSMenu()
        let appMenu = NSMenu()
        appMenu.addItem(withTitle: "結束 REA", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        menu.addItem(withTitle: "", action: nil, keyEquivalent: "").submenu = appMenu
        let edit = NSMenu(title: "編輯")
        for (title, action, key) in [("剪下", "cut:", "x"), ("複製", "copy:", "c"),
                                     ("貼上", "paste:", "v"), ("全選", "selectAll:", "a")] {
            edit.addItem(withTitle: title, action: Selector(action), keyEquivalent: key)
        }
        menu.addItem(withTitle: "", action: nil, keyEquivalent: "").submenu = edit
        NSApp.mainMenu = menu
        if !smoke {
            window.makeKeyAndOrderFront(nil)
            NSApp.activate(ignoringOtherApps: true)
        } else {
            DispatchQueue.main.asyncAfter(deadline: .now() + 15) { exit(2) }
        }
        view.loadFileURL(root.appendingPathComponent("index.html"), allowingReadAccessTo: root)
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }

    func webView(_ webView: WKWebView, decidePolicyFor action: WKNavigationAction,
                 decisionHandler: @escaping (WKNavigationActionPolicy) -> Void) {
        let url = action.request.url?.standardizedFileURL
        let allowed = url?.isFileURL == true && url?.path == root.appendingPathComponent("index.html").standardizedFileURL.path
        if smoke { print("載入本機介面", allowed) }
        decisionHandler(allowed ? .allow : .cancel)
    }

    func webView(_ webView: WKWebView, didFinish navigation: WKNavigation!) {
        guard smoke else { return }
        webView.evaluateJavaScript("document.querySelector('#example').click(); document.title") { value, error in
            print("載入範例", value ?? "—", error?.localizedDescription ?? "")
        }
        func check() {
            webView.evaluateJavaScript("Array.from(document.querySelectorAll('tbody tr'),r=>r.cells[2].textContent)") { value, error in
                if error != nil { exit(3) }
                if value as? [String] == ["lea", "ret"] { print("REA WebKit 解碼通過"); exit(0) }
                DispatchQueue.main.asyncAfter(deadline: .now()+0.1) { check() }
            }
        }
        check()
    }

    func userContentController(_ controller: WKUserContentController, didReceive message: WKScriptMessage,
                               replyHandler: @escaping (Any?, String?) -> Void) {
        guard !busy, message.frameInfo.isMainFrame, let text = message.body as? String,
              text.utf8.count <= 262148 else { replyHandler(nil, "invalid"); return }
        if text.hasPrefix("clip\n") {
            NSPasteboard.general.clearContents()
            replyHandler(NSPasteboard.general.setString(String(text.dropFirst(5)), forType: .string) ? "OK" : "E", nil)
            return
        }
        var args = ["--rea"]
        var input = Data()
        if text == "open" {
            let panel = NSOpenPanel()
            panel.allowsMultipleSelection = false
            guard panel.runModal() == .OK, let url = panel.url else { replyHandler("C", nil); return }
            selected = url
            args += ["--file", url.path]
        } else if text.hasPrefix("page\n"), let offset = UInt(text.dropFirst(5)), let url = selected {
            args += ["--file", url.path, String(offset)]
        } else if text.hasPrefix("hex\n") {
            input = Data(text.dropFirst(4).utf8)
        } else { replyHandler(nil, "invalid"); return }
        if smoke { print("開始解碼") }
        busy = true
        let helper = Bundle.main.executableURL!.deletingLastPathComponent().appendingPathComponent("agenticos")
        DispatchQueue.global(qos: .userInitiated).async { [args, input] in
            let process = Process(), stdin = Pipe(), stdout = Pipe()
            process.executableURL = helper
            process.arguments = args
            process.standardInput = stdin
            process.standardOutput = stdout
            var result: String?
            do {
                try process.run()
                try stdin.fileHandleForWriting.write(contentsOf: input)
                try stdin.fileHandleForWriting.close()
                let output = stdout.fileHandleForReading.readDataToEndOfFile()
                process.waitUntilExit()
                if process.terminationStatus == 0 { result = String(data: output, encoding: .utf8) }
            } catch { if process.isRunning { process.terminate() } }
            DispatchQueue.main.async { [result] in
                if self.smoke { print("解碼回應", result?.count ?? 0) }
                self.busy = false
                replyHandler(result, result == nil ? "decode" : nil)
            }
        }
    }
}
let app = NSApplication.shared
let delegate = REA()
app.delegate = delegate
app.setActivationPolicy(.regular)
app.run()
