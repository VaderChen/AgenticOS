#if os(macOS) || (os(iOS) && !targetEnvironment(simulator))
import Darwin
import WebKit
import os
#if os(macOS)
import AppKit
typealias GuestWebViewContainer = NSView
#else
import UIKit
typealias GuestWebViewContainer = UIView
#endif

@MainActor
enum AppleClipboard {
    static func write(_ text: String) {
        #if os(macOS)
        let board = NSPasteboard.general
        board.clearContents()
        board.setString(text, forType: .string)
        #else
        UIPasteboard.general.string = text
        #endif
    }

    static func textForGuest() -> String {
        #if os(macOS)
        let text = NSPasteboard.general.string(forType: .string) ?? ""
        #else
        let text = UIPasteboard.general.string ?? ""
        #endif
        let bytes = String(text.unicodeScalars.filter { $0.value != 0 }).utf8
        guard bytes.count > 16384 else { return String(decoding: bytes, as: UTF8.self) }
        return (0...3).lazy.compactMap { String(bytes: bytes.prefix(16384-$0), encoding: .utf8) }.first ?? ""
    }
}

@MainActor
final class GuestWebViewHost {
    weak var container: GuestWebViewContainer?
    let wallpaperMailbox = AppleWallpaperMailbox()
    private var session: GuestWebView?
    private var svgWallpaper: GuestSVGWallpaper?
    private var closed = false
    private let displayPeriod = OSAllocatedUnfairLock(initialState: 1.0 / 60)
    private var refreshPeriod: Double { displayPeriod.withLock { $0 } }
    private var visible = true

    func setRefreshRate(_ millihertz: Int) {
        guard (1000...240_000).contains(millihertz) else { return }
        let period = 1000 / Double(millihertz)
        displayPeriod.withLock { $0 = period }
        session?.configureDisplay(period: period, visible: visible)
    }

    func setVisible(_ visible: Bool) {
        self.visible = visible
        session?.configureDisplay(period: refreshPeriod, visible: visible)
        svgWallpaper?.setVisible(visible)
    }

    func openWallpaper(_ fd: Int32, path: String, width: Int, height: Int, fill: Bool, delta: Bool, share: Bool) {
        guard !closed else { Darwin.close(fd); return }
        svgWallpaper?.close()
        svgWallpaper = nil
        guard URL(fileURLWithPath: path).pathExtension.lowercased() == "svg" else {
            let stream = share ? wallpaperMailbox.map(AppleWallpaperStream.init) : nil
            guard !share || stream != nil else { Darwin.close(fd); return }
            GuestWallpaper.open(fd, path: path, width: width, height: height, fill: fill, delta: delta,
                                stream: stream, displayPeriod: displayPeriod)
            return
        }
        guard let container else { Darwin.close(fd); return }
        guard let player = GuestSVGWallpaper(fd: fd, width: width, height: height, fill: fill, delta: delta,
                                             container: container) else { return }
        svgWallpaper = player
        player.setVisible(visible)
        player.load(path)
    }

    func open(_ fd: Int32) {
        guard !closed else { Darwin.close(fd); return }
        session?.close()
        session = GuestWebView(fd: fd, container: container)
        session?.configureDisplay(period: refreshPeriod, visible: visible)
    }

    func close() {
        closed = true
        svgWallpaper?.close()
        svgWallpaper = nil
        session?.close()
        session = nil
    }
}

@MainActor
private final class GuestWebView: NSObject, WKURLSchemeHandler, WKNavigationDelegate, WKScriptMessageHandlerWithReply {
    private static let page = URL(string: "agentic-app://app/index.html")!
    private static let scriptURL = URL(string: "agentic-app://app/app.js")!
    private let fd: Int32
    private weak var container: GuestWebViewContainer?
    private var reader: DispatchSourceRead?
    private var writer: DispatchSourceWrite?
    private var input = Data()
    private struct Outgoing {
        let header: WebPacket
        let payload: Data
        var size: Int { MemoryLayout<WebPacket>.size + payload.count }

