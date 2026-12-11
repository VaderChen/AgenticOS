#if os(macOS) || (os(iOS) && !targetEnvironment(simulator))
@preconcurrency import AVFoundation
import CoreImage
import Darwin
import ImageIO
import Metal
import WebKit
import os
#if os(macOS)
import AppKit
#else
import UIKit
#endif

final class AppleWallpaperMailbox: @unchecked Sendable {
    let handle: UnsafeMutableRawPointer

    init?() {
        guard let handle = aos_wallpaper_mailbox_create() else { return nil }
        self.handle = handle
    }

    deinit { aos_wallpaper_mailbox_destroy(handle) }
}

final class AppleWallpaperStream: @unchecked Sendable {
    private let mailbox: AppleWallpaperMailbox
    private let generation: UInt32

    init(_ mailbox: AppleWallpaperMailbox) {
        self.mailbox = mailbox
        self.generation = aos_wallpaper_begin(mailbox.handle)
    }

    deinit { aos_wallpaper_end(mailbox.handle, generation) }

    func offer(_ pixels: any MTLBuffer) -> UInt32 {
        aos_wallpaper_offer(mailbox.handle, generation, Unmanaged.passUnretained(pixels as AnyObject).toOpaque())
    }
}

private final class MetalWallpaperFrames {
    private let queue: any MTLCommandQueue
    private let context: CIContext
    private let texture: any MTLTexture
    private let slots: [any MTLBuffer]
    private var next = 0

    init?(width: Int, height: Int) {
        guard let device = MTLCreateSystemDefaultDevice(), let queue = device.makeCommandQueue() else { return nil }
        let descriptor = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm,
                                                                  width: width, height: height, mipmapped: false)
        descriptor.storageMode = .private
        descriptor.usage = [.shaderWrite, .renderTarget]
        let bytes = width*height*4
        guard let texture = device.makeTexture(descriptor: descriptor),
              let first = device.makeBuffer(length: bytes, options: .storageModePrivate),
              let second = device.makeBuffer(length: bytes, options: .storageModePrivate) else { return nil }
        self.queue = queue
        self.context = CIContext(mtlCommandQueue: queue, options: [.cacheIntermediates: false])
        self.texture = texture
        self.slots = [first, second]
    }

    func render(_ image: CIImage, bounds: CGRect, colorSpace: CGColorSpace) -> (any MTLBuffer)? {
        guard let command = queue.makeCommandBuffer() else { return nil }
        // 對齊原本點陣輸出的列順序。Metal 紋理和 Core Image 點陣的第一列位於相反方向。
        let oriented = image.transformed(by: CGAffineTransform(a: 1, b: 0, c: 0, d: -1,
                                                              tx: 0, ty: bounds.minY+bounds.maxY))
        context.render(oriented, to: texture, commandBuffer: command, bounds: bounds, colorSpace: colorSpace)
        guard let blit = command.makeBlitCommandEncoder() else { return nil }
        let pixels = slots[next]
        blit.copy(from: texture, sourceSlice: 0, sourceLevel: 0, sourceOrigin: MTLOrigin(),
                  sourceSize: MTLSize(width: texture.width, height: texture.height, depth: 1),
                  to: pixels, destinationOffset: 0, destinationBytesPerRow: texture.width*4,
                  destinationBytesPerImage: 0)
        blit.endEncoding()
        command.commit()
        command.waitUntilCompleted()
        guard command.status == .completed else { return nil }
        // 收到客體確認後才會產生下一幀。合成器仍持有目前畫格，所以交替使用兩份顯存。
        next ^= 1
        return pixels
    }
}

