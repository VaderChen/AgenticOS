#if os(macOS)
import AppKit
import Metal
import SwiftUI

struct DesktopCanvasSurface: NSViewRepresentable {
    var linuxDesktop: LinuxDesktopProcess?
    var scaling: DesktopScaling
    var refreshPolicy: DesktopRefreshPolicy
    var onTick: () -> Void
    var onAttach: (DesktopCanvas) -> Void

    func makeNSView(context: Context) -> DesktopCanvas {
        let view = DesktopCanvas()
        view.linuxDesktop = linuxDesktop
        view.scaling = scaling
        view.refreshPolicy = refreshPolicy
        view.onTick = onTick
        view.onAttach = onAttach
        return view
    }

    func updateNSView(_ view: DesktopCanvas, context: Context) {
        view.linuxDesktop = linuxDesktop
        view.scaling = scaling
        view.refreshPolicy = refreshPolicy
        view.onTick = onTick
        view.onAttach = onAttach
    }
}

// 僅供 macOS 原型桌面使用。Core Graphics 保留槽位直到最後一位讀者釋放影像。
private final class PrototypePixels {
    static let count = Int(AOS_DESKTOP_WIDTH * AOS_DESKTOP_HEIGHT)
    let address = UnsafeMutablePointer<UInt32>.allocate(capacity: count)
    var revision: UInt64 = 0

    deinit { address.deallocate() }

    func provider() -> CGDataProvider? {
        let retained = Unmanaged.passRetained(self)
        let provider = CGDataProvider(dataInfo: retained.toOpaque(), data: address,
                                      size: Self.count * MemoryLayout<UInt32>.stride) { info, _, _ in
            if let info { Unmanaged<PrototypePixels>.fromOpaque(info).release() }
        }
        if provider == nil { retained.release() }
        return provider
    }
}

@MainActor
private final class PrototypeFrames {
    private var slots: [PrototypePixels] = []
    private let space = CGColorSpaceCreateDeviceRGB()
    private(set) var displayed: UInt64 = 0

    func next() -> (image: CGImage, top: Int, bottom: Int)? {
        guard aos_desktop_revision() != displayed else { return nil }
        var index = 0
        while index < slots.count && !isKnownUniquelyReferenced(&slots[index]) { index += 1 }
        if index == slots.count {
            guard index < 3 else { return nil }
            slots.append(PrototypePixels())
        }
        let slot = slots[index]
        var top = 0, bottom = 0
        let revision = aos_desktop_sync_frame(slot.address, slot.revision, displayed, &top, &bottom)
        guard revision != displayed else { return nil }
        slot.revision = revision
        let bitmap = CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.noneSkipFirst.rawValue
        guard let provider = slot.provider(),
              let image = CGImage(width: Int(AOS_DESKTOP_WIDTH), height: Int(AOS_DESKTOP_HEIGHT),
                                  bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: Int(AOS_DESKTOP_WIDTH) * 4,
                                  space: space, bitmapInfo: CGBitmapInfo(rawValue: bitmap),
                                  provider: provider, decode: nil, shouldInterpolate: false, intent: .defaultIntent)
        else { return nil }
        displayed = revision
        return (image, top, bottom)
    }
}

@MainActor
final class DesktopCanvas: NSView {
    var linuxDesktop: LinuxDesktopProcess?
    var onTick: (() -> Void)?
    var onAttach: ((DesktopCanvas) -> Void)?
    weak var mediaSurface: DesktopMediaSurface?
    var panelSize: CGSize { (linuxDesktop?.displayMode ?? .fallback).size }
    private lazy var prototypeFrames = PrototypeFrames()
    private var image: NSImage?
    private static let prototypeChanged = Notification.Name("AgenticOS.prototypeChanged")
    var refreshPolicy: DesktopRefreshPolicy = .automatic {
        didSet { if oldValue != refreshPolicy { refreshRate.policy = refreshPolicy } }
    }
    var scaling: DesktopScaling = .smooth {
        didSet {
            if scaling != oldValue { presenter?.scaling = scaling }
        }
    }
    private var presenter: AppleDesktopPresenter?
    private var metalLayer: CAMetalLayer?
    private lazy var refreshRate = AppleDesktopRefresh { [weak self] rate, interval in
        self?.presenter?.setRefresh(rate, interval: interval)
        self?.linuxDesktop?.setDisplayRefresh(rate)
    }
    private var pointerTracking: NSTrackingArea?
    private var keyboard = DesktopKeyboard()

