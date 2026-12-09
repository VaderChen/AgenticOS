#if os(macOS)
import AppKit
import SwiftUI

struct DesktopCanvasSurface: NSViewRepresentable {
    var linuxDesktop: LinuxDesktopProcess?
    var onTick: () -> Void
    var onAttach: (DesktopCanvas) -> Void

    func makeNSView(context: Context) -> DesktopCanvas {
        let view = DesktopCanvas()
        view.linuxDesktop = linuxDesktop
        view.onTick = onTick
        view.onAttach = onAttach
        return view
    }

    func updateNSView(_ view: DesktopCanvas, context: Context) {
        view.linuxDesktop = linuxDesktop
        view.onTick = onTick
        view.onAttach = onAttach
    }
}

@MainActor
final class DesktopCanvas: NSView {
    var linuxDesktop: LinuxDesktopProcess?
    var onTick: (() -> Void)?
    var onAttach: ((DesktopCanvas) -> Void)?
    var panelSize: CGSize { (linuxDesktop?.displayMode ?? .fallback).size }
    private var pixels = [UInt32](repeating: 0, count: Int(AOS_DESKTOP_WIDTH * AOS_DESKTOP_HEIGHT))
    private var revision: UInt64 = 0
    private var image: NSImage?
    private var timer: Timer?
    private var pointerTracking: NSTrackingArea?
    private var forwardedModifiers: NSEvent.ModifierFlags = []

    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { true }
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    var panelRect: CGRect {
        let scale = min(bounds.width / panelSize.width, bounds.height / panelSize.height)
        let size = CGSize(width: panelSize.width * scale, height: panelSize.height * scale)
        return CGRect(x: (bounds.width - size.width) * 0.5, y: (bounds.height - size.height) * 0.5,
                      width: size.width, height: size.height)
    }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        timer?.invalidate()
        timer = nil
        guard let window else { return }
        setAccessibilityElement(true)
        setAccessibilityRole(.image)
        setAccessibilityLabel("AgenticOS 原生桌面")
        setAccessibilityIdentifier("native-desktop")
        window.makeFirstResponder(self)
        let refresh = window.screen?.maximumFramesPerSecond ?? 60
        if refresh > 0 { linuxDesktop?.send(["display-refresh", refresh * 1000]) }
        let tick = Timer(timeInterval: 1.0 / Double(max(refresh, 1)), repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.updateFrame() }
        }
        RunLoop.main.add(tick, forMode: .common)
        timer = tick
        onAttach?(self)
    }

    private func updateFrame() {
        onTick?()
        let data: Data
        if let linuxDesktop {
            guard let frame = linuxDesktop.nextFrame(size: linuxDesktop.displayMode.byteCount) else { return }
            data = frame
        } else {
            let next = aos_desktop_pixels(&pixels, revision)
            guard next != revision else { return }
            revision = next
            data = pixels.withUnsafeBytes { Data($0) }
        }
        let bitmap = CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.noneSkipFirst.rawValue
        guard let provider = CGDataProvider(data: data as CFData),
              let frame = CGImage(width: Int(panelSize.width), height: Int(panelSize.height),
                                  bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: Int(panelSize.width) * 4,
                                  space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGBitmapInfo(rawValue: bitmap),
                                  provider: provider, decode: nil, shouldInterpolate: linuxDesktop != nil, intent: .defaultIntent)
        else { return }
        image = NSImage(cgImage: frame, size: panelSize)
        needsDisplay = true
    }

    override func draw(_ dirtyRect: NSRect) {
        NSColor.black.setFill()
        dirtyRect.fill()
        image?.draw(in: panelRect, from: .zero, operation: .copy, fraction: 1, respectFlipped: true,
                    hints: [.interpolation: linuxDesktop == nil ? NSImageInterpolation.none : .high])
    }

    override func mouseDown(with event: NSEvent) {
        window?.makeFirstResponder(self)
        pointer(event, down: true)
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        if let pointerTracking { removeTrackingArea(pointerTracking) }
        let tracking = NSTrackingArea(rect: .zero, options: [.inVisibleRect, .activeInKeyWindow, .mouseMoved],
                                      owner: self, userInfo: nil)
        addTrackingArea(tracking)
        pointerTracking = tracking
    }

    override func mouseMoved(with event: NSEvent) { pointer(event, down: false) }
    override func mouseDragged(with event: NSEvent) { pointer(event, down: true, allowOutside: true) }
    override func mouseUp(with event: NSEvent) { pointer(event, down: false, allowOutside: true) }

    private func pointer(_ event: NSEvent, down: Bool, allowOutside: Bool = false) {
        let position = convert(event.locationInWindow, from: nil)
        let area = panelRect
        guard area.width > 0, area.height > 0, allowOutside || area.contains(position) else { return }
        let x = (position.x - area.minX) * panelSize.width / area.width
        let y = (position.y - area.minY) * panelSize.height / area.height
        if let linuxDesktop { linuxDesktop.send(["pointer", Int(x), Int(y), down]) }
        else { _ = aos_desktop_pointer(Int32(x), Int32(y), down) }
    }

    override func scrollWheel(with event: NSEvent) {
        guard event.scrollingDeltaY != 0 else { return }
        let magnitude = min(max(Int(abs(event.scrollingDeltaY)), 1), 16)
        if let linuxDesktop { linuxDesktop.send(["scroll", event.scrollingDeltaY > 0 ? magnitude : -magnitude]) }
        else { _ = aos_desktop_scroll(Int32(event.scrollingDeltaY > 0 ? -magnitude : magnitude)) }
    }

    override func keyDown(with event: NSEvent) {
        if event.modifierFlags.contains(.command) {
            if event.charactersIgnoringModifiers == "v", let text = NSPasteboard.general.string(forType: .string) {
                insert(text)
            } else {
                super.keyDown(with: event)
            }
            return
        }
        if let linuxDesktop, let key = Self.linuxKey(event.keyCode) {
            forwardModifiers(event.modifierFlags, to: linuxDesktop)
            linuxDesktop.send(["key", key, event.isARepeat ? 2 : 1])
        } else if linuxDesktop != nil {
            super.keyDown(with: event)
        } else if let key = Self.specialKeys[event.keyCode] {
            _ = aos_desktop_key(key)
        } else if let text = event.characters, !event.modifierFlags.contains(.control) {
            insert(text)
        } else {
            super.keyDown(with: event)
        }
    }

    override func keyUp(with event: NSEvent) {
        if let linuxDesktop, let key = Self.linuxKey(event.keyCode) {
            linuxDesktop.send(["key", key, 0])
            forwardModifiers(event.modifierFlags, to: linuxDesktop)
        } else {
            super.keyUp(with: event)
        }
    }

    override func flagsChanged(with event: NSEvent) {
        if let linuxDesktop { forwardModifiers(event.modifierFlags, to: linuxDesktop) }
        else { super.flagsChanged(with: event) }
    }

    private func forwardModifiers(_ flags: NSEvent.ModifierFlags, to linuxDesktop: LinuxDesktopProcess) {
        let modifiers: [(NSEvent.ModifierFlags, UInt32)] = [(.shift, 42), (.control, 29), (.option, 56)]
        for (flag, key) in modifiers where flags.contains(flag) != forwardedModifiers.contains(flag) {
            linuxDesktop.send(["key", key, flags.contains(flag) ? 1 : 0])
        }
        forwardedModifiers = flags
    }

    private func insert(_ text: String) {
        let printable = String(text.unicodeScalars.filter { !CharacterSet.controlCharacters.contains($0) })
        guard !printable.isEmpty else { return }
        if let linuxDesktop { linuxDesktop.send(["frame", "V", printable]) }
        else { _ = printable.withCString { aos_desktop_text($0) } }
    }

    private static func linuxKey(_ code: UInt16) -> UInt32? { specialKeys[code] ?? printableKeys[code] }

    private static let printableKeys: [UInt16: UInt32] = [
        0: 30, 1: 31, 2: 32, 3: 33, 4: 35, 5: 34, 6: 44, 7: 45, 8: 46, 9: 47,
        11: 48, 12: 16, 13: 17, 14: 18, 15: 19, 16: 21, 17: 20, 18: 2, 19: 3,
        20: 4, 21: 5, 22: 7, 23: 6, 24: 13, 25: 10, 26: 8, 27: 12, 28: 9, 29: 11,
        30: 27, 31: 24, 32: 22, 33: 26, 34: 23, 35: 25, 37: 38, 38: 36, 39: 40,
        40: 37, 41: 39, 42: 43, 43: 51, 44: 53, 45: 49, 46: 50, 47: 52, 49: 57, 50: 41
    ]

    private static let specialKeys: [UInt16: UInt32] = [
        36: 28, 76: 96, 48: 15, 51: 14, 53: 1, 117: 111,
        123: 105, 124: 106, 125: 108, 126: 103, 115: 102, 119: 107, 116: 104, 121: 109,
        122: 59, 120: 60, 99: 61, 118: 62, 96: 63, 97: 64, 98: 65, 100: 66,
        101: 67, 109: 68, 103: 87, 111: 88
    ]
}
#endif