enum GuestWallpaper {
    static func open(_ fd: Int32, path: String, width: Int, height: Int, fill: Bool, delta: Bool,
                     stream: AppleWallpaperStream?, displayPeriod: OSAllocatedUnfairLock<Double>) {
        guard (1...640).contains(width), (1...360).contains(height) else {
            Darwin.close(fd)
            return
        }
        let url = URL(fileURLWithPath: path)
        guard prepareSocket(fd) else {
            Darwin.close(fd)
            return
        }
        if url.pathExtension.lowercased() == "gif" {
            DispatchQueue.global(qos: .utility).async {
                let display = WallpaperFrames(fd, width: width, height: height, fill: fill, delta: delta)
                display.playGIF(url)
            }
            return
        }
        Task.detached(priority: .utility) {
            let asset = AVURLAsset(url: url)
            do {
                guard let track = try await asset.loadTracks(withMediaType: .video).first else {
                    Darwin.close(fd)
                    return
                }
                let orientation = try await track.load(.preferredTransform)
                DispatchQueue.global(qos: .utility).async {
                    let display = WallpaperFrames(fd, width: width, height: height, fill: fill, delta: delta,
                                                  stream: stream, displayPeriod: stream == nil ? nil : displayPeriod)
                    display.play(asset, track: track, orientation: orientation)
                }
            } catch {
                Darwin.close(fd)
            }
        }
    }

    fileprivate static func prepareSocket(_ fd: Int32) -> Bool {
        _ = fcntl(fd, F_SETNOSIGPIPE, 1)
        // 背景送圖會送完同一畫格，主執行緒仍可獨立操作。
        let flags = fcntl(fd, F_GETFL)
        return flags >= 0 && fcntl(fd, F_SETFL, flags & ~O_NONBLOCK) == 0
    }

}

// 像素緩衝區只在同一個播放工作讀寫。從主執行緒停止時只關閉 socket 的收發。
private final class WallpaperFrames: @unchecked Sendable {
    private let fd: Int32
    private let area: CGRect
    private let fill: Bool
    private let delta: Bool
    private let stream: AppleWallpaperStream?
    private let displayPeriod: OSAllocatedUnfairLock<Double>?
    private lazy var shared = MetalWallpaperFrames(width: Int(area.width), height: Int(area.height))
    private lazy var context: CIContext = {
        let options: [CIContextOption: Any] = [.cacheIntermediates: false]
        if let gpu = MTLCreateSystemDefaultDevice() { return CIContext(mtlDevice: gpu, options: options) }
        return CIContext(options: options)
    }()
    private let colorSpace = CGColorSpace(name: CGColorSpace.sRGB)!
    private let background = CIImage(color: .black)
    private var bytes: [UInt8]
    private var previous = [UInt8]()
    private let header: [UInt32]
    private let interval = 1.0 / 24.0

    init(_ fd: Int32, width: Int, height: Int, fill: Bool, delta: Bool, stream: AppleWallpaperStream? = nil,
         displayPeriod: OSAllocatedUnfairLock<Double>? = nil) {
        self.fd = fd
        self.area = CGRect(x: 0, y: 0, width: width, height: height)
        self.fill = fill
        self.delta = delta
        self.stream = stream
        self.displayPeriod = displayPeriod
        self.bytes = [UInt8](repeating: 0, count: stream == nil ? width * height * 4 : 0)
        self.header = [UInt32(MEDIA_FRAME), UInt32(width), UInt32(height), 0]
    }

    deinit { Darwin.close(fd) }

    func stop() { shutdown(fd, SHUT_RDWR) }

    func alive(until deadline: Double = 0) -> Bool {
        var descriptor = pollfd(fd: fd, events: Int16(POLLIN), revents: 0)
        repeat {
            let remaining = max(0, deadline - ProcessInfo.processInfo.systemUptime)
            let result = poll(&descriptor, 1, Int32(min(Double(Int32.max), ceil(remaining * 1000))))
            if result > 0 || (result < 0 && errno != EINTR) { return false }
        } while ProcessInfo.processInfo.systemUptime < deadline
        return true
    }

    private func send(_ data: UnsafeRawBufferPointer) -> Bool {
        guard let start = data.baseAddress else { return false }
        var offset = 0
        while offset < data.count {
            let count = Darwin.write(fd, start.advanced(by: offset), data.count - offset)
            if count < 0 && errno == EINTR { continue }
            if count <= 0 { return false }
            offset += count
        }
        return true
    }