        // 共用快照的 Data。部分寫入後依整個封包的偏移續送，無須再複製剩餘像素。
        func write(to fd: Int32, offset: Int) -> Int {
            payload.withUnsafeBytes { (pixels: UnsafeRawBufferPointer) in
                let headerSize = MemoryLayout<WebPacket>.size
                if offset >= headerSize {
                    let skip = offset - headerSize
                    return Darwin.send(fd, pixels.baseAddress!.advanced(by: skip), pixels.count - skip, 0)
                }
                return withUnsafeBytes(of: header) { bytes in
                    let start = bytes.baseAddress!.advanced(by: offset)
                    if pixels.isEmpty { return Darwin.send(fd, start, bytes.count - offset, 0) }
                    return withUnsafeTemporaryAllocation(of: iovec.self, capacity: 2) { vectors in
                        vectors[0] = iovec(iov_base: UnsafeMutableRawPointer(mutating: start), iov_len: bytes.count - offset)
                        vectors[1] = iovec(iov_base: UnsafeMutableRawPointer(mutating: pixels.baseAddress), iov_len: pixels.count)
                        return Darwin.writev(fd, vectors.baseAddress, 2)
                    }
                }
            }
        }
    }
    private var output = [Outgoing]()
    private var sent = 0
    private var view: WKWebView?
    private var timer: Timer?
    private var document = Data()
    private var script = Data()
    private var locale = "en"
    private var themePreset = UInt32(THEME_CLASSIC.rawValue)
    private var width = 0
    private var height = 0
    private var generation = 0
    private var finished = false
    private var snapshotActive = false
    private var awaitingAck = false
    private var previousFrame = Data()
    private var snapshotBuffers = [SnapshotBitmap]()
    private var unchangedSince: TimeInterval?
    private var refreshPeriod = 1.0 / 60
    private var visible = true
    private var lastSnapshot: TimeInterval = 0
    private var supportsDelta = false
    private var supportsSpans = false
    private var supportsEditor = false
    private var editorOpen = false
    private var sequence: UInt32 = 0
    private var pendingGame: (UInt32, (Any?, String?) -> Void)?
    private var pendingEditor: (UInt32, (Any?, String?) -> Void)?
    private var gameTimeout: Task<Void, Never>?