    override var isFlipped: Bool { true }
    override var wantsUpdateLayer: Bool { linuxDesktop != nil }
    override var acceptsFirstResponder: Bool { true }
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    var panelRect: CGRect {
        desktopPanelRect(source: panelSize, in: bounds, fillsScreen: linuxDesktop?.tracksWindow == true)
    }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        NotificationCenter.default.removeObserver(self, name: NSWindow.didChangeOcclusionStateNotification, object: nil)
        NotificationCenter.default.removeObserver(self, name: NSWindow.didChangeScreenNotification, object: nil)
        NotificationCenter.default.removeObserver(self, name: NSApplication.didChangeScreenParametersNotification, object: nil)
        refreshRate.stop()
        NotificationCenter.default.removeObserver(self, name: Self.prototypeChanged, object: nil)
        presenter?.suspend()
        presenter = nil
        metalLayer?.removeFromSuperlayer()
        metalLayer = nil
        linuxDesktop?.onUpdate = nil
        linuxDesktop?.onDisplayModeChanged = nil
        guard let window else {
            linuxDesktop?.setDisplayVisible(false)
            return
        }
        setAccessibilityElement(true)
        setAccessibilityRole(.image)
        setAccessibilityLabel("AgenticOS 原生桌面")
        setAccessibilityIdentifier("native-desktop")
        window.makeFirstResponder(self)
        if let linuxDesktop {
            attachMetal(linuxDesktop)
        } else {
            NotificationCenter.default.addObserver(self, selector: #selector(updatePrototypeFrame),
                                                   name: Self.prototypeChanged, object: nil)
            aos_desktop_observe {
                DispatchQueue.main.async {
                    NotificationCenter.default.post(name: DesktopCanvas.prototypeChanged, object: nil)
                }
            }
            // 視圖掛接前可能已有開機畫面或訊息。
            DispatchQueue.main.async { [weak self] in self?.updatePrototypeFrame() }
        }
        onAttach?(self)
    }

    private func attachMetal(_ desktop: LinuxDesktopProcess) {
        desktop.setWebViewContainer(window?.contentView)
        wantsLayer = true
        layerContentsRedrawPolicy = .onSetNeedsDisplay
        needsDisplay = true
        let metal = CAMetalLayer()
        metal.device = desktop.video.device
        metal.pixelFormat = .bgra8Unorm
        metal.framebufferOnly = true
        layer?.masksToBounds = true
        layer?.addSublayer(metal)
        metalLayer = metal
        let renderer = AppleDesktopPresenter(video: desktop.video, layer: metal) { [weak self] in
            guard let self, let metalLayer else { return false }
            return window?.occlusionState.contains(.visible) == true &&
                metalLayer.drawableSize.width > 0 && metalLayer.drawableSize.height > 0
        } firstFrame: { [weak desktop] duration in
            guard let desktop else { return }
            desktop.send(["diagnostic", "mac_metal_present device=\(desktop.video.device.name) gpu_ms=\(duration)"])
        }
        renderer.scaling = scaling
        presenter = renderer
        desktop.presenter = renderer
        desktop.video.updates.setEventHandler { [weak self] in self?.frameAvailable() }
        desktop.onUpdate = { [weak self] in self?.onTick?() }
        desktop.onDisplayModeChanged = { [weak self, weak desktop, weak renderer] in
            guard let desktop, let renderer else { return }
            desktop.video.updates.setEventHandler { [weak self] in self?.frameAvailable() }
            renderer.useVideo(desktop.video)
            self?.reportViewport()
        }
        NotificationCenter.default.addObserver(self, selector: #selector(screenChanged),
                                               name: NSWindow.didChangeScreenNotification, object: window)
        NotificationCenter.default.addObserver(self, selector: #selector(screenChanged),
                                               name: NSApplication.didChangeScreenParametersNotification, object: nil)
        screenChanged()
        NotificationCenter.default.addObserver(self, selector: #selector(updateVisibility),
                                               name: NSWindow.didChangeOcclusionStateNotification, object: window)
        updateVisibility()
        onTick?()
    }

    @objc private func screenChanged() {
        guard let screen = window?.screen else { return }
        let fixed = screen.minimumRefreshInterval == screen.maximumRefreshInterval ? screen.minimumRefreshInterval : nil
        refreshRate.configure(maximum: screen.maximumFramesPerSecond, fixedPeriod: fixed) { target, selector in
            self.displayLink(target: target, selector: selector)
        }
        reportViewport()
        if window?.occlusionState.contains(.visible) == true { refreshRate.frameAvailable() }
    }

    private func frameAvailable() {
        guard window?.occlusionState.contains(.visible) == true else { return }
        refreshRate.frameAvailable()
        presenter?.drawLatest()
    }

    @objc private func updateVisibility() {
        // 視窗被完全遮住或縮到 Dock 時暫停取得 drawable。再次可見時直接顯示最新畫格。
        let visible = window?.occlusionState.contains(.visible) == true
        linuxDesktop?.setDisplayVisible(visible)
        if visible {
            refreshRate.frameAvailable()
            presenter?.resume()
        } else {
            refreshRate.pause()
            presenter?.suspend()
        }
    }

    override func layout() {
        super.layout()
        mediaSurface?.layout()
        reportViewport()
        if linuxDesktop == nil { needsDisplay = true }
    }

    override func updateLayer() {
        // Metal 子圖層呈現桌面，未覆蓋的區域沿用底層背景色。
        layer?.backgroundColor = NSColor.black.cgColor
    }

    override func viewDidChangeBackingProperties() {
        super.viewDidChangeBackingProperties()
        reportViewport()
    }

    private func reportViewport() {
        guard let window, let presenter, let linuxDesktop, !bounds.isEmpty else { return }
        let scale = window.backingScaleFactor
        presenter.layout(in: bounds, scale: scale, fillsScreen: linuxDesktop.tracksWindow)
        linuxDesktop.viewportChanged(points: bounds.size, scale: scale)
    }

    @objc private func updatePrototypeFrame() {
        guard window != nil, linuxDesktop == nil else { return }
        defer { aos_desktop_acknowledge(prototypeFrames.displayed) }
        if aos_desktop_has_messages() { onTick?() }
        guard let (frame, top, bottom) = prototypeFrames.next() else { return }
        image = NSImage(cgImage: frame, size: panelSize)
        let area = panelRect
        let scale = area.height / panelSize.height
        let band = CGRect(x: area.minX, y: area.minY + CGFloat(top) * scale,
                          width: area.width, height: CGFloat(bottom - top) * scale)
        setNeedsDisplay(band.integral)
    }

    override func draw(_ dirtyRect: NSRect) {
        NSGraphicsContext.saveGraphicsState()
        defer { NSGraphicsContext.restoreGraphicsState() }
        NSBezierPath(rect: bounds).addClip()
        NSColor.black.setFill()
        dirtyRect.fill()
        image?.draw(in: panelRect, from: .zero, operation: .copy, fraction: 1, respectFlipped: true,
                    hints: [.interpolation: NSImageInterpolation.none])
    }

    override func mouseDown(with event: NSEvent) {
        window?.makeFirstResponder(self)
        pointer(event, down: true)
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        // inVisibleRect 會隨視圖更新範圍，縮窗時可以沿用原追蹤區。
        guard pointerTracking == nil else { return }
        let tracking = NSTrackingArea(rect: .zero, options: [.inVisibleRect, .activeInKeyWindow, .mouseMoved],
                                      owner: self, userInfo: nil)
        addTrackingArea(tracking)
        pointerTracking = tracking
    }

    override func mouseMoved(with event: NSEvent) { pointer(event, down: false) }
    override func mouseDragged(with event: NSEvent) { pointer(event, down: true, allowOutside: true) }
    override func mouseUp(with event: NSEvent) { pointer(event, down: false, allowOutside: true) }
    override func rightMouseDown(with event: NSEvent) {
        window?.makeFirstResponder(self)
        pointer(event, down: false, secondary: true)
    }

    private func pointer(_ event: NSEvent, down: Bool, allowOutside: Bool = false, secondary: Bool = false) {
        let position = convert(event.locationInWindow, from: nil)
        let area = panelRect
        guard area.width > 0, area.height > 0, allowOutside || area.contains(position) else { return }
        let x = position.x - area.minX, y = position.y - area.minY
        if let linuxDesktop {
            linuxDesktop.sendPointer(x: x / area.width, y: y / area.height, down: down, secondary: secondary)
        } else {
            _ = aos_desktop_pointer(Int32(x * panelSize.width / area.width), Int32(y * panelSize.height / area.height), down)
        }
    }

    override func scrollWheel(with event: NSEvent) {
        guard event.scrollingDeltaY != 0 else { return }
        let magnitude = min(max(Int(abs(event.scrollingDeltaY)), 1), 16)
        if let linuxDesktop { linuxDesktop.send(["scroll", event.scrollingDeltaY > 0 ? magnitude : -magnitude]) }
        else { _ = aos_desktop_scroll(Int32(event.scrollingDeltaY > 0 ? -magnitude : magnitude)) }
    }

    private var counterKeyHeld = false

    override func resignFirstResponder() -> Bool {
        counterKeyHeld = false
        if let linuxDesktop { keyboard.release(to: linuxDesktop) }
        return super.resignFirstResponder()
    }

    override func keyDown(with event: NSEvent) {
        if let linuxDesktop, event.keyCode == 3,
           counterKeyHeld || (!event.isARepeat && event.modifierFlags.intersection([.control, .option, .shift, .command]) == [.control, .option, .shift]) {
            if !counterKeyHeld { linuxDesktop.frameCounter.visible.toggle() }
            counterKeyHeld = true
            return
        }
        if let linuxDesktop, keyboard.keyDown(event, to: linuxDesktop) { return }
        if event.modifierFlags.contains(.command) {
            if event.charactersIgnoringModifiers == "v", let text = NSPasteboard.general.string(forType: .string) {
                insert(text)
            } else {
                super.keyDown(with: event)
            }
            return
        }
        if linuxDesktop != nil {
            super.keyDown(with: event)
        } else if let key = DesktopKeyboard.specialKeys[event.keyCode] {
            _ = aos_desktop_key(key)
        } else if let text = event.characters, !event.modifierFlags.contains(.control) {
            insert(text)
        } else {
            super.keyDown(with: event)
        }
    }

    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        guard linuxDesktop != nil, window?.firstResponder === self,
              event.modifierFlags.intersection([.command, .control, .option, .shift]) == .command,
              let key = event.charactersIgnoringModifiers, ["a", "c", "v", "x"].contains(key) else {
            return super.performKeyEquivalent(with: event)
        }
        keyDown(with: event)
        return true
    }

    override func keyUp(with event: NSEvent) {
        if counterKeyHeld && event.keyCode == 3 {
            counterKeyHeld = false
            return
        }
        if let linuxDesktop {
            keyboard.keyUp(event, to: linuxDesktop)
        } else {
            super.keyUp(with: event)
        }
    }

    override func flagsChanged(with event: NSEvent) {
        if let linuxDesktop { keyboard.forwardModifiers(event.modifierFlags, to: linuxDesktop) }
        else { super.flagsChanged(with: event) }
    }

    private func insert(_ text: String) {
        let printable = String(text.unicodeScalars.filter { !CharacterSet.controlCharacters.contains($0) })
        guard !printable.isEmpty else { return }
        if let linuxDesktop { linuxDesktop.send(["frame", "V", printable]) }
        else { _ = printable.withCString { aos_desktop_text($0) } }
    }
}