    private func awaitFrameAcknowledgment() -> Bool {
        var descriptor = pollfd(fd: fd, events: Int16(POLLIN), revents: 0)
        let end = ProcessInfo.processInfo.systemUptime + 4
        while ProcessInfo.processInfo.systemUptime < end {
            let delay = Int32(max(1, ceil((end - ProcessInfo.processInfo.systemUptime)*1000)))
            let ready = poll(&descriptor, 1, delay)
            if ready < 0 && errno == EINTR { continue }
            guard ready > 0, descriptor.revents & Int16(POLLIN) != 0 else { return false }
            var ack: UInt8 = 0
            let count = Darwin.read(fd, &ack, 1)
            if count < 0 && errno == EINTR { continue }
            return count == 1 && ack == UInt8(MEDIA_WALLPAPER_ACK)
        }
        return false
    }

    private func placement(_ source: CGSize) -> CGRect {
        let xScale = area.width / source.width
        let yScale = area.height / source.height
        let scale = fill ? max(xScale, yScale) : min(xScale, yScale)
        let size = CGSize(width: source.width*scale, height: source.height*scale)
        return CGRect(x: (area.width-size.width)/2, y: (area.height-size.height)/2,
                      width: size.width, height: size.height)
    }

    private func publish(_ pixels: [UInt8], deduplicate: Bool = false) -> Publication {
        guard delta || deduplicate else {
            return header.withUnsafeBytes(send) && pixels.withUnsafeBytes(send) ? .changed : .closed
        }
        if previous.isEmpty {
            guard header.withUnsafeBytes(send), pixels.withUnsafeBytes(send) else { return .closed }
            previous = Array(repeating: 0, count: pixels.count)
            previous.withUnsafeMutableBytes { destination in
                pixels.withUnsafeBytes { destination.copyMemory(from: $0) }
            }
            return .changed
        }
        let span = previous.withUnsafeBytes { before in
            pixels.withUnsafeBytes { after in
                aos_web_changed_pixels(before.baseAddress, after.baseAddress, UInt32(pixels.count / 4))
            }
        }
        if span.count == 0 { return .unchanged }
        let patch = delta && Int(span.count) * 4 < pixels.count
        let packet = patch ? [UInt32(MEDIA_WALLPAPER_PATCH), span.start, span.count, 0] : header
        let range = patch ? Int(span.start)*4..<Int(span.start+span.count)*4 : 0..<pixels.count
        guard packet.withUnsafeBytes(send) else { return .closed }
        return pixels.withUnsafeBytes { source in
            let payload = UnsafeRawBufferPointer(rebasing: source[range])
            guard send(payload) else { return .closed }
            previous.withUnsafeMutableBytes { destination in
                UnsafeMutableRawBufferPointer(rebasing: destination[range]).copyMemory(from: payload)
            }
            return .changed
        }
    }

    private func draw(_ image: CIImage, orientation: CGAffineTransform) -> Bool {
        let decoded = image.extent
        let source = decoded.applying(orientation)
        guard source.width > 0, source.height > 0, !source.isInfinite else { return false }
        let fitted = placement(source.size)
        let scale = fitted.width/source.width
        // 影片軌道的轉向以左上為原點。轉入 Core Image 座標後一起套用縮放及位置。
        let input = CGAffineTransform(a: 1, b: 0, c: 0, d: -1, tx: 0, ty: decoded.minY+decoded.maxY)
        let placement = CGAffineTransform(a: scale, b: 0, c: 0, d: -scale,
                                         tx: fitted.minX-source.minX*scale, ty: fitted.minY+source.maxY*scale)
        let output = image.transformed(by: input.concatenating(orientation).concatenating(placement))
            .composited(over: background).cropped(to: area)
        if let stream {
            guard let pixels = shared?.render(output, bounds: area, colorSpace: colorSpace) else { return false }
            let ticket = stream.offer(pixels)
            guard ticket != 0 else { return false }
            let packet = [UInt32(MEDIA_WALLPAPER_SHARE), UInt32(area.width), UInt32(area.height), ticket]
            return packet.withUnsafeBytes(send) && awaitFrameAcknowledgment()
        }
        bytes.withUnsafeMutableBytes { data in
            if let destination = data.baseAddress {
                context.render(output, toBitmap: destination, rowBytes: Int(area.width) * 4,
                               bounds: area, format: .BGRA8, colorSpace: colorSpace)
            }
        }
        return publish(bytes) != .closed
    }

