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

    func accepted(_ ticket: UInt32) -> Bool {
        aos_wallpaper_accepted(mailbox.handle, generation, ticket)
    }
}

private final class MetalWallpaperFrames {
    // 每次發布都會等合成器換格，僅需保留顯示中與準備中的畫格。
    static let slotCount = 2
    private let queue: any MTLCommandQueue
    private let context: CIContext
    private let slots: [any MTLBuffer]
    private let targets: [any MTLTexture]
    private let needsCopy: Bool
    private var next = 0
    private var lastPublished: (any MTLBuffer)?
    private let comparison: (pipeline: any MTLComputePipelineState, flag: any MTLBuffer)?

    init?(width: Int, height: Int) {
        guard let device = MTLCreateSystemDefaultDevice(), let queue = device.makeCommandQueue() else { return nil }
        let descriptor = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm,
                                                                  width: width, height: height, mipmapped: false)
        descriptor.storageMode = .private
        descriptor.usage = [.shaderWrite, .renderTarget]
        let row = width * 4
        var buffers: [any MTLBuffer] = []
        for _ in 0..<Self.slotCount {
            guard let buffer = device.makeBuffer(length: row * height, options: .storageModePrivate) else { return nil }
            buffers.append(buffer)
        }
        // 客體按緊密排列的 BGRA 讀取。列寬符合裝置對齊時，讓 Core Image
        // 直接寫入對應的 Metal 緩衝區。
        let alignment = device.minimumLinearTextureAlignment(for: descriptor.pixelFormat)
        let views = alignment > 0 && row.isMultiple(of: alignment) ? buffers.compactMap {
            $0.makeTexture(descriptor: descriptor, offset: 0, bytesPerRow: row)
        } : []
        if views.count == buffers.count {
            targets = views
            needsCopy = false
        } else {
            guard let texture = device.makeTexture(descriptor: descriptor) else { return nil }
            targets = [texture]
            needsCopy = true
        }
        // 缺少著色器或共享旗標時仍可照常逐幀交付。
        if let kernel = device.makeDefaultLibrary()?.makeFunction(name: "wallpaper_changed"),
           let pipeline = try? device.makeComputePipelineState(function: kernel),
           let flag = device.makeBuffer(length: MemoryLayout<UInt32>.size, options: .storageModeShared) {
            comparison = (pipeline, flag)
        } else {
            comparison = nil
        }
        self.queue = queue
        self.context = CIContext(mtlCommandQueue: queue, options: [.cacheIntermediates: false])
        slots = buffers
    }

    func render(_ image: CIImage, bounds: CGRect, colorSpace: CGColorSpace) -> (pixels: any MTLBuffer, changed: Bool)? {
        guard let command = queue.makeCommandBuffer() else { return nil }
        // 對齊原本點陣輸出的列順序。Metal 紋理和 Core Image 點陣的第一列位於相反方向。
        let oriented = image.transformed(by: CGAffineTransform(a: 1, b: 0, c: 0, d: -1,
                                                              tx: 0, ty: bounds.minY+bounds.maxY))
        let pixels = slots[next]
        let texture = targets[needsCopy ? 0 : next]
        context.render(oriented, to: texture, commandBuffer: command, bounds: bounds, colorSpace: colorSpace)
        if needsCopy {
            guard let blit = command.makeBlitCommandEncoder() else { return nil }
            blit.copy(from: texture, sourceSlice: 0, sourceLevel: 0, sourceOrigin: MTLOrigin(),
                      sourceSize: MTLSize(width: texture.width, height: texture.height, depth: 1),
                      to: pixels, destinationOffset: 0, destinationBytesPerRow: texture.width*4,
                      destinationBytesPerImage: 0)
            blit.endEncoding()
        }
        var result: UnsafeMutableRawPointer?
        if let lastPublished, let comparison, let encoder = command.makeComputeCommandEncoder() {
            let flag = comparison.flag.contents()
            flag.storeBytes(of: UInt32(0), as: UInt32.self)
            result = flag
            var count = UInt32(texture.width * texture.height)
            encoder.setComputePipelineState(comparison.pipeline)
            encoder.setBuffer(pixels, offset: 0, index: 0)
            encoder.setBuffer(lastPublished, offset: 0, index: 1)
            encoder.setBuffer(comparison.flag, offset: 0, index: 2)
            encoder.setBytes(&count, length: MemoryLayout<UInt32>.size, index: 3)
            let width = comparison.pipeline.threadExecutionWidth
            let groups = min(128, (Int(count) + width - 1) / width)
            encoder.dispatchThreadgroups(MTLSize(width: groups, height: 1, depth: 1),
                                         threadsPerThreadgroup: MTLSize(width: width, height: 1, depth: 1))
            encoder.endEncoding()
        }
        command.commit()
        command.waitUntilCompleted()
        guard command.status == .completed else { return nil }
        // 只有發布才輪替。重複畫格繼續使用準備中的槽位，避免覆寫客體仍持有的畫格。
        if result?.load(as: UInt32.self) == 0, let lastPublished { return (lastPublished, false) }
        lastPublished = pixels
        next = (next + 1) % slots.count
        return (pixels, true)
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
                let display = WallpaperFrames(fd, width: width, height: height, fill: fill, delta: delta, stream: stream,
                                                  displayPeriod: displayPeriod)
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
                let loopRange = stream == nil ? nil : try? await track.load(.timeRange)
                DispatchQueue.global(qos: .utility).async {
                    let display = WallpaperFrames(fd, width: width, height: height, fill: fill, delta: delta,
                                                  stream: stream, displayPeriod: stream == nil ? nil : displayPeriod)
                    display.play(asset, track: track, orientation: orientation, loopRange: loopRange)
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
    private var bitmapBuffers = [any MTLBuffer]()
    private var bitmapIndex = 0
    private var lastBitmap: (any MTLBuffer)?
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

    // 只有資料完整寫入後才能更換比對基準。這裡只讀取兩個畫格，不複製像素。
    private func transmit(_ pixels: [UInt8]) -> Publication {
        if previous.isEmpty {
            return header.withUnsafeBytes(send) && pixels.withUnsafeBytes(send) ? .changed : .closed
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
            send(UnsafeRawBufferPointer(rebasing: source[range])) ? .changed : .closed
        }
    }

    private func publish(deduplicate: Bool = false) -> Publication {
        let result = transmit(bytes)
        if result == .changed && (delta || deduplicate) {
            // 每次都重繪整張，上一格可直接當作下一次繪圖的工作區。
            swap(&bytes, &previous)
            if bytes.isEmpty { bytes = [UInt8](repeating: 0, count: previous.count) }
        }
        return result
    }

    private func publishCached(_ pixels: [UInt8]) -> Publication {
        let result = transmit(pixels)
        // 短動畫的快取不再改寫，可直接共用同一份儲存空間。
        if result == .changed { previous = pixels }
        return result
    }

    private func draw(_ image: CIImage, orientation: CGAffineTransform, deadline: Double) -> Bool {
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
            // 在顯示時間前完成轉換，畫格仍按影片時間戳交給客體。
            guard let frame = shared?.render(output, bounds: area, colorSpace: colorSpace),
                  alive(until: deadline) else { return false }
            return !frame.changed || publishShared(frame.pixels, to: stream)
        }
        bytes.withUnsafeMutableBytes { data in
            if let destination = data.baseAddress {
                context.render(output, toBitmap: destination, rowBytes: Int(area.width) * 4,
                               bounds: area, format: .BGRA8, colorSpace: colorSpace)
            }
        }
        return publish() != .closed
    }

    private func publishShared(_ pixels: any MTLBuffer, to stream: AppleWallpaperStream) -> Bool {
        let ticket = stream.offer(pixels)
        guard ticket != 0 else { return false }
        let packet = [UInt32(MEDIA_WALLPAPER_SHARE), UInt32(area.width), UInt32(area.height), ticket]
        // 客體回覆後仍要核對本次交付，防止過期或提前的回覆造成舊畫格被覆寫。
        return packet.withUnsafeBytes(send) && awaitFrameAcknowledgment() && stream.accepted(ticket)
    }

    private func renderBitmap(_ image: CGImage, in fitted: CGRect) -> Bool {
        bytes.withUnsafeMutableBytes { renderBitmap(image, in: fitted, at: $0.baseAddress) }
    }

    // GIF 和 SVG 直接繪入共享記憶體。按需配置，短動畫的快取另由播放迴圈持有。
    private func writableBitmap() -> (any MTLBuffer)? {
        if bitmapIndex == bitmapBuffers.count {
            let length = Int(area.width) * Int(area.height) * 4
            guard let device = lastBitmap?.device ?? MTLCreateSystemDefaultDevice(),
                  let buffer = device.makeBuffer(length: length, options: .storageModeShared) else { return nil }
            bitmapBuffers.append(buffer)
        }
        return bitmapBuffers[bitmapIndex]
    }

    private func publishBitmap(_ pixels: any MTLBuffer, to stream: AppleWallpaperStream,
                               caching: Bool = false, knownChange: Bool = false) -> Publication {
        if let lastBitmap {
            if lastBitmap === pixels { return .unchanged }
            if !knownChange && memcmp(lastBitmap.contents(), pixels.contents(), pixels.length) == 0 {
                return .unchanged
            }
        }
        guard publishShared(pixels, to: stream) else { return .closed }
        lastBitmap = pixels
        if caching {
            // 短動畫的快取會繼續引用已交付的畫格，不可覆寫。
            bitmapBuffers.removeAll(keepingCapacity: true)
        } else {
            bitmapIndex = (bitmapIndex + 1) % MetalWallpaperFrames.slotCount
        }
        return .changed
    }

    private func renderBitmap(_ image: CGImage, in fitted: CGRect, at destination: UnsafeMutableRawPointer?) -> Bool {
        let width = Int(area.width)
        let height = Int(area.height)
        let format = CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.premultipliedFirst.rawValue
        guard let destination, let bitmap = CGContext(data: destination, width: width, height: height,
                bitsPerComponent: 8, bytesPerRow: width*4, space: colorSpace, bitmapInfo: format) else { return false }
        bitmap.setFillColor(CGColor(gray: 0, alpha: 1))
        bitmap.fill(area)
        bitmap.interpolationQuality = .high
        bitmap.draw(image, in: fitted)
        return true
    }

    // SVG 已由 WebKit 依指定的填滿或符合方式排版。
    enum Publication { case changed, unchanged, closed }

    func publishSVG(_ image: CGImage) -> Publication {
        if let stream {
            guard let pixels = writableBitmap(),
                  renderBitmap(image, in: area, at: pixels.contents()) else { return .closed }
            return publishBitmap(pixels, to: stream)
        }
        guard renderBitmap(image, in: area) else { return .closed }
        return publish(deduplicate: true)
    }

    private func videoReader(_ asset: AVURLAsset, track: AVAssetTrack, rewind: Bool)
        -> (reader: AVAssetReader, output: AVAssetReaderTrackOutput)? {
        guard let reader = try? AVAssetReader(asset: asset) else { return nil }
        var settings: [String: Any] = [
            kCVPixelBufferPixelFormatTypeKey as String:
                kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
            kCVPixelBufferIOSurfacePropertiesKey as String: [:]
        ]
        if stream != nil { settings[kCVPixelBufferMetalCompatibilityKey as String] = true }
        let output = AVAssetReaderTrackOutput(track: track, outputSettings: settings)
        output.alwaysCopiesSampleData = false
        output.supportsRandomAccess = rewind
        guard reader.canAdd(output) else { return nil }
        reader.add(output)
        guard reader.startReading() else { return nil }
        return (reader, output)
    }

    func play(_ asset: AVURLAsset, track: AVAssetTrack, orientation: CGAffineTransform, loopRange: CMTimeRange?) {
        let range = loopRange.flatMap { range -> CMTimeRange? in
            guard range.isValid, range.start.isNumeric, range.duration.isNumeric, range.duration > .zero else { return nil }
            return range
        }
        // 精確的軌道範圍保留原來的首尾畫格，也讓解碼器在讀到末幀後能重用。
        var wholeTrack = range.map { [NSValue(timeRange: $0)] }
        var active: (reader: AVAssetReader, output: AVAssetReaderTrackOutput)?
        defer { active?.reader.cancelReading() }
        while alive() {
            let rewind = wholeTrack != nil
            let reading: (reader: AVAssetReader, output: AVAssetReaderTrackOutput)
            if let active, let wholeTrack {
                active.output.reset(forReadingTimeRanges: wholeTrack)
                reading = active
            } else {
                guard let started = videoReader(asset, track: track, rewind: rewind) else {
                    guard rewind else { return }
                    wholeTrack = nil
                    continue
                }
                reading = started
                if rewind { active = reading }
            }
            let reader = reading.reader
            let output = reading.output
            let start = ProcessInfo.processInfo.systemUptime
            var reachedEnd = false
            var first: Double?
            var next = 0.0
            var duration = interval
            while reader.status == .reading && alive() {
                let more = autoreleasepool {
                    guard let sample = output.copyNextSampleBuffer() else {
                        reachedEnd = true
                        return false
                    }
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
                    let deadline = start + time
                    guard let buffer = CMSampleBufferGetImageBuffer(sample),
                          stream != nil || alive(until: deadline) else { return false }
                    return draw(CIImage(cvPixelBuffer: buffer), orientation: orientation, deadline: deadline)
                }
                if !more { break }
            }
            let finished = rewind ? reachedEnd && reader.status == .reading : reader.status == .completed
            guard first != nil, finished else {
                let retry = rewind && (reader.status == .failed || (reachedEnd && first == nil))
                reader.cancelReading()
                guard retry else { return }
                active = nil
                wholeTrack = nil
                continue
            }
            guard alive(until: start + duration) else { return }
        }
    }

    private enum GIFFrame {
        case cpu([UInt8])
        case metal(any MTLBuffer, differentFrom: Int)
    }

    private struct GIFTimeline {
        var source: CGImageSource?
        let count: Int
        private var ends = [Double]()
        // 每一位表示這一格與前一格的輸出像素已確認相同。第零位連接首尾。
        private var repeats = [UInt64]()
        private var equalEdges = 0

        mutating func recordDuplicate(_ frame: Int, after previous: Int) {
            guard previous >= 0, (previous + 1) % count == frame else { return }
            let word = frame / 64
            let bit = UInt64(1) << (frame % 64)
            if word >= repeats.count {
                repeats.append(contentsOf: repeatElement(0, count: word + 1 - repeats.count))
            }
            guard repeats[word] & bit == 0 else { return }
            repeats[word] |= bit
            equalEdges += 1
        }

        func hold(frame: Int, end: Double) -> (last: Int, until: Double) {
            // 循環中有 count - 1 條相等的相鄰邊時，所有畫格都已逐一證實相同。
            if equalEdges == count - 1 { return (frame, .infinity) }
            var last = frame
            while equalEdges > 0 {
                let next = (last + 1) % count
                guard next / 64 < repeats.count,
                      repeats[next / 64] & (UInt64(1) << (next % 64)) != 0 else { break }
                last = next
            }
            guard last != frame else { return (frame, end) }
            let wrap = last < frame ? ends[count - 1] : 0
            return (last, end + (wrap + ends[last] - ends[frame]))
        }

        init?(_ url: URL) {
            guard let source = CGImageSourceCreateWithURL(url as CFURL, nil) else { return nil }
            let count = CGImageSourceGetCount(source)
            guard count >= 2 else { return nil }
            self.source = source
            self.count = count
        }

        mutating func sample(at elapsed: Double, alive: () -> Bool) -> (frame: Int, end: Double)? {
            // 只展開播放時間已到達的畫格。長動畫可立即交付首格，循環後沿用已建好的索引。
            while ends.count < count && (ends.last ?? 0) <= elapsed {
                guard let source else { return nil }
                let frame = ends.count
                if frame.isMultiple(of: 64) && !alive() { return nil }
                let delay = autoreleasepool {
                    let properties = CGImageSourceCopyPropertiesAtIndex(source, frame, nil) as? [CFString: Any]
                    let gif = properties?[kCGImagePropertyGIFDictionary] as? [CFString: Double]
                    return gif?[kCGImagePropertyGIFUnclampedDelayTime] ?? gif?[kCGImagePropertyGIFDelayTime] ?? 0.1
                }
                // GIF 以百分之一秒為單位。無延遲資料時採用十分之一秒。
                let duration = delay.isFinite && delay > 0 ? max(0.01, delay) : 0.1
                ends.append((ends.last ?? 0) + duration)
            }
            guard let duration = ends.last else { return nil }
            let start = floor(elapsed / duration) * duration
            let offset = elapsed - start
            var first = 0, end = ends.count
            while first < end {
                let mid = first + (end - first) / 2
                if offset < ends[mid] { end = mid }
                else { first = mid + 1 }
            }
            if first == ends.count { return (0, start + duration + ends[0]) }
            return (first, start + ends[first])
        }
    }

    // 靜態畫面已交付，客體仍持有顯示用的緩衝區。讓播放工作結束並釋放解碼快取，
    // 僅保留連線和共享顯存的世代，直到切換桌布或結束桌面。
    private var idlePeer: DispatchSourceRead?

    private func holdStillFrame() {
        bytes = []
        previous = []
        bitmapBuffers = []
        lastBitmap = nil
        let peer = DispatchSource.makeReadSource(fileDescriptor: fd, queue: .global(qos: .utility))
        idlePeer = peer
        peer.setEventHandler { [weak self] in self?.idlePeer?.cancel() }
        // 取消完成後才釋放播放器，由 deinit 關閉 fd。
        peer.setCancelHandler { [self] in idlePeer = nil }
        peer.activate()
    }

    func playGIF(_ url: URL) {
        guard var timeline = GIFTimeline(url) else { return }
        let count = timeline.count
        let byteCount = Int(area.width) * Int(area.height) * 4
        let allocation: Int
        if stream != nil {
            guard let first = writableBitmap() else { return }
            allocation = max(first.allocatedSize, byteCount)
        } else {
            allocation = byteCount
        }
        let cacheLoop = count <= (8 * 1024 * 1024) / (allocation + 64)
        var cache = [GIFFrame?](repeating: nil, count: cacheLoop ? count : 0)
        var missing = cache.count
        var previousFrame = -1
        let options = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceThumbnailMaxPixelSize: Int(max(area.width, area.height) * 2),
            kCGImageSourceShouldCache: false
        ] as CFDictionary
        var origin: Double?
        while alive() {
            let now = ProcessInfo.processInfo.systemUptime
            let elapsed = origin.map { max(0, now - $0) } ?? 0
            guard let (frame, end) = timeline.sample(at: elapsed, alive: { self.alive() }) else { return }
            if frame != previousFrame {
                let saved = cacheLoop ? cache[frame] : nil
                let sent = autoreleasepool { () -> Publication in
                    switch saved {
                    case .cpu(let pixels):
                        return publishCached(pixels)
                    case .metal(let pixels, let differentFrom):
                        guard let stream else { return .closed }
                        return publishBitmap(pixels, to: stream, caching: true, knownChange: differentFrom == previousFrame)
                    case nil: break
                    }
                    guard let source = timeline.source,
                          let image = CGImageSourceCreateThumbnailAtIndex(source, frame, options) else { return .closed }
                    let fitted = placement(CGSize(width: image.width, height: image.height))
                    if let stream {
                        guard let pixels = writableBitmap(),
                              renderBitmap(image, in: fitted, at: pixels.contents()) else { return .closed }
                        if origin == nil { origin = ProcessInfo.processInfo.systemUptime }
                        return publishBitmap(pixels, to: stream, caching: cacheLoop)
                    }
                    if bytes.isEmpty { bytes = [UInt8](repeating: 0, count: byteCount) }
                    guard renderBitmap(image, in: fitted) else { return .closed }
                    if origin == nil { origin = ProcessInfo.processInfo.systemUptime }
                    guard cacheLoop else { return publish(deduplicate: true) }
                    let result = publishCached(bytes)
                    if result == .changed { bytes = [] }
                    return result
                }
                guard sent != .closed else { return }
                if cacheLoop {
                    // 相同畫格共用上次交付的像素，跳格時仍須比較實際內容。
                    if let lastBitmap {
                        cache[frame] = .metal(lastBitmap, differentFrom: sent == .changed ? previousFrame : -1)
                    } else if saved == nil {
                        cache[frame] = .cpu(previous)
                    }
                    // 走過一輪可能仍有跳過的畫格。每個位置都已快取才可釋放解碼來源和工作區。
                    if saved == nil {
                        missing -= 1
                        if missing == 0 {
                            timeline.source = nil
                            bytes = []
                            bitmapBuffers = []
                        }
                    }
                }
                if sent == .unchanged { timeline.recordDuplicate(frame, after: previousFrame) }
            }
            let hold = timeline.hold(frame: frame, end: end)
            if hold.until.isInfinite {
                holdStillFrame()
                return
            }
            previousFrame = hold.last
            guard let origin else { return }
            let period = displayPeriod?.withLock { $0 } ?? interval
            // 在來源變更或下一個可用刷新時刻再取樣；解碼或回覆耗時會自然略過過期畫格。
            let nextRefresh = (floor(elapsed / period) + 1) * period
            guard alive(until: origin + max(hold.until, nextRefresh)) else { return }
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

    init?(fd: Int32, width: Int, height: Int, fill: Bool, delta: Bool, stream: AppleWallpaperStream?,
          container: GuestWebViewContainer) {
        guard (1...640).contains(width), (1...360).contains(height), GuestWallpaper.prepareSocket(fd) else {
            Darwin.close(fd)
            return nil
        }
        let output = WallpaperFrames(fd, width: width, height: height, fill: fill, delta: delta, stream: stream)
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
        view = SnapshotWebView(frame: bounds, configuration: config)
        super.init()
        view.navigationDelegate = self
        // 共用模式由播放工作依序收取確認與檢查斷線，避免監聽器把確認當作 EOF。
        if stream == nil {
            let peer = DispatchSource.makeReadSource(fileDescriptor: fd, queue: .main)
            peer.setEventHandler { [weak self] in self?.close() }
            peer.setCancelHandler { withExtendedLifetime(output) {} }
            self.peer = peer
            peer.activate()
        }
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