@MainActor
private struct DesktopKeyboard {
    private var forwardedModifiers: NSEvent.ModifierFlags = []
    private var held: [UInt16: UInt32] = [:]

    // 共用客體的配置，遠端傳來的文字才會對應到與本機按鍵相同的掃描碼。
    private static let strokes: [UInt8: (scan: UInt32, shift: Bool)] = {
        var map: [UInt8: (UInt32, Bool)] = [8: (14, false), 127: (14, false), 9: (15, false),
                                           10: (28, false), 13: (28, false)]
        for scan in UInt32(2)...57 where scan != 55 { // 不使用數字鍵盤的乘號
            for shift in [false, true] {
                let byte = aos_desktop_key_character(scan, shift)
                if byte >= 32, map[byte] == nil { map[byte] = (scan, shift) }
            }
        }
        return map
    }()

    mutating func keyDown(_ event: NSEvent, to desktop: LinuxDesktopProcess) -> Bool {
        let code = event.keyCode, flags = event.modifierFlags
        let special = Self.specialKeys[code]
        let scan = special ?? Self.printableKeys[code]
        // 遠端輸入可能共用同一個虛擬鍵碼，甚至一次傳送多個字元。
        // 僅在一般文字與實體鍵不符時補送完整按放，避免把文字送入其他編輯器或剪貼簿。
        if special == nil, flags.intersection([.command, .control, .option, .numericPad]).isEmpty,
           let text = event.characters, !text.isEmpty,
           text.utf8.count > 1 || scan.map({ aos_desktop_key_character($0, flags.contains(.shift)) }) != text.utf8.first {
            if let old = held.removeValue(forKey: code) { desktop.send(["key", old, 0]) }
            // 不可捨棄無法表示的字元後繼續送出殘缺的字串。
            guard text.utf8.allSatisfy({ Self.strokes[$0] != nil }) else { return true }
            for byte in text.utf8 {
                guard let stroke = Self.strokes[byte] else { continue }
                var adjusted = flags
                if stroke.shift { adjusted.insert(.shift) } else { adjusted.remove(.shift) }
                forwardModifiers(adjusted, to: desktop)
                desktop.send(["key", stroke.scan, 1])
                desktop.send(["key", stroke.scan, 0])
            }
            forwardModifiers(flags, to: desktop)
            return true
        }
        guard let scan else { return false }
        forwardModifiers(flags, to: desktop)
        held[code] = scan
        desktop.send(["key", scan, event.isARepeat ? 2 : 1])
        return true
    }