    init(fd: Int32, container: GuestWebViewContainer?) {
        self.fd = fd
        self.container = container
        super.init()
        // 一個增量畫格連同表頭可一次排入 socket，縮短 ARM64 客體等待下一段的時間。
        var capacity: Int32 = 0
        var length = socklen_t(MemoryLayout.size(ofValue: capacity))
        let patchSize = Int32(WEB_RAW_DELTA_MAX + MemoryLayout<WebPacket>.size)
        if getsockopt(fd, SOL_SOCKET, SO_SNDBUF, &capacity, &length) == 0, capacity < patchSize {
            var requested = patchSize
            _ = setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &requested, length)
        }
        let source = DispatchSource.makeReadSource(fileDescriptor: fd, queue: .main)
        source.setEventHandler { [weak self] in
            MainActor.assumeIsolated { self?.readPackets() }
        }
        source.setCancelHandler { Darwin.close(fd) }
        reader = source
        source.activate()
        send(WEB_READY, UInt32(WEB_DIRECT_LOAD | WEB_KEY_CONTROL_SUPPORT | WEB_EDITOR_SUPPORT |
                              WEB_EDITOR_OPEN_SUPPORT | WEB_POINTER_HOVER_SUPPORT | WEB_RAW_DELTA_SUPPORT |
                              WEB_RAW_SPANS_SUPPORT | WEB_THEME_SUPPORT))
    }

    func close() {
        guard let reader else { return }
        self.reader = nil
        discardPage()
        finishRequests()
        writer?.cancel()
        writer = nil
        reader.cancel()
    }

    private func discardPage() {
        snapshotBuffers.removeAll()
        finished = false
        snapshotActive = false
        unchangedSince = nil
        lastSnapshot = 0
        timer?.invalidate()
        timer = nil
        view?.navigationDelegate = nil
        view?.stopLoading()
        let controller = view?.configuration.userContentController
        controller?.removeScriptMessageHandler(forName: "gameAI")
        controller?.removeScriptMessageHandler(forName: "documentEditor")
        view?.removeFromSuperview()
        view = nil
    }

    private func send(_ kind: Int, _ x: UInt32 = 0, _ y: UInt32 = 0, data: Data = Data()) {
        guard reader != nil else { return }
        let header = WebPacket(type: UInt32(kind).littleEndian, x: x.littleEndian,
                               y: y.littleEndian, bytes: UInt32(data.count).littleEndian)
        output.append(Outgoing(header: header, payload: data))
        if writer == nil { writePackets() }
    }

    private func writePackets() {
        guard reader != nil else { return }
        while let packet = output.first {
            let count = packet.write(to: fd, offset: sent)
            if count > 0 {
                sent += count
                if sent == packet.size {
                    output.removeFirst()
                    sent = 0
                }
                continue
            }
            if count < 0 && errno == EINTR { continue }
            if count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) {
                if writer == nil {
                    let source = DispatchSource.makeWriteSource(fileDescriptor: fd, queue: .main)
                    source.setEventHandler { [weak self] in
                        MainActor.assumeIsolated { self?.writePackets() }
                    }
                    writer = source
                    source.activate()
                }
                return
            }
            close()
            return
        }
        writer?.cancel()
        writer = nil
    }

    private func readPackets() {
        guard reader != nil else { return }
        var chunk = [UInt8](repeating: 0, count: 32768)
        let amount = Darwin.recv(fd, &chunk, chunk.count, 0)
        if amount < 0 && (errno == EAGAIN || errno == EINTR || errno == EWOULDBLOCK) { return }
        guard amount > 0 else { close(); return }
        input.append(contentsOf: chunk.prefix(amount))
        while input.count >= 16 {
            let start = input.startIndex
            func word(_ offset: Int) -> UInt32 {
                input.withUnsafeBytes { UInt32(littleEndian: $0.loadUnaligned(fromByteOffset: offset, as: UInt32.self)) }
            }
            let kind = Int(word(0)), x = word(4), y = word(8), size = Int(word(12))
            guard size <= (kind == WEB_EDITOR_REPLY ? Int(WEB_EDITOR_REPLY_LIMIT) : Int(WEB_MAX_DOCUMENT)) else {
                close()
                return
            }
            guard input.count >= 16 + size else { return }
            let payload = Data(input[(start + 16)..<(start + 16 + size)])
            input.removeFirst(16 + size)
            handle(kind, x: x, y: y, payload: payload)
            guard reader != nil else { return }
        }
    }

    private func handle(_ kind: Int, x: UInt32, y: UInt32, payload: Data) {
        switch kind {
        case WEB_FEATURES:
            supportsEditor = x & UInt32(WEB_EDITOR_SUPPORT) != 0
            supportsDelta = x & UInt32(WEB_RAW_DELTA_SUPPORT) != 0
            supportsSpans = supportsDelta && x & UInt32(WEB_RAW_SPANS_SUPPORT) != 0
        case WEB_LANG:
            if let tag = String(data: payload, encoding: .utf8), ["en", "zh-TW", "ja", "ko"].contains(tag) {
                locale = tag
            }
        case WEB_SCRIPT: script = payload
        case WEB_THEME:
            guard y == 0, payload.isEmpty, x < UInt32(THEME_PRESET_COUNT.rawValue) else { close(); return }
            themePreset = x
            synchronizeTheme()
        case WEB_LOAD:
            guard !payload.isEmpty, web_size(x, y) != 0 else { close(); return }
            generation += 1
            discardPage()
            editorOpen = false
            previousFrame = Data()
            document = payload
            finishRequests()
            resize(x, y)
            load()
        case WEB_RESIZE:
            if web_size(x, y) != 0 { resize(x, y) }
        case WEB_ACK:
            awaitingAck = false
            scheduleSnapshot()
        case WEB_CLOSE: close()
        case WEB_TAP, WEB_POINTER_HOVER, WEB_EDITOR_POINTER_DOWN, WEB_EDITOR_POINTER_MOVE,
             WEB_EDITOR_POINTER_UP, WEB_EDITOR_WHEEL_UP, WEB_EDITOR_WHEEL_DOWN:
            if x < width && y < height {
                evaluate(Self.pointerScript, arguments: ["kind": kind, "x": x, "y": y])
            }
        case WEB_KEY_DOWN, WEB_KEY_UP:
            if kind == WEB_KEY_DOWN, x & UInt32(WEB_KEY_CONTROL) != 0, y == 99 || y == 67 || y == 120 || y == 88 {
                view?.callAsyncJavaScript(Self.copyScript, arguments: ["cut": y == 120 || y == 88],
                                          in: nil, in: .page) { result in
                    if case let .success(text as String) = result, !text.isEmpty { AppleClipboard.write(text) }
                }
            } else if kind == WEB_KEY_DOWN, x & UInt32(WEB_KEY_CONTROL) != 0, y == 118 || y == 86 {
                evaluate("document.execCommand('insertText', false, text)", arguments: ["text": AppleClipboard.textForGuest()])
            } else {
                evaluate(Self.keyboardScript, arguments: ["down": kind == WEB_KEY_DOWN, "flags": x, "symbol": y])
            }
        case WEB_EDITOR_CHECK_CLOSE:
            evaluate("window.dispatchEvent(new Event('agenticos-editor-close'))")
        case WEB_EDITOR_OPEN:
            if finished { evaluate("window.dispatchEvent(new Event('agenticos-editor-open'))") } else { editorOpen = true }
        case WEB_EDITOR_REPLY:
            if let pending = pendingEditor, pending.0 == x {
                pendingEditor = nil
                pending.1(String(decoding: payload, as: UTF8.self), nil)
            }
        case WEB_GAME_REPLY:
            let fields = String(decoding: payload, as: UTF8.self).split(separator: "|", maxSplits: 1)
            if fields.count == 2, let pending = pendingGame, UInt32(fields[0]) == pending.0,
               let move = Int(fields[1]), (-2...Int(WEB_GAME_MAX_INDEX)).contains(move) {
                finishGame(move)
            }
        default: break
        }
    }

    private func resize(_ x: UInt32, _ y: UInt32) {
        if width != x || height != y {
            previousFrame = Data()
            snapshotBuffers.removeAll()
            wakeSnapshots()
        }
        width = Int(x)
        height = Int(y)
        view?.frame.size = CGSize(width: width, height: height)
    }

    private func load() {
        let configuration = WKWebViewConfiguration()
        configuration.websiteDataStore = .nonPersistent()
        configuration.defaultWebpagePreferences.preferredContentMode = .mobile
        configuration.preferences.javaScriptCanOpenWindowsAutomatically = false
        configuration.setURLSchemeHandler(self, forURLScheme: "agentic-app")
        let controller = configuration.userContentController
        controller.addScriptMessageHandler(self, contentWorld: .page, name: "gameAI")
        if supportsEditor {
            controller.addScriptMessageHandler(self, contentWorld: .page, name: "documentEditor")
        }
        let language = "Object.defineProperty(Navigator.prototype, 'language', {get: () => '\(locale)'});"
        controller.addUserScript(.init(source: language, injectionTime: .atDocumentStart, forMainFrameOnly: true))
        controller.addUserScript(.init(source: Self.controlScript, injectionTime: .atDocumentEnd, forMainFrameOnly: true))
        if let encoded = try? JSONEncoder().encode(themeCSS()) {
            let css = String(decoding: encoded, as: UTF8.self)
            let scheme = colorScheme
            let initialTheme = """
            (() => {
              const install = () => {
                const css = \(css), scheme = '\(scheme)';
                \(Self.themeScript)
              };
              if (document.documentElement) install();
              else document.addEventListener('DOMContentLoaded', install, {once: true});
            })();
            """
            controller.addUserScript(.init(source: initialTheme, injectionTime: .atDocumentStart, forMainFrameOnly: true))
        }
        let web = WKWebView(frame: CGRect(x: 0, y: 0, width: width, height: height), configuration: configuration)
        web.navigationDelegate = self
        #if os(macOS)
        guard let container = container ?? NSApp.windows.first(where: \.isVisible)?.contentView else {
            NSLog("AgenticOS WebView 找不到 macOS 主視窗")
            close()
            return
        }
        container.addSubview(web, positioned: .below, relativeTo: nil)
        #else
        let windows = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }.flatMap(\.windows)
        guard let container = container ?? windows.first(where: \.isKeyWindow)?.rootViewController?.view else {
            NSLog("AgenticOS WebView 找不到 iPadOS 主視窗")
            close()
            return
        }
        web.isUserInteractionEnabled = false
        web.accessibilityElementsHidden = true
        container.insertSubview(web, at: 0)
        #endif
        view = web
        web.load(URLRequest(url: Self.page))
    }

    private static func resource(_ ext: String) -> String {
        guard let url = Bundle.main.url(forResource: "controls", withExtension: ext),
              let text = try? String(contentsOf: url, encoding: .utf8) else { return "" }
        return text
    }
    private static let controlStyle = resource("css")
    private static let controlScript = resource("js")
    private var colorScheme: String { theme_is_dark(ThemePreset(rawValue: themePreset)) ? "dark" : "light" }

    private static let themeScript = """
    const root = document.head || document.documentElement;
    let theme = document.getElementById('aos-appearance');
    if (!theme) {
      theme = document.createElement('style');
      theme.id = 'aos-appearance';
      root.append(theme);
    }
    theme.textContent = css;
    let meta = document.head?.querySelector('meta[name="color-scheme"]');
    if (!meta && document.head) {
      meta = document.createElement('meta');
      meta.name = 'color-scheme';
      document.head.prepend(meta);
    }
    if (meta) meta.content = scheme;
    """

    private func themeCSS() -> String {
        var bytes = [CChar](repeating: 0, count: Int(WEB_THEME_CSS_MAX))
        let count = bytes.withUnsafeMutableBufferPointer { web_theme_css(themePreset, $0.baseAddress, $0.count) }
        return Self.controlStyle + "\n" + String(decoding: bytes.prefix(count).map { UInt8(bitPattern: $0) }, as: UTF8.self)
    }

    private func synchronizeTheme() {
        evaluate(Self.themeScript, arguments: ["css": themeCSS(), "scheme": colorScheme])
    }

    private func evaluate(_ code: String, arguments: [String: Any] = [:]) {
        guard finished else { return }
        view?.callAsyncJavaScript(code, arguments: arguments, in: nil, in: .page) { [weak self] _ in
            self?.wakeSnapshots()
        }
    }

    private func wakeSnapshots() {
        if unchangedSince != nil {
            timer?.invalidate()
            timer = nil
        }
        unchangedSince = nil
        scheduleSnapshot()
    }

    func configureDisplay(period: TimeInterval, visible: Bool) {
        guard refreshPeriod != period || self.visible != visible else { return }
        refreshPeriod = period
        if self.visible != visible { unchangedSince = nil }
        self.visible = visible
        timer?.invalidate()
        timer = nil
        scheduleSnapshot()
    }

    private var unchangedDuration: TimeInterval {
        unchangedSince.map { lastSnapshot - $0 } ?? 0
    }

    private func scheduleSnapshot() {
        guard visible, finished, !awaitingAck, !snapshotActive, timer == nil else { return }
        // 依實際靜止時間降頻，避免高更新率螢幕將低速動畫過早判為閒置。
        let interval: TimeInterval
        switch unchangedDuration {
        case 0.5...: interval = max(refreshPeriod, 0.25)
        case 0.08...: interval = max(refreshPeriod, 1.0 / 30)
        default: interval = refreshPeriod
        }
        let now = ProcessInfo.processInfo.systemUptime
        let deadline = max(now, lastSnapshot + interval)
        let delay = deadline - now
        let next = Timer(fire: Date(timeIntervalSinceNow: delay), interval: 0, repeats: false) { [weak self] _ in
            MainActor.assumeIsolated {
                self?.timer = nil
                self?.snapshot(scheduledAt: deadline)
            }
        }
        timer = next
        RunLoop.main.add(next, forMode: .common)
    }

    private func snapshot(scheduledAt deadline: TimeInterval) {
        guard visible, finished, !awaitingAck, !snapshotActive, let web = view, width > 0, height > 0 else { return }
        // 小幅延遲仍沿用原有節拍；錯過整個畫格時，從現在開始排下一張。
        let now = ProcessInfo.processInfo.systemUptime
        lastSnapshot = now - deadline < refreshPeriod ? deadline : now
        let x = width, y = height, expected = generation
        snapshotActive = true
        let request = WKSnapshotConfiguration()
        #if os(iOS)
        // 客體以像素指定畫面大小，WebKit 以點指定快照寬度。
        let scale = web.traitCollection.displayScale
        request.snapshotWidth = NSNumber(value: Double(x) / Double(scale > 0 ? scale : 1))
        // 首張及靜止後的取圖等待合成完成。連續更新時讀取已合成的畫面。
        request.afterScreenUpdates = previousFrame.isEmpty || unchangedDuration >= 0.08
        #else
        request.snapshotWidth = NSNumber(value: x)
        #endif
        web.takeSnapshot(with: request) { [weak self] image, error in
            guard let self, self.reader != nil, self.generation == expected else { return }
            self.snapshotActive = false
            defer { self.scheduleSnapshot() }
            guard self.visible, self.width == x, self.height == y else { return }
            guard let image else {
                if let error { NSLog("AgenticOS WebView 無法取得畫面 (%@)", error.localizedDescription) }
                self.close()
                return
            }
            #if os(macOS)
            guard let bitmap = image.cgImage(forProposedRect: nil, context: nil, hints: nil) else { return }
            #else
            guard let bitmap = image.cgImage else { return }
            #endif
            if let frame = self.renderSnapshot(bitmap) { self.publish(frame, width: x, height: y) }
        }
    }

    private final class SnapshotBitmap {
        let context: CGContext

        init?(width: Int, height: Int) {
            let format = CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.noneSkipFirst.rawValue
            guard let context = CGContext(data: nil, width: width, height: height, bitsPerComponent: 8,
                                          bytesPerRow: width * 4, space: CGColorSpaceCreateDeviceRGB(),
                                          bitmapInfo: format) else { return nil }
            self.context = context
            context.setFillColor(gray: 1, alpha: 1)
        }

        func render(_ image: CGImage) -> Data? {
            guard let pixels = context.data else { return nil }
            let bounds = CGRect(x: 0, y: 0, width: context.width, height: context.height)
            context.fill(bounds)
            context.draw(image, in: bounds)
            return Data(bytesNoCopy: pixels, count: context.bytesPerRow * context.height,
                        deallocator: .custom { [self] _, _ in withExtendedLifetime(self) {} })
        }
    }

    private func renderSnapshot(_ image: CGImage) -> Data? {
        // 差分基準或尚未送完的封包會持有畫格。只重用目前無人讀取的點陣圖。
        for index in snapshotBuffers.indices where isKnownUniquelyReferenced(&snapshotBuffers[index]) {
            return snapshotBuffers[index].render(image)
        }
        guard let buffer = SnapshotBitmap(width: width, height: height) else { return nil }
        if snapshotBuffers.count < 2 { snapshotBuffers.append(buffer) }
        return buffer.render(image)
    }

    private func publish(_ frame: Data, width: Int, height: Int) {
        let prior = previousFrame
        if supportsDelta, unchangedDuration >= 0.5, frame == prior { return }
        let change: WebPixelSpan?
        if supportsDelta, frame.count == prior.count {
            change = prior.withUnsafeBytes { before in
                frame.withUnsafeBytes { after in
                    aos_web_changed_pixels(before.baseAddress, after.baseAddress, UInt32(width * height))
                }
            }
        } else {
            change = nil
        }
        let unchanged = change.map { $0.count == 0 } ?? (frame == prior)
        if unchanged {
            if unchangedSince == nil { unchangedSince = lastSnapshot }
            return
        }
        unchangedSince = nil
        previousFrame = frame
        awaitingAck = true
        if let span = change {
            let bytes = Int(span.count) * 4
            if bytes + 4 <= min(WEB_RAW_DELTA_MAX, frame.count / 2) {
                var start = span.start.littleEndian
                var delta = withUnsafeBytes(of: &start) { Data($0) }
                let offset = Int(span.start) * 4
                delta.append(frame[offset..<offset + bytes])
                send(WEB_FRAME | WEB_RAW_DELTA_FLAG, UInt32(width), UInt32(height), data: delta)
                return
            }
            // 相隔很遠的變更可能跨過大半個畫面。單區段放不下時才掃描內部空白。
            if supportsSpans, let patch = sparsePatch(from: prior, to: frame, span: span) {
                send(WEB_FRAME | WEB_RAW_SPANS_FLAG, UInt32(width), UInt32(height), data: patch)
                return
            }
        }
        send(WEB_FRAME, UInt32(width), UInt32(height), data: frame)
    }

    private func sparsePatch(from prior: Data, to frame: Data, span: WebPixelSpan) -> Data? {
        let maxWords = UInt32(min(WEB_RAW_DELTA_MAX, frame.count / 2) / 4)
        return withUnsafeTemporaryAllocation(of: WebPixelSpan.self, capacity: WEB_RAW_MAX_SPANS) { spans in
            frame.withUnsafeBytes { pixels in
                var words: UInt32 = 0
                let count = prior.withUnsafeBytes {
                    web_split_pixels($0.baseAddress, pixels.baseAddress, span, maxWords, spans.baseAddress, &words)
                }
                guard count > 0 else { return nil }
                var patch = Data(capacity: Int(words) * 4)
                for part in spans.prefix(Int(count)) {
                    var start = part.start.littleEndian
                    var length = part.count.littleEndian
                    withUnsafeBytes(of: &start) { patch.append(contentsOf: $0) }
                    withUnsafeBytes(of: &length) { patch.append(contentsOf: $0) }
                    let offset = Int(part.start) * 4
                    patch.append(contentsOf: pixels[offset..<(offset + Int(part.count) * 4)])
                }
                return patch
            }
        }
    }

    func webView(_ webView: WKWebView, start task: any WKURLSchemeTask) {
        let url = task.request.url
        guard url == Self.page || url == Self.scriptURL, let url else {
            task.didFailWithError(URLError(.fileDoesNotExist))
            return
        }
        let page = url == Self.page
        let security = "default-src 'none'; script-src agentic-app://app/app.js; style-src 'unsafe-inline'; img-src data:; base-uri 'none'; form-action 'none'; frame-src about:; frame-ancestors 'none'"
        guard let response = HTTPURLResponse(url: url, statusCode: 200, httpVersion: nil, headerFields: [
            "Content-Type": page ? "text/html; charset=utf-8" : "application/javascript; charset=utf-8",
            "Content-Security-Policy": security, "Content-Language": locale,
            "X-Content-Type-Options": "nosniff", "Cache-Control": "no-store",
            "Permissions-Policy": "camera=(), microphone=(), geolocation=()"
        ]) else { task.didFailWithError(URLError(.badServerResponse)); return }
        task.didReceive(response)
        task.didReceive(page ? document : script)
        task.didFinish()
    }

    func webView(_ webView: WKWebView, stop task: any WKURLSchemeTask) {}

    func webView(_ webView: WKWebView, decidePolicyFor action: WKNavigationAction,
                 decisionHandler: @escaping (WKNavigationActionPolicy) -> Void) {
        let url = action.request.url
        let main = action.targetFrame?.isMainFrame == true
        let editorFrame = supportsEditor && action.targetFrame?.isMainFrame == false
            && url?.absoluteString == "about:srcdoc"
        decisionHandler((main && url == Self.page) || editorFrame ? .allow : .cancel)
    }

    func webView(_ webView: WKWebView, didFinish navigation: WKNavigation!) {
        guard webView === view, webView.url == Self.page else { return }
        finished = true
        synchronizeTheme()
        scheduleSnapshot()
        if editorOpen { editorOpen = false; evaluate("window.dispatchEvent(new Event('agenticos-editor-open'))") }
    }

    func webView(_ webView: WKWebView, didFailProvisionalNavigation navigation: WKNavigation!, withError error: any Error) {
        NSLog("AgenticOS WebView 無法載入頁面 (%@)", error.localizedDescription)
        close()
    }

    func webViewWebContentProcessDidTerminate(_ webView: WKWebView) { close() }

    func userContentController(_ controller: WKUserContentController, didReceive message: WKScriptMessage,
                               replyHandler: @escaping (Any?, String?) -> Void) {
        guard controller === view?.configuration.userContentController, message.frameInfo.isMainFrame, message.frameInfo.request.url == Self.page,
              let body = message.body as? String, !body.isEmpty, !body.contains("\0") else {
            replyHandler(nil, "Invalid application message")
            return
        }
        sequence &+= 1
        if sequence == 0 { sequence = 1 }
        if message.name == "gameAI", pendingGame == nil, body.utf8.count <= WEB_GAME_LIMIT - 12,
           body.utf8.allSatisfy({ (48...57).contains($0) || [44, 45, 124].contains($0) }) {
            let id = sequence
            pendingGame = (id, replyHandler)
            send(WEB_GAME_REQUEST, data: Data("\(id)|\(body)".utf8))
            gameTimeout = Task { [weak self] in
                try? await Task.sleep(for: .seconds(13))
                if !Task.isCancelled { self?.finishGame(-2) }
            }
        } else if message.name == "documentEditor", supportsEditor, pendingEditor == nil,
                  body.utf8.count <= WEB_EDITOR_FILE_LIMIT + 128 {
            pendingEditor = (sequence, replyHandler)
            send(WEB_EDITOR_REQUEST, sequence, data: Data(body.utf8))
        } else {
            replyHandler(nil, "Application request unavailable")
        }
    }

    private func finishGame(_ move: Int) {
        let request = pendingGame
        pendingGame = nil
        gameTimeout?.cancel()
        gameTimeout = nil
        request?.1(move, nil)
    }

    private func finishRequests() {
        finishGame(-2)
        let request = pendingEditor
        pendingEditor = nil
        request?.1("C", nil)
    }

    private static let copyScript = """
        const active = document.activeElement;
        const hasTextRange = typeof active?.selectionStart === 'number';
        const text = hasTextRange ? active.value.substring(active.selectionStart, active.selectionEnd)
                                  : window.getSelection()?.toString() || '';
        if (cut && text && (hasTextRange || active?.isContentEditable)) document.execCommand('delete');
        return text;
        """

    private static let pointerScript = """
        const hit = document.elementFromPoint(x, y);
        if (!hit) return;
        const options = {clientX:x, clientY:y, bubbles:true, cancelable:true, pointerId:1, pointerType:'mouse', isPrimary:true};
        const location = () => document.caretRangeFromPoint(x, y);
        if (kind === 29 || kind === 30) {
            let target = hit;
            while (target.parentElement && target.scrollHeight <= target.clientHeight) target = target.parentElement;
            target.scrollBy(0, kind === 29 ? -80 : 80);
        } else if (kind === 4 || kind === 26) {
            hit.closest('button,input,textarea,select,a,[contenteditable],[tabindex]')?.focus();
            if (kind === 26) {
                const range = location();
                window.aosPointer = {target:hit, range, x, y, dragged:false};
                if (range && !hit.closest('canvas,button,input,textarea,select,a')) {
                    window.getSelection()?.collapse(range.startContainer, range.startOffset);
                }
            }
            hit.dispatchEvent(new PointerEvent('pointerdown', {...options, buttons:1}));
            hit.dispatchEvent(new MouseEvent('mousedown', {...options, buttons:1}));
            if (kind === 4) {
                hit.dispatchEvent(new PointerEvent('pointerup', options));
                hit.dispatchEvent(new MouseEvent('mouseup', options));
                hit.click();
            }
        } else if (kind === 28) {
            const pointer = window.aosPointer;
            const target = pointer?.target || hit;
            target.dispatchEvent(new PointerEvent('pointerup', options));
            target.dispatchEvent(new MouseEvent('mouseup', options));
            if (!pointer?.dragged && target === hit) hit.click();
            delete window.aosPointer;
        } else {
            const move = {...options, buttons:kind === 27 ? 1 : 0};
            const pointer = kind === 27 ? window.aosPointer : null;
            const target = pointer?.target || hit;
            target.dispatchEvent(new PointerEvent('pointermove', move));
            target.dispatchEvent(new MouseEvent('mousemove', move));
            if (pointer && Math.hypot(x-pointer.x, y-pointer.y) >= 3) {
                pointer.dragged = true;
                const end = location();
                if (pointer.range && end && !target.closest('canvas,button,input,textarea,select,a')) {
                    window.getSelection()?.setBaseAndExtent(pointer.range.startContainer, pointer.range.startOffset,
                        end.startContainer, end.startOffset);
                }
            }
        }
        """

    private static let keyboardScript = """
        const special = {65288:'Backspace',65289:'Tab',65293:'Enter',65307:'Escape',
                         65360:'Home',65361:'ArrowLeft',65362:'ArrowUp',65363:'ArrowRight',
                         65364:'ArrowDown',65365:'PageUp',65366:'PageDown',65367:'End',65535:'Delete'};
        const key = special[symbol] || String.fromCodePoint(symbol);
        const ctrlKey = !!(flags & 65536), shiftKey = !!(flags & 131072);
        const active = document.activeElement || document.body;
        const allowed = active.dispatchEvent(new KeyboardEvent(down ? 'keydown' : 'keyup',
          {key, ctrlKey, shiftKey, bubbles:true, cancelable:true}));
        if (!down || !allowed) return;
        const editable = active.matches('input:not([type]), input[type=text], input[type=email], input[type=search], input[type=url], input[type=password], textarea, [contenteditable=true]');
        if (ctrlKey && key.toLowerCase() === 'a' && editable) {
            if (active.select) active.select();
            else document.execCommand('selectAll');
        } else if (!ctrlKey && editable) {
            if (key === 'Backspace') document.execCommand('delete');
            else if (key === 'Delete') document.execCommand('forwardDelete');
            else if (key.length === 1) document.execCommand('insertText', false, key);
            else if (key === 'Enter' && !active.matches('input')) document.execCommand('insertLineBreak');
        } else if (!ctrlKey && key === 'Enter' && active.matches('button')) active.click();
        """
}
#endif
