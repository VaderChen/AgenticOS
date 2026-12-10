#if os(macOS) || (os(iOS) && !targetEnvironment(simulator))
import QuartzCore
import SwiftUI

struct BootSplashView: View {
    enum Playback {
        case local, waitingForGuest, guest
    }

    var pixelScale: CGFloat? = nil
    var playback: Playback = .local
    @Environment(\.displayScale) private var displayScale
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @State private var started = Date.now
    @State private var player = BootSplashPlayer()

    var body: some View {
        GeometryReader { geometry in
            let scale = pixelScale ?? displayScale
            let mode = DesktopDisplayMode(points: geometry.size, scale: scale)
            Group {
                if playback == .guest && !reduceMotion {
                    Color.clear
                } else if playback == .local && !reduceMotion {
                    TimelineView(.periodic(from: started, by: 1.0 / 20)) { _ in
                        artwork(mode: mode, scale: scale, animate: true)
                    }
                } else {
                    artwork(mode: mode, scale: scale, animate: false)
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .accessibilityElement(children: .ignore)
            .accessibilityLabel("AgenticOS 開機動畫")
            .accessibilityValue(Text(verbatim: "\(mode.width)×\(mode.height)"))
            .accessibilityIdentifier("boot-animation")
        }
        .allowsHitTesting(false)
    }

    private func artwork(mode: DesktopDisplayMode, scale: CGFloat, animate: Bool) -> some View {
        ZStack {
            Color.black
            if let frame = player.frame(mode: mode, animate: animate) {
                Image(decorative: frame, scale: scale)
                    .resizable()
                    .interpolation(.high)
            }
        }
    }
}

@MainActor
private final class BootSplashPlayer {
    private var playback: BootSplashBuffer?
    private var image: CGImage?

    func frame(mode: DesktopDisplayMode, animate: Bool) -> CGImage? {
        let now = UInt64(CACurrentMediaTime() * 1_000)
        if playback?.mode.width != mode.width || playback?.mode.height != mode.height {
            playback = BootSplashBuffer(mode: mode, now: now)
            image = playback?.snapshot()
        } else if let playback, animate, boot_splash_update(playback.player, now) {
            image = playback.snapshot()
        }
        return image
    }
}

private final class BootSplashBuffer {
    let mode: DesktopDisplayMode
    let player: OpaquePointer
    private let pixels: UnsafeMutablePointer<UInt8>
    private let stride: Int

    init?(mode: DesktopDisplayMode, now: UInt64) {
        let stride = mode.width * 4
        let pixels = UnsafeMutablePointer<UInt8>.allocate(capacity: mode.byteCount)
        var panel = BootPanel(pixels: pixels, stride: stride, width: UInt32(mode.width), height: UInt32(mode.height),
                              bytes: 4, rotation: 0, red: BootChannel(offset: 16, bits: 8),
                              green: BootChannel(offset: 8, bits: 8), blue: BootChannel(offset: 0, bits: 8),
                              alpha: BootChannel(offset: 0, bits: 0), present: nil)
        guard let player = boot_splash_create(&panel, now) else {
            pixels.deallocate()
            return nil
        }
        self.mode = mode
        self.stride = stride
        self.pixels = pixels
        self.player = player
    }

    deinit {
        boot_splash_destroy(player)
        pixels.deallocate()
    }

    func snapshot() -> CGImage? {
        let data = Data(bytes: pixels, count: mode.byteCount)
        guard let provider = CGDataProvider(data: data as CFData),
              let colorSpace = CGColorSpace(name: CGColorSpace.sRGB) else { return nil }
        let bitmap = CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.noneSkipFirst.rawValue
        return CGImage(width: mode.width, height: mode.height, bitsPerComponent: 8, bitsPerPixel: 32,
                       bytesPerRow: stride, space: colorSpace, bitmapInfo: CGBitmapInfo(rawValue: bitmap),
                       provider: provider, decode: nil, shouldInterpolate: true, intent: .defaultIntent)
    }
}
#endif