    private func drawGIF(_ image: CGImage) -> Bool {
        let size = CGSize(width: image.width, height: image.height)
        return renderBitmap(image, in: placement(size)) && publish(bytes) != .closed
    }

    private func renderBitmap(_ image: CGImage, in fitted: CGRect) -> Bool {
        let width = Int(area.width)
        let height = Int(area.height)
        let format = CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.premultipliedFirst.rawValue
        return bytes.withUnsafeMutableBytes { data in
            guard let bitmap = CGContext(data: data.baseAddress, width: width, height: height,
                                         bitsPerComponent: 8, bytesPerRow: width*4,
                                         space: colorSpace, bitmapInfo: format) else { return false }
            bitmap.setFillColor(CGColor(gray: 0, alpha: 1))
            bitmap.fill(area)
            bitmap.interpolationQuality = .high
            bitmap.draw(image, in: fitted)
            return true
        }
    }

    // SVG 已由 WebKit 依指定的填滿或符合方式排版。
    enum Publication { case changed, unchanged, closed }

    func publishSVG(_ image: CGImage) -> Publication {
        guard renderBitmap(image, in: area) else { return .closed }
        return publish(bytes, deduplicate: true)
    }

    func play(_ asset: AVURLAsset, track: AVAssetTrack, orientation: CGAffineTransform) {
        while alive() {
            guard let reader = try? AVAssetReader(asset: asset) else { return }
            var settings: [String: Any] = [
                kCVPixelBufferPixelFormatTypeKey as String:
                    kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
                kCVPixelBufferIOSurfacePropertiesKey as String: [:]
            ]
            if stream != nil { settings[kCVPixelBufferMetalCompatibilityKey as String] = true }
            let output = AVAssetReaderTrackOutput(track: track, outputSettings: settings)
            output.alwaysCopiesSampleData = false
            guard reader.canAdd(output) else { return }
            reader.add(output)
            guard reader.startReading() else { return }
            let start = ProcessInfo.processInfo.systemUptime
            var first: Double?
            var next = 0.0
            var duration = interval
            while reader.status == .reading && alive() {
                let more = autoreleasepool {
                    guard let sample = output.copyNextSampleBuffer() else { return false }
                    let timestamp = CMSampleBufferGetPresentationTimeStamp(sample).seconds
                    guard timestamp.isFinite else { return true }
                    if first == nil { first = timestamp }
                    let time = timestamp - (first ?? timestamp)
                    let seconds = CMSampleBufferGetDuration(sample).seconds
                    duration = time + (seconds.isFinite && seconds > 0 ? seconds : interval)
                    // 保留來源時間戳。顯存直送依實際更新率取樣，逐像素傳輸維持原本的上限。
                    let period = displayPeriod?.withLock { $0 } ?? interval
                    let eligibleTime = time + min(0.002, period * 0.12)
                    guard eligibleTime >= next else { return true }
                    next += (floor((eligibleTime - next) / period) + 1) * period
                    guard let buffer = CMSampleBufferGetImageBuffer(sample), alive(until: start + time) else {
                        return false
                    }
                    return draw(CIImage(cvPixelBuffer: buffer), orientation: orientation)
                }
                if !more { break }
            }
            if first == nil || reader.status != .completed { reader.cancelReading(); return }
            if !alive(until: start + duration) { return }
        }
    }

