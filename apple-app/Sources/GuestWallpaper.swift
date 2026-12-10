#if os(macOS) || (os(iOS) && !targetEnvironment(simulator))
@preconcurrency import AVFoundation
import CoreImage
import Darwin
import ImageIO
import Metal

enum GuestWallpaper {
    static func open(_ fd: Int32, path: String, width: Int, height: Int, fill: Bool) {
        guard (1...640).contains(width), (1...360).contains(height) else {
            Darwin.close(fd)
            return
        }
        let url = URL(fileURLWithPath: path)
        _ = fcntl(fd, F_SETNOSIGPIPE, 1)
        // 相容層提供非阻塞的 socket。背景送圖需要完整送出同一畫格再前進。
        let flags = fcntl(fd, F_GETFL)
        guard flags >= 0, fcntl(fd, F_SETFL, flags & ~O_NONBLOCK) == 0 else {
            Darwin.close(fd)
            return
        }
        if url.pathExtension.lowercased() == "gif" {
            DispatchQueue.global(qos: .utility).async {
                let display = WallpaperFrames(fd, width: width, height: height, fill: fill)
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
                    let display = WallpaperFrames(fd, width: width, height: height, fill: fill)
                    display.play(asset, track: track, orientation: orientation)
                }
            } catch {
                Darwin.close(fd)
            }
        }
    }
}

private final class WallpaperFrames {
    private let fd: Int32
    private let area: CGRect
    private let fill: Bool
    private lazy var context: CIContext = {
        let options: [CIContextOption: Any] = [.cacheIntermediates: false]
        if let gpu = MTLCreateSystemDefaultDevice() { return CIContext(mtlDevice: gpu, options: options) }
        return CIContext(options: options)
    }()
    private let colorSpace = CGColorSpace(name: CGColorSpace.sRGB)!
    private let background = CIImage(color: .black)
    private var bytes: [UInt8]
    private let header: [UInt32]
    private let interval = 1.0 / 24.0

    init(_ fd: Int32, width: Int, height: Int, fill: Bool) {
        self.fd = fd
        self.area = CGRect(x: 0, y: 0, width: width, height: height)
        self.fill = fill
        self.bytes = [UInt8](repeating: 0, count: width * height * 4)
        self.header = [1, UInt32(width), UInt32(height), 0]
    }

    deinit { Darwin.close(fd) }

    private func alive(until deadline: Double = 0) -> Bool {
        var descriptor = pollfd(fd: fd, events: Int16(POLLIN), revents: 0)
        repeat {
            let remaining = max(0, deadline - ProcessInfo.processInfo.systemUptime)
            let result = poll(&descriptor, 1, Int32(min(100, ceil(remaining * 1000))))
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

    private func placement(_ source: CGSize) -> CGRect {
        let xScale = area.width / source.width
        let yScale = area.height / source.height
        let scale = fill ? max(xScale, yScale) : min(xScale, yScale)
        let size = CGSize(width: source.width*scale, height: source.height*scale)
        return CGRect(x: (area.width-size.width)/2, y: (area.height-size.height)/2,
                      width: size.width, height: size.height)
    }

    private func writeFrame() -> Bool {
        header.withUnsafeBytes(send) && bytes.withUnsafeBytes(send)
    }

    private func draw(_ image: CIImage) -> Bool {
        let source = image.extent
        guard source.width > 0, source.height > 0, !source.isInfinite else { return false }
        let fitted = placement(source.size)
        let scale = fitted.width/source.width
        // Core Image 的座標原點在左下，桌面畫格的第一列在上方。
        let output = image.transformed(by: CGAffineTransform(a: scale, b: 0, c: 0, d: -scale,
                                                            tx: fitted.minX-source.minX*scale,
                                                            ty: fitted.maxY+source.minY*scale))
            .composited(over: background).cropped(to: area)
        bytes.withUnsafeMutableBytes { data in
            if let destination = data.baseAddress {
                context.render(output, toBitmap: destination, rowBytes: Int(area.width) * 4,
                               bounds: area, format: .BGRA8, colorSpace: colorSpace)
            }
        }
        return writeFrame()
    }

    private func drawGIF(_ image: CGImage) -> Bool {
        let fitted = placement(CGSize(width: image.width, height: image.height))
        let width = Int(area.width)
        let height = Int(area.height)
        let format = CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.premultipliedFirst.rawValue
        let rendered = bytes.withUnsafeMutableBytes { data in
            guard let bitmap = CGContext(data: data.baseAddress, width: width, height: height,
                                         bitsPerComponent: 8, bytesPerRow: width*4,
                                         space: colorSpace, bitmapInfo: format) else { return false }
            bitmap.setFillColor(CGColor(gray: 0, alpha: 1))
            bitmap.fill(area)
            bitmap.interpolationQuality = .high
            bitmap.draw(image, in: fitted)
            return true
        }
        return rendered && writeFrame()
    }

    func play(_ asset: AVURLAsset, track: AVAssetTrack, orientation: CGAffineTransform) {
        while alive() {
            guard let reader = try? AVAssetReader(asset: asset) else { return }
            let output = AVAssetReaderTrackOutput(track: track, outputSettings: [
                kCVPixelBufferPixelFormatTypeKey as String:
                    kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
                kCVPixelBufferIOSurfacePropertiesKey as String: [:]
            ])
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
                    guard time + 0.002 >= next else { return true }
                    next = time + interval
                    guard let buffer = CMSampleBufferGetImageBuffer(sample), alive(until: start + time) else {
                        return false
                    }
                    return draw(CIImage(cvPixelBuffer: buffer).transformed(by: orientation))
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
        let options = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceThumbnailMaxPixelSize: Int(max(area.width, area.height) * 2),
            kCGImageSourceShouldCache: false
        ] as CFDictionary
        while alive() {
            for frame in 0..<count {
                let start = ProcessInfo.processInfo.systemUptime
                let delay = autoreleasepool { () -> Double? in
                    guard let image = CGImageSourceCreateThumbnailAtIndex(source, frame, options),
                          drawGIF(image) else { return nil }
                    let properties = CGImageSourceCopyPropertiesAtIndex(source, frame, nil) as? [CFString: Any]
                    let gif = properties?[kCGImagePropertyGIFDictionary] as? [CFString: Double]
                    return gif?[kCGImagePropertyGIFUnclampedDelayTime] ?? gif?[kCGImagePropertyGIFDelayTime] ?? 0.1
                }
                guard let delay, alive(until: start + max(interval, delay)) else { return }
            }
        }
    }
}
#endif