    mutating func keyUp(_ event: NSEvent, to desktop: LinuxDesktopProcess) {
        if let scan = held.removeValue(forKey: event.keyCode) { desktop.send(["key", scan, 0]) }
        forwardModifiers(event.modifierFlags, to: desktop)
    }

    mutating func release(to desktop: LinuxDesktopProcess) {
        for scan in held.values { desktop.send(["key", scan, 0]) }
        held.removeAll()
        forwardModifiers([], to: desktop)
    }

    mutating func forwardModifiers(_ flags: NSEvent.ModifierFlags, to linuxDesktop: LinuxDesktopProcess) {
        let modifiers: [(NSEvent.ModifierFlags, UInt32)] = [(.shift, 42), (.control, 29), (.option, 56), (.command, 125)]
        for (flag, key) in modifiers where flags.contains(flag) != forwardedModifiers.contains(flag) {
            linuxDesktop.send(["key", key, flags.contains(flag) ? 1 : 0])
        }
        forwardedModifiers = flags
    }

    private static let printableKeys: [UInt16: UInt32] = [
        0: 30, 1: 31, 2: 32, 3: 33, 4: 35, 5: 34, 6: 44, 7: 45, 8: 46, 9: 47,
        11: 48, 12: 16, 13: 17, 14: 18, 15: 19, 16: 21, 17: 20, 18: 2, 19: 3,
        20: 4, 21: 5, 22: 7, 23: 6, 24: 13, 25: 10, 26: 8, 27: 12, 28: 9, 29: 11,
        30: 27, 31: 24, 32: 22, 33: 26, 34: 23, 35: 25, 37: 38, 38: 36, 39: 40,
        40: 37, 41: 39, 42: 43, 43: 51, 44: 53, 45: 49, 46: 50, 47: 52, 49: 57, 50: 41,
        65: 83, 67: 55, 69: 78, 75: 98, 78: 74, 81: 117, 82: 82, 83: 79, 84: 80,
        85: 81, 86: 75, 87: 76, 88: 77, 89: 71, 91: 72, 92: 73, 95: 121
    ]

    static let specialKeys: [UInt16: UInt32] = [
        36: 28, 71: 69, 76: 96, 48: 15, 51: 14, 53: 1, 117: 111,
        123: 105, 124: 106, 125: 108, 126: 103, 115: 102, 119: 107, 116: 104, 121: 109,
        122: 59, 120: 60, 99: 61, 118: 62, 96: 63, 97: 64, 98: 65, 100: 66,
        101: 67, 109: 68, 103: 87, 111: 88
    ]
}
#endif