    func playGIF(_ url: URL) {
        guard let source = CGImageSourceCreateWithURL(url as CFURL, nil) else { return }
        let count = CGImageSourceGetCount(source)
        if count < 2 { return }
        // 短動畫保留已縮放的畫格。超出預算時逐張解碼，記憶體用量不隨長動畫累積。
        let cacheLoop = count <= (8 * 1024 * 1024) / (bytes.count + 64)
        var cached = [(pixels: [UInt8], delay: Double)]()
        if cacheLoop { cached.reserveCapacity(count) }
        let options = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceThumbnailMaxPixelSize: Int(max(area.width, area.height) * 2),
            kCGImageSourceShouldCache: false
        ] as CFDictionary
        while alive() {
            for frame in 0..<count {
                let start = ProcessInfo.processInfo.systemUptime
                if frame < cached.count {
                    let saved = cached[frame]
                    guard publish(saved.pixels) != .closed, alive(until: start + saved.delay) else { return }
                    continue
                }
                let delay = autoreleasepool { () -> Double? in
                    guard let image = CGImageSourceCreateThumbnailAtIndex(source, frame, options),
                          drawGIF(image) else { return nil }
                    let properties = CGImageSourceCopyPropertiesAtIndex(source, frame, nil) as? [CFString: Any]
                    let gif = properties?[kCGImagePropertyGIFDictionary] as? [CFString: Double]
                    return gif?[kCGImagePropertyGIFUnclampedDelayTime] ?? gif?[kCGImagePropertyGIFDelayTime] ?? 0.1
                }
                guard let delay else { return }
                let duration = max(interval, delay)
                if cacheLoop { cached.append((bytes, duration)) }
                guard alive(until: start + duration) else { return }
            }
        }
    }
}
@MainActor
final class GuestSVGWallpaper: NSObject, WKNavigationDelegate {
    private var output: WallpaperFrames?
    private var peer: DispatchSourceRead?
    private let view: WKWebView
    private let width: Int
    private let fill: Bool
    private var playback: Task<Void, Never>?
    private var closed = false
    private var visible = true

    init?(fd: Int32, width: Int, height: Int, fill: Bool, delta: Bool, container: GuestWebViewContainer) {
        guard (1...640).contains(width), (1...360).contains(height), GuestWallpaper.prepareSocket(fd) else {
            Darwin.close(fd)
            return nil
        }
        let output = WallpaperFrames(fd, width: width, height: height, fill: fill, delta: delta)
        self.output = output
        self.width = width
        self.fill = fill
        let config = WKWebViewConfiguration()
        config.websiteDataStore = .nonPersistent()
        config.defaultWebpagePreferences.allowsContentJavaScript = false
        #if os(iOS)
        // 直接讓 WebKit 畫到所需的實體像素，避免快照再以不同倍率取樣。
        let scale = max(container.traitCollection.displayScale, 1)
        let bounds = CGRect(x: 0, y: 0, width: CGFloat(width) / scale, height: CGFloat(height) / scale)
        #else
        let bounds = CGRect(x: 0, y: 0, width: width, height: height)
        #endif
        view = WKWebView(frame: bounds, configuration: config)
        super.init()
        view.navigationDelegate = self
        // 此協定只向客體送圖，收到資料或 EOF 表示本次播放應結束。
        let peer = DispatchSource.makeReadSource(fileDescriptor: fd, queue: .main)
        peer.setEventHandler { [weak self] in self?.close() }
        peer.setCancelHandler { withExtendedLifetime(output) {} }
        self.peer = peer
        peer.activate()
        #if os(macOS)
        view.setAccessibilityElement(false)
        container.addSubview(view, positioned: .below, relativeTo: nil)
        #else
        view.isUserInteractionEnabled = false
        view.accessibilityElementsHidden = true
        container.insertSubview(view, at: 0)
        #endif
    }

    func load(_ path: String) {
        Task { [weak self] in
            let image = await Task.detached(priority: .utility) { Self.encodedImage(path) }.value
            guard let self, !self.closed else { return }
            guard let image, self.output?.alive() == true else { self.close(); return }
            let fit = self.fill ? "cover" : "contain"
            // SVG 以圖片載入，框架不提供網路、檔案來源或網站資料存取。
            let document = """
            <!doctype html><html><head><meta charset="utf-8">
            <meta name="viewport" content="width=device-width, initial-scale=1">
            <meta http-equiv="Content-Security-Policy" content="default-src 'none'; img-src data:; style-src 'unsafe-inline'">
            <style>body{margin:0;background:black}img{display:block;width:100vw;height:100vh;object-fit:\(fit)}</style>
            </head><body><img alt="" src="data:image/svg+xml;base64,\(image)"></body></html>
            """
            self.view.loadHTMLString(document, baseURL: nil)
        }
    }

    func setVisible(_ visible: Bool) {
        self.visible = visible
        view.isHidden = !visible
    }

    func close() {
        guard !closed else { return }
        closed = true
        peer?.cancel()
        peer = nil
        output?.stop()
        output = nil
        playback?.cancel()
        playback = nil
        view.navigationDelegate = nil
        view.stopLoading()
        view.removeFromSuperview()
    }

    private nonisolated static func encodedImage(_ path: String) -> String? {
        let limit = 2 * 1024 * 1024
        let fd = Darwin.open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC)
        guard fd >= 0 else { return nil }
        let file = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
        defer { try? file.close() }
        var info = stat()
        guard fstat(fd, &info) == 0, info.st_mode & S_IFMT == S_IFREG,
              info.st_size > 0, info.st_size <= limit,
              let data = try? file.read(upToCount: limit + 1),
              !data.isEmpty, data.count <= limit else { return nil }
        return data.base64EncodedString()
    }

    func webView(_ webView: WKWebView, didFinish navigation: WKNavigation!) {
        guard !closed, playback == nil else { return }
        playback = Task { [weak self] in await self?.play() }
    }

    func webView(_ webView: WKWebView, didFail navigation: WKNavigation!, withError error: Error) { close() }

    func webView(_ webView: WKWebView, didFailProvisionalNavigation navigation: WKNavigation!,
                 withError error: Error) { close() }

    func webViewWebContentProcessDidTerminate(_ webView: WKWebView) { close() }

    private func play() async {
        defer { close() }
        let valid = try? await view.evaluateJavaScript("document.images[0]?.naturalWidth > 0")
        guard valid as? Bool == true, let output else { return }
        let clock = ContinuousClock()
        let period = Duration.seconds(1.0 / 24)
        var deadline = clock.now
        var unchanged = 0
        #if os(iOS)
        var repaint = false
        #endif
        while !Task.isCancelled && output.alive() {
            if visible {
                #if os(iOS)
                // iPadOS 的 SVG 圖片更新可能只覆寫變動格。交替選用近乎等同的濾鏡，
                // 讓 WebKit 在取圖前重繪整個影像，清除動畫前一個位置的像素。
                repaint.toggle()
                let filter = repaint ? "opacity(99.99%)" : "none"
                do {
                    _ = try await view.evaluateJavaScript("document.images[0].style.filter = '\(filter)'")
                } catch { return }
                #endif
                let request = WKSnapshotConfiguration()
                request.rect = view.bounds
                #if os(macOS)
                request.snapshotWidth = NSNumber(value: width)
                let image = try? await view.takeSnapshot(configuration: request)
                let bitmap = image?.cgImage(forProposedRect: nil, context: nil, hints: nil)
                #else
                let bitmap = (try? await view.takeSnapshot(configuration: request))?.cgImage
                #endif
                guard !Task.isCancelled else { return }
                if !visible { continue }
                guard let bitmap else { return }
                let result = await withCheckedContinuation { continuation in
                    DispatchQueue.global(qos: .utility).async { [output] in
                        continuation.resume(returning: output.publishSVG(bitmap))
                    }
                }
                switch result {
                case .changed: unchanged = 0
                case .unchanged: unchanged = min(unchanged + 1, 12)
                case .closed: return
                }
            }
            let delay = visible && unchanged < 12 ? period : .milliseconds(100)
            deadline = max(deadline + delay, clock.now)
            do {
                try await clock.sleep(until: deadline, tolerance: .milliseconds(2))
            } catch { return }
        }
    }
}
#endif
