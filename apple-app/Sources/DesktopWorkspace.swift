#if os(macOS) || (os(iOS) && !targetEnvironment(simulator))
#if os(macOS)
import AppKit
import WebKit
import AVKit
import AVFoundation

import Accelerate
import MediaToolbox
import CoreAudio
import CryptoKit

// 音訊回呼只複製固定長度的樣本。繪圖忙碌時丟棄這次更新，不等待 UI。
private final class SpectrumSamples {
    private let lock = NSLock()
    private var pcm = [Float](repeating:0,count:1024)
    private var cursor = 0
    func capture(_ list: UnsafeMutablePointer<AudioBufferList>, _ frames: Int) {
        let buffers = UnsafeMutableAudioBufferListPointer(list)
        guard frames > 0, let buffer = buffers.first, let data = buffer.mData,
              buffer.mNumberChannels > 0, lock.try() else { return }
        defer { lock.unlock() }
        let stride = Int(buffer.mNumberChannels)
        guard Int(buffer.mDataByteSize) >= frames * stride * 4 else { return }
        let src = data.assumingMemoryBound(to: Float.self)
        for i in max(0,frames-1024)..<frames {
            pcm[cursor] = src[i*stride]
            cursor = (cursor+1) & 1023
        }
    }
    func snapshot() -> [Float] {
        lock.lock()
        defer { lock.unlock() }
        return Array(pcm[cursor...]) + Array(pcm[..<cursor])
    }
}

private final class MusicSpectrum: NSView {
    private let preference = "AgenticOS.MusicVisual"
    private var artwork: NSImage?
    private var mode = 3
    private lazy var modes = NSSegmentedControl(labels:["封面","頻譜柱狀圖","聲線","柱狀圖＋聲線"],
        trackingMode:.selectOne,target:self,action:#selector(selectMode(_:)))

    func setup(source: URL, in view: AVPlayerView) {
        mode = (UserDefaults.standard.object(forKey:preference) as? Int).flatMap { (0...3).contains($0) ? $0 : nil } ?? 3
        modes.appearance = NSAppearance(named:.darkAqua)
        modes.segmentStyle = .rounded
        modes.selectedSegment = mode
        modes.sizeToFit()
        modes.frame.origin = NSPoint(x:(view.bounds.width-modes.frame.width)/2,y:view.bounds.height-40)
        modes.autoresizingMask = [.minXMargin,.maxXMargin,.minYMargin]
        view.addSubview(modes, positioned:.above,relativeTo:nil)
        Task { [weak self] in
            let asset = AVURLAsset(url:source)
            guard let metadata = try? await asset.load(.commonMetadata),
                  let art = AVMetadataItem.metadataItems(from:metadata,filteredByIdentifier:.commonIdentifierArtwork).first,
                  let bytes = try? await art.load(.dataValue), bytes.count < 16*1024*1024 else { return }
            self?.artwork = NSImage(data:bytes)
            self?.needsDisplay = true
        }
    }

    @objc private func selectMode(_ control: NSSegmentedControl) {
        guard (0...3).contains(control.selectedSegment) else { return }
        mode = control.selectedSegment
        UserDefaults.standard.set(mode,forKey:preference)
        needsDisplay = true
    }
    let samples = SpectrumSamples()
    private let transform = try? vDSP.DiscreteFourierTransform(count:1024,direction:.forward,transformType:.complexComplex,ofType:Float.self)
    private let taper = vDSP.window(ofType:Float.self, usingSequence:.hanningDenormalized,count:1024,isHalfWindow:false)
    private var levels = [CGFloat](repeating:0,count:48)
    override func hitTest(_ point:NSPoint) -> NSView? { nil }
    override func draw(_ dirtyRect:NSRect) {
        NSGradient(starting:NSColor(red:0.04,green:0.09,blue:0.16,alpha:1),
                   ending:NSColor(red:0.09,green:0.20,blue:0.29,alpha:1))?.draw(in:bounds,angle:90)
        if mode == 0 {
            let image = artwork ?? NSImage(systemSymbolName:"music.note",accessibilityDescription:"無封面")
            guard let image, image.size.width > 0, image.size.height > 0 else { return }
            let scale = min(bounds.width*0.8/image.size.width,bounds.height*0.6/image.size.height)
            let size = NSSize(width:image.size.width*scale,height:image.size.height*scale)
            image.draw(in:NSRect(x:bounds.midX-size.width/2,y:bounds.midY-size.height/2,width:size.width,height:size.height))
            return
        }
        let wave = samples.snapshot()
        if mode != 2 {
            guard let fft = transform?.transform(real:vDSP.multiply(wave,taper),
                                                 imaginary:[Float](repeating:0,count:1024)) else { return }
            let pitch = bounds.width * 0.86 / 48
            let base = bounds.height * 0.32
            for i in levels.indices {
                let lo = Int(pow(480.0,Double(i)/48)), hi = Int(pow(480.0,Double(i+1)/48))
                var strength:Float = 0
                for k in lo..<max(lo+1,hi) { strength = max(strength,hypot(fft.real[k],fft.imaginary[k])) }
                let target = CGFloat(min(1,max(0,(log10(max(0.0001,strength))+2)/4)))
                levels[i] = max(target,levels[i]*0.84)
                let rect = CGRect(x:bounds.width*0.07+CGFloat(i)*pitch,y:base,width:pitch*0.69,
                                  height:max(3,levels[i]*bounds.height*0.45))
                NSColor(calibratedHue:0.47+CGFloat(i)/350,saturation:0.7,brightness:0.98,alpha:1).setFill()
                NSBezierPath(roundedRect:rect,xRadius:3,yRadius:3).fill()
            }
        }
        if mode == 1 { return }
        let line = NSBezierPath()
        for i in wave.indices {
            let sample = wave[i].isFinite ? CGFloat(wave[i]) : 0
            let pt = NSPoint(x:bounds.width*(0.07+0.86*CGFloat(i)/1023),
                             y:bounds.height*((mode == 2 ? 0.5 : 0.76)+min(1,max(-1,sample))*(mode == 2 ? 0.32 : 0.09)))
            if i == 0 { line.move(to:pt) } else { line.line(to:pt) }
        }
        NSColor.white.withAlphaComponent(0.8).setStroke()
        line.stroke()
    }
}

// 僅處理已通過掛載與檔案類型檢查的本機檔案。每次開啟都有獨立的暫存目錄。
@MainActor
private final class MediaConversion {
    enum Failure: Error { case unsupportedVideo }
    private let directory = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
    private var process: Process?
    func cancel() {
        if let process, process.isRunning { process.terminate() }
        try? FileManager.default.removeItem(at:directory)
    }
    static func music(_ source: URL) -> Bool {
        ["flac","mp3","m4a","aac","alac","aif","aiff","wav"].contains(source.pathExtension.lowercased())
    }
    // 外接音樂無法預解碼時，仍優先從完整的本機壓縮檔播放。只複製資料，不搬移來源。
    func localCopy(_ source: URL) async throws -> URL {
        let copy = directory.appendingPathComponent("original").appendingPathExtension(source.pathExtension)
        let worker = Task.detached(priority:.userInitiated) {
            let input = try FileHandle(forReadingFrom:source)
            defer { try? input.close() }
            let length = try input.seekToEnd()
            guard length > 0, length <= 1024*1024*1024,
                  let free = try copy.deletingLastPathComponent().resourceValues(forKeys:[.volumeAvailableCapacityKey]).volumeAvailableCapacity,
                  free >= Int(length) + 64*1024*1024 else { return source }
            try input.seek(toOffset:0)
            try Task.checkCancellation()
            try Data().write(to:copy,options:.withoutOverwriting)
            let output = try FileHandle(forWritingTo:copy)
            defer { try? output.close() }
            var total: UInt64 = 0
            while total < length {
                try Task.checkCancellation()
                guard let chunk = try input.read(upToCount:min(1024*1024,Int(length-total))), !chunk.isEmpty else {
                    throw CocoaError(.fileReadCorruptFile)
                }
                try output.write(contentsOf:chunk)
                total += UInt64(chunk.count)
            }
            guard try input.seekToEnd() == length, try output.offset() == length else {
                throw CocoaError(.fileReadCorruptFile)
            }
            return copy
        }
        return try await withTaskCancellationHandler(operation:{ try await worker.value },onCancel:{ worker.cancel() })
    }
    func prepare(_ source: URL) async throws -> URL {
        let files = FileManager.default
        try files.createDirectory(at:directory,withIntermediateDirectories:false,attributes:[.posixPermissions:0o700])
        if Self.music(source) {
            // 分段預解碼，讓外接磁碟與壓縮音軌解碼離開即時播放路徑。
            let copy = directory.appendingPathComponent("track.caf")
            let worker = Task.detached(priority:.userInitiated) {
                let input = try AVAudioFile(forReading:source)
                let format = input.processingFormat
                let limit = AVAudioFramePosition(1024*1024*1024 / (4 * max(1,Int(format.channelCount))))
                guard input.length > 0, input.length <= limit,
                      let buffer = AVAudioPCMBuffer(pcmFormat:format,frameCapacity:32768) else { return source }
                var settings = format.settings
                settings[AVLinearPCMIsNonInterleaved] = false
                let required = input.length * Int64(format.channelCount) * 4
                if let space = try? copy.deletingLastPathComponent().resourceValues(forKeys:[.volumeAvailableCapacityKey]).volumeAvailableCapacity,
                   Int64(space) < required + 64*1024*1024 { return source }
                let output = try AVAudioFile(forWriting:copy,settings:settings)
                var total: AVAudioFramePosition = 0
                while true {
                    try Task.checkCancellation()
                    do { try input.read(into:buffer) }
                    catch let error as NSError where error.domain == NSOSStatusErrorDomain && error.code == -39 {
                        // 壓縮檔讀完後部分解碼器回傳 eofErr，仍需核對累計幀數。
                        break
                    }
                    if buffer.frameLength == 0 { break }
                    total += AVAudioFramePosition(buffer.frameLength)
                    guard total <= limit else { return source }
                    try output.write(from:buffer)
                }
                guard total > 0, total + 4096 >= input.length else { throw CocoaError(.fileReadCorruptFile) }
                return copy
            }
            do {
                let result = try await withTaskCancellationHandler(operation:{ try await worker.value },onCancel:{ worker.cancel() })
                if result != copy { try? files.removeItem(at:copy) }
                return result
            } catch {
                try? files.removeItem(at:copy)
                throw error
            }
        }
        let paths = [Bundle.main.bundleURL.appendingPathComponent("Contents/Helpers/ffmpeg").path,
                     Bundle.main.url(forAuxiliaryExecutable:"ffmpeg")?.path,
                     "/opt/homebrew/bin/ffmpeg","/usr/local/bin/ffmpeg","/opt/local/bin/ffmpeg"]
        guard let executable = paths.compactMap({ $0 }).first(where:files.isExecutableFile) else {
            throw CocoaError(.executableNotLoadable)
        }
        let encode = ["-c:v","libx264","-preset","veryfast","-pix_fmt","yuv420p",
                      "-vf","pad=ceil(iw/2)*2:ceil(ih/2)*2"]
        let stereo = ["-ac","2","-ar","48000"]
        let attempts = [
            ["-c:v","copy"], ["-c:v","copy","-tag:v","hvc1"], encode,
            ["-c:v","copy"] + stereo, encode + stereo,
            ["-c:v","h264_videotoolbox","-allow_sw","1","-b:v","6M","-pix_fmt","yuv420p"] + stereo
        ]
        var producedVideo = false
        for (i,video) in attempts.enumerated() {
            try Task.checkCancellation()
            let output = directory.appendingPathComponent("media-\(i).mp4")
            let worker = Process()
            worker.executableURL = URL(fileURLWithPath:executable)
            // 由 App 開啟已授權的掛載檔，子程序只讀繼承的描述符。
            let input = try FileHandle(forReadingFrom:source)
            defer { try? input.close() }
            worker.standardInput = input
            worker.arguments = ["-nostdin","-v","error","-protocol_whitelist","pipe","-f","matroska","-i","pipe:0",
                                "-map","0:V:0","-map","0:a:0?","-sn","-dn","-map_metadata","-1","-map_chapters","-1"] + video +
                               ["-c:a","aac","-b:a","256k",output.path]
            worker.standardError = FileHandle.nullDevice
            worker.standardOutput = FileHandle.nullDevice
            process = worker
            let code:Int32 = try await withCheckedThrowingContinuation { continuation in
                worker.terminationHandler = { proc in continuation.resume(returning:proc.terminationStatus) }
                do { try worker.run() } catch { continuation.resume(throwing:error) }
            }
            process = nil
            try Task.checkCancellation()
            if code == 0 {
                producedVideo = true
                let asset = AVURLAsset(url:output)
                if let video = try? await asset.loadTracks(withMediaType:.video).first,
                   (try? await video.load(.isPlayable)) == true { return output }
            }
            if let available = try? directory.resourceValues(forKeys:[.volumeAvailableCapacityKey]).volumeAvailableCapacity,
               available < 64*1024*1024 { throw CocoaError(.fileWriteOutOfSpace) }
            try? files.removeItem(at:output)
        }
        if producedVideo { throw Failure.unsupportedVideo }
        throw CocoaError(.fileReadCorruptFile)
    }
}

// 使用與 Linux 相同的 KEMAR 前置左右聲道脈衝。準備時完成重採樣，音訊回呼不配置緩衝區。
private final class HeadphoneMix {
    private var samples: SpectrumSamples?
    private var outputGain: Float = 1.5
    private var recoveryFrames: Float = 9600
    private var floatPCM = false
    private init() { response = [] }
    private let response: [[Float]]
    private var filters = [[Float]]()
    private var inputs = [[Float]]()
    private var scratch = [Float]()
    private var capacity = 0

    init?(profile: Int, data: Data) {
        guard (0..<10).contains(profile), data.count == 322580 else { return nil }
        response = data.withUnsafeBytes { bytes in
            (0..<4).map { channel in
                let offset = 20 + (profile * 14 + channel) * 576 * 4
                return Array(UnsafeBufferPointer(start:bytes.baseAddress!.advanced(by:offset)
                    .assumingMemoryBound(to:Float.self),count:576))
            }
        }
    }

    func prepare(_ format: AudioStreamBasicDescription, frames: Int) {
        capacity = 0
        outputGain = 1.5
        recoveryFrames = max(1, Float(format.mSampleRate) * 0.2)
        floatPCM = format.mFormatID == kAudioFormatLinearPCM &&
            format.mFormatFlags & kAudioFormatFlagIsFloat != 0 && format.mBitsPerChannel == 32
        guard floatPCM, !response.isEmpty, format.mChannelsPerFrame == 2,
              (8000...192000).contains(format.mSampleRate), (1...262144).contains(frames) else { return }
        let ratio = 48000 / format.mSampleRate
        let taps = Int(ceil(576 / ratio))
        filters = response.map { ir in
            (0..<taps).reversed().map { index in
                let t = Double(index) * ratio
                let i = min(575, Int(t))
                let next = i == 575 ? 0 : ir[i+1]
                return (ir[i] + (next-ir[i]) * Float(t-Double(i))) * Float(ratio)
            }
        }
        inputs = (0..<2).map { _ in [Float](repeating:0,count:frames+taps-1) }
        scratch = [Float](repeating:0,count:frames)
        capacity = frames
    }

    func process(_ list: UnsafeMutablePointer<AudioBufferList>, frames: Int, reset: Bool) {
        guard floatPCM, frames > 0 else { return }
        samples?.capture(list,frames)
        let buffers = UnsafeMutableAudioBufferListPointer(list)
        // 濾波後以所有聲道的共同峰值限制增益，不改變左右耳的相對音量。
        defer { level(buffers, frames:frames, reset:reset) }
        guard frames <= capacity else { return }
        let stride = buffers.count == 1 ? 2 : 1
        guard buffers.count == 2 / stride else { return }
        for buffer in buffers {
            guard buffer.mData != nil, buffer.mNumberChannels == stride,
                  buffer.mDataByteSize >= frames * stride * 4 else { return }
        }
        let taps = filters[0].count
        for channel in 0..<2 {
            let src = buffers[channel/stride].mData!.assumingMemoryBound(to:Float.self) + channel%stride
            inputs[channel].withUnsafeMutableBufferPointer { input in
                if reset { memset(input.baseAddress!,0,(taps-1)*4) }
                for i in 0..<frames { input[taps-1+i] = src[i*stride] }
            }
        }
        for ear in 0..<2 {
            let dst = buffers[ear/stride].mData!.assumingMemoryBound(to:Float.self) + ear%stride
            for source in 0..<2 {
                vDSP_desamp(inputs[source],1,filters[source*2+ear],&scratch,vDSP_Length(frames),vDSP_Length(taps))
                for i in 0..<frames {
                    let sample = scratch[i] + (source == 0 ? 0 : dst[i*stride])
                    dst[i*stride] = sample
                }
            }
        }
        for channel in 0..<2 {
            inputs[channel].withUnsafeMutableBufferPointer { input in
                _ = memmove(input.baseAddress!,input.baseAddress!+frames,(taps-1)*4)
            }
        }
    }

    private func level(_ buffers: UnsafeMutableAudioBufferListPointer, frames:Int, reset:Bool) {
        var peak: Float = 0
        for buffer in buffers {
            let count = frames * Int(buffer.mNumberChannels)
            guard count > 0, count <= Int(buffer.mDataByteSize)/4, let data = buffer.mData else { return }
            var value: Float = 0
            vDSP_maxmgv(data.assumingMemoryBound(to:Float.self),1,&value,vDSP_Length(count))
            peak = max(peak,value)
        }
        let ceiling: Float = peak > 0 ? min(1.5,0.97/peak) : 1.5
        let start = reset ? ceiling : min(outputGain,ceiling)
        outputGain = start + (ceiling-start) * min(1,Float(frames)/recoveryFrames)
        let step = (outputGain-start)/Float(frames)
        for buffer in buffers {
            let stride = Int(buffer.mNumberChannels)
            let data = buffer.mData!.assumingMemoryBound(to:Float.self)
            for i in 0..<frames {
                let gain = start + Float(i)*step
                for ch in 0..<stride { data[i*stride+ch] *= gain }
            }
        }
    }

    private static var resources: URL? {
        Bundle.main.privateFrameworksURL?.appendingPathComponent("GuestAudio.framework/Resources")
    }

    static func install(in configuration: WKWebViewConfiguration, profile: Int) {
        guard let resources, let data = try? Data(contentsOf:resources.appendingPathComponent("kemar-7.1-v2.bin")),
              data.count == 322580, (0..<10).contains(profile),
              let script = try? String(contentsOf:resources.appendingPathComponent("MediaSpatial.js"),encoding:.utf8)
        else { return }
        let start = 20 + profile * 14 * 576 * 4
        let encoded = data[start..<(start + 14 * 576 * 4)].base64EncodedString()
        configuration.userContentController.addUserScript(.init(
            source:script.replacingOccurrences(of:"__AGENTICOS_HRIR__",with:encoded),
            injectionTime:.atDocumentStart,forMainFrameOnly:true,in:.defaultClient))
    }

    static func make(track: AVAssetTrack, profile: Int?, samples: SpectrumSamples? = nil) -> AVAudioMix? {
        let mix: HeadphoneMix
        if let profile, let file = resources?.appendingPathComponent("kemar-7.1-v2.bin"),
           let data = try? Data(contentsOf:file), let spatial = HeadphoneMix(profile:profile,data:data) {
            mix = spatial
        } else {
            mix = HeadphoneMix()
        }
        mix.samples = samples
        let state = Unmanaged.passRetained(mix)
        var callbacks = MTAudioProcessingTapCallbacks(version:kMTAudioProcessingTapCallbacksVersion_0,
            clientInfo:state.toOpaque(), init:{ _,info,storage in storage.pointee = info },
            finalize:{ tap in Unmanaged<HeadphoneMix>.fromOpaque(MTAudioProcessingTapGetStorage(tap)).release() },
            prepare:{ tap,count,format in
                Unmanaged<HeadphoneMix>.fromOpaque(MTAudioProcessingTapGetStorage(tap)).takeUnretainedValue()
                    .prepare(format.pointee,frames:count)
            }, unprepare:nil, process:{ tap,count,_,list,actual,flags in
                guard MTAudioProcessingTapGetSourceAudio(tap,count,list,flags,nil,actual) == noErr else {
                    actual.pointee = 0
                    return
                }
                Unmanaged<HeadphoneMix>.fromOpaque(MTAudioProcessingTapGetStorage(tap)).takeUnretainedValue()
                    .process(list,frames:actual.pointee,reset:flags.pointee & kMTAudioProcessingTapFlag_StartOfStream != 0)
            })
        var tap: MTAudioProcessingTap?
        guard MTAudioProcessingTapCreate(nil,&callbacks,kMTAudioProcessingTapCreationFlag_PostEffects,&tap) == noErr else {
            state.release()
            return nil
        }
        let parameters = AVMutableAudioMixInputParameters(track:track)
        parameters.audioTapProcessor = tap
        let result = AVMutableAudioMix()
        result.inputParameters = [parameters]
        return result
    }
}

private final class MediaViewport: NSView {
    override var isFlipped: Bool { true }
    var cutouts = [CGRect]()
    override func hitTest(_ point: NSPoint) -> NSView? {
        let local = convert(point, from:superview)
        guard !cutouts.contains(where: { $0.contains(local) }) else { return nil }
        return super.hitTest(point)
    }
    func clip(_ regions: [CGRect]) {
        cutouts = regions
        wantsLayer = true
        guard !regions.isEmpty else { layer?.mask = nil; return }
        var path = CGPath(rect:bounds, transform:nil)
        for region in regions {
            path = path.subtracting(CGPath(rect:region, transform:nil))
        }
        let mask = CAShapeLayer()
        mask.frame = bounds
        mask.path = path
        layer?.mask = mask
    }
}

// WebKit 僅使用記憶體。每個安裝目錄各自保存網站明確設定期限的 HTTPS Cookie。
@MainActor
private final class StreamingSession: NSObject, WKHTTPCookieStoreObserver {
    enum Service: String {
        case netflix, spotify
        var homepage: URL { URL(string: self == .spotify ? "https://open.spotify.com/" : "https://www.netflix.com/")! }
        func accepts(_ host: String) -> Bool {
            let domain = rawValue + ".com"
            return host == domain || host.hasSuffix("." + domain)
        }
    }
    let service: Service
    let store = WKWebsiteDataStore.nonPersistent()
    let root: URL
    private let file: URL
    private var key: SymmetricKey?
    private var revision = 0
    private var restore: Task<Void,Never>?

    init(root: URL, service: Service = .netflix) {
        self.service = service
        self.root = root
        let folder = root.appendingPathComponent("Streaming",isDirectory:true)
        file = folder.appendingPathComponent(service.rawValue + ".sealed")
        super.init()
        let secret = folder.appendingPathComponent("session.key")
        do {
            try FileManager.default.createDirectory(at:folder,withIntermediateDirectories:true,
                                                    attributes:[.posixPermissions:0o700])
            if !FileManager.default.fileExists(atPath:secret.path) {
                let bytes = SymmetricKey(size:.bits256).withUnsafeBytes { Data($0) }
                try bytes.write(to:secret,options:.withoutOverwriting)
                try FileManager.default.setAttributes([.posixPermissions:0o600],ofItemAtPath:secret.path)
            }
            let bytes = try Data(contentsOf:secret)
            guard bytes.count == 32 else { return }
            key = SymmetricKey(data:bytes)
        } catch { return }
        restore = Task { [weak self] in
            guard let self, let key = self.key else { return }
            if let data = try? Data(contentsOf:file), data.count <= 524288,
               let box = try? AES.GCM.SealedBox(combined:data),
               let plain = try? AES.GCM.open(box,using:key),
               let rows = try? PropertyListSerialization.propertyList(from:plain,format:nil) as? [[String:Any]] {
                for row in rows {
                    let properties = Dictionary(uniqueKeysWithValues:row.map { (HTTPCookiePropertyKey($0.key),$0.value) })
                    if let cookie = HTTPCookie(properties:properties), self.allowed(cookie) {
                        await store.httpCookieStore.setCookie(cookie)
                    }
                }
            }
            store.httpCookieStore.add(self)
        }
    }

    func ready() async { await restore?.value }

    private func allowed(_ cookie: HTTPCookie) -> Bool {
        let host = cookie.domain.lowercased()
        return service.accepts(host) && cookie.isSecure &&
            !cookie.isSessionOnly && (cookie.expiresDate ?? .distantPast) > Date()
    }

    func cookiesDidChange(in cookieStore: WKHTTPCookieStore) {
        Task { await save() }
    }

    func save() async {
        await ready()
        revision += 1
        guard let key else { return }
        // WebKit 的變更通知可能在明確儲存期間抵達。等到讀取的快照一致才回報完成。
        var stamp: Int
        var cookies: [HTTPCookie]
        repeat {
            stamp = revision
            cookies = await store.httpCookieStore.allCookies()
        } while stamp != revision
        let rows = cookies.filter(self.allowed).compactMap { cookie -> [String:Any]? in
            guard let properties = cookie.properties else { return nil }
            var row = [String:Any]()
            for (name,value) in properties where name != .maximumAge && name != .originURL {
                if PropertyListSerialization.propertyList([value],isValidFor:.binary) { row[name.rawValue] = value }
            }
            row[HTTPCookiePropertyKey.expires.rawValue] = cookie.expiresDate
            return row
        }
        do {
            if rows.isEmpty { try? FileManager.default.removeItem(at:file); return }
            let plain = try PropertyListSerialization.data(fromPropertyList:rows,format:.binary,options:0)
            let box = try AES.GCM.seal(plain,using:key)
            try box.combined?.write(to:file,options:.atomic)
        } catch { try? FileManager.default.removeItem(at:file) }
    }
}

private final class StreamWebView: WKWebView {
    let sessionKey = SymmetricKey(size:.bits128)
}

// 在隔離的網頁環境只讀取音軌規格，不傳送網址、帳號或影片名稱。
private final class AudioReport: NSObject, WKScriptMessageHandler {
    var report: ((String) -> Void)?
    func userContentController(_ controller: WKUserContentController, didReceive message: WKScriptMessage) {
        guard message.frameInfo.isMainFrame, let data = message.body as? [Int],
              data.count == 3, (0...3).contains(data[0]), (0...32).contains(data[1]),
              (0...768000).contains(data[2]) else { return }
        report?("audio \(data[0]) \(data[1]) \(data[2])")
    }
    static let script = """
    (() => {
        let previous = '';
        function update() {
            const playing = [...document.querySelectorAll('video,audio')].find(m=>!m.paused && !m.ended && !m.muted);
            const track = Array.from(playing?.audioTracks || []).find(t=>t.enabled);
            const cfg = track?.configuration;
            const route = !playing ? 0 : playing.mediaKeys || globalThis.aosProtected?.has(playing) ? 2
                : globalThis.aosSpatial?.get(playing)?.state === 'running' ? 3 : 1;
            const data = [route, Number(cfg?.numberOfChannels) || 0, Number(cfg?.sampleRate) || 0];
            if (previous === data.join()) return;
            previous = data.join();
            webkit.messageHandlers.aosAudio.postMessage(data);
        }
        globalThis.aosProtected = new WeakSet();
        document.addEventListener('encrypted', e=>globalThis.aosProtected.add(e.target),true);
        setInterval(update,1000);
        for (const event of ['playing','pause','ended','volumechange']) document.addEventListener(event,update,true);
    })();
    """
}

// 視窗和選檔器由 AgenticOS 管理。宿主只在指定的內容區呈現影音。
@MainActor
final class DesktopMediaSurface: NSObject, WKNavigationDelegate {
    weak var canvas: DesktopCanvas?
    private var surface: NSView?
    private var portion: CGRect?
    private var exclusions = [CGRect]()
    private let viewport = MediaViewport()
    private weak var currentReport: AudioReport?
    var audioReport: ((String) -> Void)?

    // WebKit 的非公開導覽委派。僅供目前的串流視窗使用，不回存主機鑰匙圈。
    @objc(_webCryptoMasterKeyForWebView:)
    func webCryptoKey(_ web: WKWebView) -> Data? {
        guard let stream = web as? StreamWebView else { return nil }
        return stream.sessionKey.withUnsafeBytes { Data($0) }
    }
    private var streaming: StreamingSession?
    private var conversion: MediaConversion?
    private var clockToken: Any?
    private var endToken: NSObjectProtocol?
    private var failureToken: NSObjectProtocol?
    var timelineReport: ((String) -> Void)?
    // 音量序號獨立於時間軸，拖曳進度時仍能調整音量。
    struct PlaybackVolume {
        private var serial: UInt32 = 0
        private var level = 100
        private var restore = 100
        private var lastReport = ""
        mutating func retryReport() { lastReport = "" }

        mutating func start(_ player: AVPlayer) {
            serial = 0
            lastReport = ""
            apply(player)
        }

        private func apply(_ player: AVPlayer) {
            if level == 0 { player.isMuted = true }
            player.volume = Float(level == 0 ? restore : level) / 100
            if level != 0 { player.isMuted = false }
        }

        mutating func receive(_ text: String, ticket: UInt32, player: AVPlayer) -> Bool {
            let fields = text.split(separator:" ",omittingEmptySubsequences:false)
            guard fields.count == 4, fields[0] == "volume", UInt32(fields[1]) == ticket,
                  let next = UInt32(fields[2]), next > serial,
                  let value = UInt8(fields[3]), value <= 100 else { return false }
            serial = next
            level = Int(value)
            if level > 0 { restore = level }
            apply(player)
            return true
        }

        mutating func report(_ player: AVPlayer, ticket: UInt32) -> String? {
            guard player.volume.isFinite else { return nil }
            let value = Int((min(1,max(0,player.volume)) * 100).rounded())
            if value > 0 { restore = value }
            level = player.isMuted ? 0 : value
            let message = "volume \(ticket) \(serial) \(level) \(restore)"
            guard message != lastReport else { return nil }
            lastReport = message
            return message
        }
    }

    var volumeReport: ((String) -> Bool)?
    private var volumeState = PlaybackVolume()
    private var volumeObservers = [NSKeyValueObservation]()

    private func reportVolume(_ player: AVPlayer) {
        guard let ticket = currentTicket, (surface as? AVPlayerView)?.player === player,
              let message = volumeState.report(player, ticket:ticket) else { return }
        if volumeReport?(message) != true { volumeState.retryReport() }
    }

    private var currentTicket: UInt32?
    private var serial: UInt32 = 0
    private var mediaKind = 0
    private var lastTimeline = ""
    // 暫停和繼續會更新指令序號，但仍須等最後一次跳轉落定才回報位置。
    private var pendingSeek: (serial: UInt32, milliseconds: Double)?

    private func reportTimeline(_ player: AVPlayer, stalled: Bool = false) {
        guard pendingSeek == nil, let ticket = currentTicket, let item = player.currentItem, item.status == .readyToPlay else { return }
        func milliseconds(_ time: CMTime) -> UInt32 {
            let value = time.seconds * 1000
            return value.isFinite && value > 0 ? UInt32(min(value,Double(UInt32.max))) : 0
        }
        let state = player.timeControlStatus == .paused ? 3 :
            (stalled || player.timeControlStatus == .waitingToPlayAtSpecifiedRate ? 4 : 2)
        let position = milliseconds(player.currentTime()), duration = milliseconds(item.duration)
        let value = "timeline \(ticket) \(serial) \(state) \(position) \(duration) \(mediaKind)"
        if value != lastTimeline {
            lastTimeline = value
            timelineReport?(value)
        }
    }

    struct PlaybackProgress {
        enum Action { case none, resume, resync }
        private var previous: Double?
        private var unchanged = 0
        var stalled: Bool { unchanged >= 3 }
        mutating func sample(position:Double, duration:Double, active:Bool) -> Action {
            guard active, position.isFinite, position >= 0,
                  !duration.isFinite || position + 0.1 < duration else {
                previous = nil
                unchanged = 0
                return .none
            }
            guard let last = previous, abs(position - last) < 0.001 else {
                previous = position
                unchanged = 0
                return .none
            }
            unchanged = min(unchanged + 1, 10)
            switch unchanged {
            case 3, 9: return .resume
            case 6: return .resync
            default: return .none
            }
        }
    }
    private var recovery: Task<Void,Never>?
    private var playback: Task<Void,Never>?
    private var observation: NSKeyValueObservation?

    func layout() {
        guard let canvas, let portion, let surface else { return }
        let area = canvas.panelRect
        viewport.frame = CGRect(x: area.minX + area.width * portion.minX,
                               y: area.minY + area.height * portion.minY,
                               width: area.width * portion.width, height: area.height * portion.height)
        var content = viewport.bounds
        if surface is AVPlayerView {
            let gap = min(10,content.height / 10)
            if !viewport.isFlipped { content.origin.y += gap }
            content.size.height -= gap
        }
        if surface.frame != content { surface.frame = content }
        if surface.superview !== viewport { viewport.addSubview(surface) }
        if viewport.superview !== canvas { canvas.addSubview(viewport) }
        viewport.clip(exclusions.map {
            CGRect(x:area.minX + area.width * $0.minX - viewport.frame.minX,
                   y:area.minY + area.height * $0.minY - viewport.frame.minY,
                   width:area.width * $0.width, height:area.height * $0.height)
        })
        viewport.isHidden = false
        surface.isHidden = false
    }

    private func hide() {
        if let surface, let canvas, let focus = canvas.window?.firstResponder as? NSView,
           focus === surface || focus.isDescendant(of: surface) { canvas.window?.makeFirstResponder(canvas) }
        viewport.isHidden = true
        if !(surface is AVPlayerView) { surface?.isHidden = true }
        portion = nil
    }

    func closeAll() {
        hide()
        playback?.cancel()
        playback = nil
        if let endToken { NotificationCenter.default.removeObserver(endToken) }
        endToken = nil
        if let failureToken { NotificationCenter.default.removeObserver(failureToken) }
        failureToken = nil
        recovery?.cancel()
        recovery = nil
        volumeObservers.removeAll()
        currentTicket = nil
        serial = 0
        pendingSeek = nil
        lastTimeline = ""
        if let clockToken { (surface as? AVPlayerView)?.player?.removeTimeObserver(clockToken) }
        clockToken = nil
        observation = nil
        if let web = surface as? WKWebView {
            if let streaming { Task { await streaming.save() } }
            web.navigationDelegate = nil
            web.stopLoading()
            web.pauseAllMediaPlayback()
        }
        if let view = surface as? AVPlayerView {
            view.player?.pause()
            view.player = nil
        }
        conversion?.cancel()
        conversion = nil
        currentReport = nil
        viewport.removeFromSuperview()
        exclusions.removeAll()
        surface?.removeFromSuperview()
        surface = nil
    }

    private func fail(_ message: String) {
        if let ticket = currentTicket { timelineReport?("timeline \(ticket) \(serial) 7 0 0 0") }
        let area = portion, covered = exclusions
        closeAll()
        exclusions = covered
        let label = NSTextField(wrappingLabelWithString: message)
        label.alignment = .center
        surface = label
        portion = area
        layout()
    }

    // 只接受客體一般檔案及本次工作階段已掛載的目錄，拒絕父目錄與符號連結逸出。
    static func resolve(_ path: String, root: URL, mounts: [(String,URL)]) -> URL? {
        guard path.hasPrefix("/"), !path.contains("\0") else { return nil }
        let mount = mounts.first { !$0.0.isEmpty && path.hasPrefix($0.0 + "/") }
        if path.hasPrefix("/media/") && mount == nil { return nil }
        let base = (mount?.1 ?? root).resolvingSymlinksInPath().standardizedFileURL
        let parts = path.dropFirst(mount?.0.count ?? 0).split(separator: "/")
        guard !parts.isEmpty, !parts.contains(".."), !parts.contains(".") else { return nil }
        let url = parts.reduce(base) { $0.appendingPathComponent(String($1), isDirectory:false) }
            .resolvingSymlinksInPath().standardizedFileURL
        guard url.pathComponents.starts(with: base.pathComponents),
              (try? url.resourceValues(forKeys:[.isRegularFileKey]))?.isRegularFile == true,
              ["flac","mkv","webm","opus"].contains(url.pathExtension.lowercased()) ||
              UTType(filenameExtension:url.pathExtension).map({ $0.conforms(to:.audio) || $0.conforms(to:.movie) }) == true
        else { return nil }
        return url
    }

    func receive(_ text: String, installation: DesktopInstallation, volumes: DesktopVolumes) {
        if text == "close" { closeAll(); return }
        if text.hasPrefix("volume ") {
            guard let ticket = currentTicket, let player = (surface as? AVPlayerView)?.player,
                  volumeState.receive(text,ticket:ticket,player:player) else { return }
            reportVolume(player)
            return
        }
        if text.hasPrefix("control ") {
            let fields = text.split(separator:" ")
            guard fields.count == 4 || fields.count == 5, let ticket = UInt32(fields[1]), ticket == currentTicket,
                  let next = UInt32(fields[2]), next > serial,
                  let player = (surface as? AVPlayerView)?.player, player.currentItem?.status == .readyToPlay
            else { return }
            if fields.count == 5 {
                guard let value = UInt32(fields[4]), let item = player.currentItem,
                      item.duration.seconds.isFinite, item.duration.seconds > 0 else { return }
                let duration = item.duration.seconds * 1000
                let ms: Double
                switch fields[3] {
                case "seek" where Double(value) <= duration: ms = Double(value)
                case "back", "forward":
                    let now = pendingSeek?.milliseconds ?? (player.currentTime().seconds * 1000)
                    guard now.isFinite, value > 0 else { return }
                    ms = min(duration,max(0,now + (fields[3] == "back" ? -1 : 1) * Double(value)))
                default: return
                }
                serial = next
                pendingSeek = (next, ms)
                let target = CMTime(seconds:ms / 1000,preferredTimescale:60000)
                player.seek(to:target,toleranceBefore:.zero,toleranceAfter:.zero) { [weak self, weak player] _ in
                    Task { @MainActor in
                        guard let self, let player, self.currentTicket == ticket, self.pendingSeek?.serial == next,
                              (self.surface as? AVPlayerView)?.player === player else { return }
                        self.pendingSeek = nil
                        self.reportTimeline(player)
                    }
                }
                return
            }
            switch fields[3] {
            case "pause": player.pause()
            case "resume": if player.rate == 0 { player.play() }
            default: return
            }
            serial = next
            reportTimeline(player)
            return
        }
        if text == "hide" { hide(); return }
        if text.hasPrefix("rect ") {
            let n = text.split(separator:" ").dropFirst().compactMap { Int32($0).map { CGFloat($0) } }
            guard n.count >= 6, (n.count-6)%4 == 0, n[2...5].allSatisfy({ $0 > 0 }) else { hide(); return }
            exclusions = stride(from:6,to:n.count,by:4).map { i in
                CGRect(x:n[i]/n[4], y:n[i+1]/n[5], width:n[i+2]/n[4], height:n[i+3]/n[5])
            }
            portion = CGRect(x:n[0]/n[4], y:n[1]/n[5], width:n[2]/n[4], height:n[3]/n[5])
            layout()
            return
        }
        let parts = text.split(separator:" ",maxSplits:2)
        let ticket = parts.count == 3 && parts[0] == "file" ? UInt32(parts[1]) : nil
        let path = ticket == nil ? text : String(parts[2])
        let service = StreamingSession.Service(rawValue:text)
        guard service != nil || path.hasPrefix("/") else { return }
        closeAll()
        currentTicket = ticket
        if let ticket { timelineReport?("timeline \(ticket) 0 1 0 0 0") }
        let root = installation.guestRoot
        let mode = spatialMode(root)
        if let service {
            let configuration = WKWebViewConfiguration()
            if streaming?.root != installation.directory || streaming?.service != service {
                streaming = StreamingSession(root:installation.directory,service:service)
            }
            guard let streaming else { return }
            configuration.websiteDataStore = streaming.store
            configuration.preferences.isElementFullscreenEnabled = false
            if let mode { HeadphoneMix.install(in:configuration,profile:mode) }
            let receiver = AudioReport()
            receiver.report = { [weak self, weak receiver] value in
                guard let self, let receiver, self.currentReport === receiver else { return }
                self.audioReport?(value)
            }
            currentReport = receiver
            configuration.userContentController.add(receiver,contentWorld:.defaultClient,name:"aosAudio")
            configuration.userContentController.addUserScript(.init(source:AudioReport.script,
                injectionTime:.atDocumentStart,forMainFrameOnly:true,in:.defaultClient))
            let web = StreamWebView(frame:.zero,configuration:configuration)
            web.navigationDelegate = self
            surface = web
            playback = Task { [weak web] in
                await streaming.ready()
                guard !Task.isCancelled, let web else { return }
                web.load(URLRequest(url: service.homepage))
            }
            return
        }
        let mounts = volumes.grants.filter { !$0.disconnecting }.map { ($0.mountPath,$0.url) }
        guard let url = Self.resolve(path, root:root, mounts:mounts) else {
            fail("無法讀取媒體，請確認檔案與掛載位置。")
            return
        }
        let needsConversion = ["mkv","webm"].contains(url.pathExtension.lowercased())
        let converter = (needsConversion || MediaConversion.music(url)) ? MediaConversion() : nil
        conversion = converter
        surface = NSTextField(labelWithString:needsConversion ? "正在轉換影片…" : "正在載入…")
        let uid = Self.outputDevice(installation.directory)
        playback = Task { [weak self] in
            do {
                var source = url
                do { source = try await converter?.prepare(url) ?? url }
                catch where !needsConversion { try Task.checkCancellation() }
                if source == url, path.hasPrefix("/media/"), let converter, MediaConversion.music(url) {
                    try Task.checkCancellation()
                    source = (try? await converter.localCopy(url)) ?? url
                }
                try Task.checkCancellation()
                let item = AVPlayerItem(url:source)
                let track = try? await item.asset.loadTracks(withMediaType:.audio).first
                let audioOnly = (try? await item.asset.loadTracks(withMediaType:.video).isEmpty) == true
                guard let self, !Task.isCancelled else { return }
                let spectrum = audioOnly && track != nil ? MusicSpectrum() : nil
                if let track {
                    item.audioMix = HeadphoneMix.make(track:track,profile:mode,samples:spectrum?.samples)
                }
                self.present(item,uid:uid,ticket:ticket,spectrum:spectrum,original:url)
            } catch {
                if !Task.isCancelled {
                    if error is MediaConversion.Failure {
                        self?.fail("已轉換影片，但播放器不支援輸出的影像編碼。")
                        return
                    }
                    switch (error as? CocoaError)?.code {
                    case .executableNotLoadable: self?.fail("播放此格式需要 FFmpeg。")
                    case .fileReadNoPermission, .fileReadNoSuchFile: self?.fail("無法讀取影片，請確認磁碟仍已掛載。")
                    case .fileWriteOutOfSpace: self?.fail("暫存空間不足，無法轉換影片。")
                    default: self?.fail("無法轉換影片，請確認檔案完整且包含可解碼的影像軌。")
                    }
                }
            }
        }
    }

    private func present(_ item: AVPlayerItem, uid: String?, ticket: UInt32?, spectrum: MusicSpectrum?, original: URL) {
        let view = AVPlayerView()
        view.controlsStyle = .inline
        view.showsFullScreenToggleButton = false
        // 本機預解碼檔交由 AVFoundation 依實際取樣率和裝置延遲安排緩衝。
        item.preferredForwardBufferDuration = 0
        let player = AVPlayer(playerItem:item)
        volumeState.start(player)
        player.allowsExternalPlayback = false
        player.audiovisualBackgroundPlaybackPolicy = .continuesIfPossible
        player.automaticallyWaitsToMinimizeStalling = true
        if let uid { player.audioOutputDeviceUniqueID = uid }
        view.player = player
        surface?.removeFromSuperview()
        surface = view
        layout()
        if ticket != nil {
            let changed: @Sendable (AVPlayer) -> Void = { [weak self] source in
                Task { @MainActor [weak source] in
                    if let source { self?.reportVolume(source) }
                }
            }
            volumeObservers = [
                player.observe(\.volume,options:[.new]) { source,_ in changed(source) },
                player.observe(\.isMuted,options:[.new]) { source,_ in changed(source) }
            ]
            reportVolume(player)
        }
        if let spectrum, let overlay = view.contentOverlayView {
            spectrum.frame = overlay.bounds
            spectrum.autoresizingMask = [.width,.height]
            overlay.addSubview(spectrum)
            spectrum.setup(source:original,in:view)
            clockToken = player.addPeriodicTimeObserver(forInterval:CMTime(value:1,timescale:24),queue:.main) {
                [weak spectrum] _ in MainActor.assumeIsolated { spectrum?.needsDisplay = true }
            }
        }
        // 播放時鐘和停滯通知可能同時停止。用獨立時鐘檢查，不能用頻譜靜音判斷。
        mediaKind = spectrum == nil ? 2 : 1
        recovery = Task { [weak self, weak player, weak item] in
            var progress = PlaybackProgress()
            while !Task.isCancelled {
                do { try await Task.sleep(nanoseconds:750_000_000) } catch { return }
                guard let player, let item, player.currentItem === item else { return }
                let position = player.currentTime()
                let rate = player.rate
                let active = self?.pendingSeek == nil && item.status == .readyToPlay && player.timeControlStatus != .paused && rate > 0
                let action = progress.sample(position:position.seconds, duration:item.duration.seconds, active:active)
                self?.reportVolume(player)
                self?.reportTimeline(player,stalled:progress.stalled)
                switch action {
                case .none: break
                case .resume: player.playImmediately(atRate:rate)
                case .resync:
                    // 重建目前位置的解碼佇列。seek 保留播放意圖，完成後不強制播放。
                    await player.seek(to:position,toleranceBefore:.zero,toleranceAfter:.zero)
                }
            }
        }
        if let ticket {
            endToken = NotificationCenter.default.addObserver(forName:AVPlayerItem.didPlayToEndTimeNotification,
                object:item,queue:.main) { [weak self, weak item] _ in
                MainActor.assumeIsolated {
                    guard let self, let item, (self.surface as? AVPlayerView)?.player?.currentItem === item else { return }
                    self.currentTicket = nil
                    self.audioReport?("ended \(ticket)")
                }
            }
        }
        // 解碼途中失敗可能只發出通知，不能當成曲終，也不能覆蓋新曲目的狀態。
        failureToken = NotificationCenter.default.addObserver(forName:AVPlayerItem.failedToPlayToEndTimeNotification,
            object:item,queue:.main) { [weak self, weak item] _ in
            MainActor.assumeIsolated {
                guard let self, let item, self.currentTicket == ticket,
                      (self.surface as? AVPlayerView)?.player?.currentItem === item else { return }
                self.fail("播放中斷。請確認檔案完整且磁碟仍可讀取，再重新開啟。")
            }
        }
        observation = item.observe(\.status,options:[.initial,.new]) { [weak self] item,_ in
            if item.status == .failed {
                Task { @MainActor in
                    guard let self, (self.surface as? AVPlayerView)?.player?.currentItem === item else { return }
                    self.fail("無法播放這個檔案。請確認格式與解碼器是否支援。")
                }
            }
        }
        player.play()
    }

    // 與 AudioRoutes.devices 共用相同的雜湊識別碼，裝置離線時沿用系統預設。
    private static func outputDevice(_ directory: URL) -> String? {
        let settings = directory.appendingPathComponent("audio-routes.json")
        guard let data = try? Data(contentsOf:settings),
              let prefs = try? JSONDecoder().decode([String:String].self,from:data),
              let output = prefs["output"], output != "auto" else { return nil }
        var address = AudioObjectPropertyAddress(mSelector:kAudioHardwarePropertyDevices,
            mScope:kAudioObjectPropertyScopeGlobal,mElement:kAudioObjectPropertyElementMain)
        let system = AudioObjectID(kAudioObjectSystemObject)
        var size: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(system,&address,0,nil,&size) == noErr, size > 0 else { return nil }
        var devices = [AudioDeviceID](repeating:0,count:Int(size)/MemoryLayout<AudioDeviceID>.size)
        guard AudioObjectGetPropertyData(system,&address,0,nil,&size,&devices) == noErr else { return nil }
        for device in devices {
            address.mSelector = kAudioDevicePropertyStreams
            address.mScope = kAudioDevicePropertyScopeOutput
            guard AudioObjectGetPropertyDataSize(device,&address,0,nil,&size) == noErr, size > 0 else { continue }
            address.mSelector = kAudioDevicePropertyDeviceUID
            address.mScope = kAudioObjectPropertyScopeGlobal
            var uid: Unmanaged<CFString>?
            size = UInt32(MemoryLayout.size(ofValue:uid))
            guard AudioObjectGetPropertyData(device,&address,0,nil,&size,&uid) == noErr,
                  let value = uid?.takeRetainedValue() as String? else { continue }
            let digest = SHA256.hash(data:Data(value.utf8)).map { String(format:"%02x",$0) }.joined()
            if output == "Host" + digest.prefix(11) + ":0" { return value }
        }
        return nil
    }

    private func spatialMode(_ root: URL) -> Int? {
        let config = root.appendingPathComponent("etc/alsa/conf.d/99-agenticos-spatial.conf").resolvingSymlinksInPath()
        guard config.pathComponents.starts(with:root.resolvingSymlinksInPath().pathComponents),
              let values = try? config.resourceValues(forKeys:[.isRegularFileKey,.fileSizeKey]),
              values.isRegularFile == true, (values.fileSize ?? 4097) <= 4096,
              let line = try? String(contentsOf:config, encoding:.utf8).split(separator:"\n").first else { return nil }
        guard let ear = ["# AgenticOS HRTF standard","# AgenticOS HRTF large"].firstIndex(of:String(line)) else { return nil }
        let height = root.appendingPathComponent("home/agenticos/.local/share/agenticos/spatial-elevation").resolvingSymlinksInPath()
        guard height.pathComponents.starts(with:root.resolvingSymlinksInPath().pathComponents),
              let metadata = try? height.resourceValues(forKeys:[.isRegularFileKey,.fileSizeKey]),
              metadata.isRegularFile == true, (metadata.fileSize ?? 9) <= 8,
              let raw = try? String(contentsOf:height,encoding:.utf8),
              let degrees = Int(raw.trimmingCharacters(in:.whitespacesAndNewlines)),
              let index = [0,-10,-20,10,20].firstIndex(of:degrees) else { return ear }
        return index * 2 + ear
    }

    func webView(_ webView: WKWebView, decidePolicyFor action: WKNavigationAction,
                 decisionHandler: @escaping (WKNavigationActionPolicy) -> Void) {
        guard let frame = action.targetFrame else { decisionHandler(.cancel); return }
        if !frame.isMainFrame { decisionHandler(.allow); return }
        let url = action.request.url
        let host = url?.host?.lowercased() ?? ""
        decisionHandler(url?.scheme == "https" && streaming?.service.accepts(host) == true
                        && url?.user == nil && url?.password == nil && (url?.port == nil || url?.port == 443)
                        ? .allow : .cancel)
    }
    func webView(_ webView: WKWebView, didFailProvisionalNavigation navigation: WKNavigation!, withError error: Error) {
        if webView === surface && (error as NSError).code != NSURLErrorCancelled { fail(error.localizedDescription) }
    }
}
#endif
import Darwin
import ImageIO
import Observation
import SwiftUI
import NaturalLanguage
import UniformTypeIdentifiers
import CoreTransferable

// 選單可重用本程序已驗證的檔案。真正開機時仍會從磁碟完整驗證所選安裝。
private actor DesktopEnvironmentList {
    private struct FileStamp: Equatable {
        let device: dev_t
        let inode: ino_t
        let size: off_t
        let changed: timespec

        init?(_ url: URL) {
            var info = stat()
            let result = url.withUnsafeFileSystemRepresentation { path -> Int32 in
                guard let path else { return -1 }
                return fstatat(AT_FDCWD, path, &info, 0)
            }
            guard result == 0,
                  info.st_mode & S_IFMT == S_IFREG else { return nil }
            device = info.st_dev
            inode = info.st_ino
            size = info.st_size
            changed = info.st_ctimespec
        }

        static func == (lhs: Self, rhs: Self) -> Bool {
            lhs.device == rhs.device && lhs.inode == rhs.inode && lhs.size == rhs.size &&
                lhs.changed.tv_sec == rhs.changed.tv_sec && lhs.changed.tv_nsec == rhs.changed.tv_nsec
        }
    }

    private struct Receipt {
        let stamp: FileStamp
        let hash: String
    }

    private var receipts = [URL: Receipt]()

    func scan(_ root: URL) throws -> [DesktopWorkspaceState.Environment] {
        let manager = FileManager.default
        guard manager.fileExists(atPath: root.path) else {
            receipts.removeAll()
            return []
        }
        let directories = try manager.contentsOfDirectory(at: root, includingPropertiesForKeys: [.isDirectoryKey],
                                                          options: .skipsHiddenFiles)
        var next = [URL: Receipt]()
        var environments = [DesktopWorkspaceState.Environment]()
        for url in directories {
            guard let id = UUID(uuidString: url.lastPathComponent),
                  (try? url.resourceValues(forKeys: [.isDirectoryKey]).isDirectory) == true else { continue }
            let installation = DesktopInstallation(directory: url)
            let name = installation.name
            do {
                let manifest = try installation.installed { file, hash in
                    let stamp = FileStamp(file)
                    if let stamp, let previous = receipts[file], previous.hash == hash, previous.stamp == stamp {
                        next[file] = previous
                        return
                    }
                    try DesktopInstallation.verifyFile(file, hash: hash)
                    if let hash, let stamp, FileStamp(file) == stamp {
                        next[file] = Receipt(stamp: stamp, hash: hash)
                    }
                }
                environments.append(.init(id: id, installation: installation, name: name, manifest: manifest, issue: nil))
            } catch {
                environments.append(.init(id: id, installation: installation, name: name, manifest: nil,
                                          issue: error.localizedDescription))
            }
        }
        receipts = next
        return environments.sorted { $0.name.localizedStandardCompare($1.name) == .orderedAscending }
    }
}

@MainActor @Observable
final class DesktopWorkspaceState {
    #if os(macOS)
    @ObservationIgnored fileprivate let mediaWindows = DesktopMediaSurface()
    #endif
    typealias Frame = (UInt8, String)
    private static let historyCapacity = 24

    struct Environment: Identifiable, Sendable {
        let id: UUID
        let installation: DesktopInstallation
        let name: String
        let manifest: DesktopInstallation.Manifest?
        let issue: String?

        var canStart: Bool {
            #if os(macOS)
            manifest?.supportsAppleDesktop == true || manifest?.supportsLinuxDesktop == true
            #else
            manifest?.supportsLinuxDesktop == true
            #endif
        }
    }

    private let directoryList = DesktopEnvironmentList()
    private var scanGeneration = 0
    private let root: URL
    private(set) var environments = [Environment]()
    private(set) var current: Environment?
    private(set) var conversation: Conversation?
    @ObservationIgnored private var publishedHistory: [TranscriptEntry]?
    @ObservationIgnored private var historyPreview: String?
    @ObservationIgnored private var toolActivityVersion = 0
    @ObservationIgnored private var toolsVisible = false
    @ObservationIgnored private var otaTask: Task<Void, Never>?
    @ObservationIgnored private var otaOffer: DesktopOTA.Release?
    @ObservationIgnored private var otaArchive: URL?
    @ObservationIgnored private var otaRestart = false
    private(set) var ready = false
    private(set) var linuxDesktop: LinuxDesktopProcess?
    private(set) var installing = false
    private(set) var starting: UUID?
    private(set) var loaded = false
    var busy: Bool { installing || starting != nil }
    private(set) var returningToSelection = false
    var notice: String?
    // 主程式處理原生桌面送出的對話 frame。系統工具仍由原生桌面執行。
    private(set) var consoleOutput: String?
    var started: Bool { current != nil }
    var version: String? { current?.manifest?.version }

    init(directory: URL) {
        root = directory
    }

    func reloadEnvironments() async {
        guard !started else { return }
        scanGeneration += 1
        let generation = scanGeneration
        defer { if generation == scanGeneration { loaded = true } }
        do {
            let result = try await directoryList.scan(root)
            if generation == scanGeneration && !started { environments = result }
        } catch {
            if generation == scanGeneration && !started { notice = error.localizedDescription }
        }
    }

    func install(iso: URL? = nil) async {
        guard !started, !busy else { return }
        installing = true
        defer { installing = false }
        do {
            let id = UUID()
            let installation = DesktopInstallation(directory: root.appending(path: id.uuidString, directoryHint: .isDirectory))
            let usedNames = Set(try await directoryList.scan(root).map(\.name))
            let systemName = iso == nil && DesktopInstallation.linuxResources() == nil ? "AgenticOS" : "AgenticOS ARM64"
            var number = 1
            while usedNames.contains(number == 1 ? systemName : "\(systemName) \(number)") { number += 1 }
            let name = number == 1 ? systemName : "\(systemName) \(number)"
            _ = try await Task.detached(priority: .userInitiated) { try installation.install(name: name, iso: iso) }.value
            notice = nil
            await reloadEnvironments()
        } catch {
            notice = error.localizedDescription
        }
    }

    func start(_ environment: Environment, displayMode: DesktopDisplayMode = .fallback,
               tracksWindow: Bool = false) async {
        guard !started, !busy, environment.canStart else { return }
        starting = environment.id
        defer { starting = nil }
        do {
            let installation = environment.installation
            let verified = try await Task.detached(priority: .userInitiated) { try installation.installed() }.value
            guard var manifest = verified else {
                await reloadEnvironments()
                return
            }
            if manifest.supportsLinuxDesktop {
                guard let resources = DesktopInstallation.linuxResources() else {
                    notice = "目前 App 缺少 ARM64 Linux 執行層。"
                    return
                }
                let previous = manifest
                manifest = try await Task.detached(priority: .userInitiated) {
                    try installation.refreshBundledDesktop(previous, resources: resources)
                }.value
                try? DesktopOTA(installation: installation, resources: resources).status("idle")
                let desktop = try LinuxDesktopProcess(installation: environment.installation, resources: resources,
                                                      displayMode: displayMode, tracksWindow: tracksWindow)
                desktop.onExit = { [weak self, weak desktop] status in
                    guard let self, let desktop, self.linuxDesktop === desktop else { return }
                    self.desktopExited(status)
                }
                linuxDesktop = desktop
            } else {
                let result = environment.installation.volume.withUnsafeFileSystemRepresentation { path in
                    aos_desktop_start(path)
                }
                guard result == 0 else { throw NSError(domain: NSPOSIXErrorDomain, code: Int(result)) }
            }
            conversation = Conversation(directory: environment.installation.directory)
            publishedHistory = nil
            historyPreview = nil
            current = Environment(id: environment.id, installation: installation, name: environment.name,
                                  manifest: manifest, issue: nil)
            notice = nil
        } catch {
            notice = error.localizedDescription
        }
    }

    func remove(_ id: UUID) {
        guard !started, !busy, let environment = environments.first(where: { $0.id == id }) else { return }
        do {
            try environment.installation.removeFromWorkspace()
            let directory = environment.installation.directory
            notice = nil
            Task {
                await LocalInference.shared.discardContext(for: directory)
                await reloadEnvironments()
            }
        } catch {
            notice = "無法刪除「\(environment.name)」。\(error.localizedDescription)"
        }
    }

    func returnToSelection() {
        guard !returningToSelection else { return }
        returningToSelection = true
        if let linuxDesktop {
            linuxDesktop.close()
            Task { [weak self, weak linuxDesktop] in
                try? await Task.sleep(for: .seconds(6))
                guard let self, let linuxDesktop, self.linuxDesktop === linuxDesktop else { return }
                returningToSelection = false
                notice = "桌面仍在關閉，請稍後再試。"
            }
            return
        }
        #if os(macOS)
        do {
            try AgenticOSInstance.reopenAfterQuit()
        } catch {
            returningToSelection = false
            notice = error.localizedDescription
        }
        #else
        returningToSelection = false
        #endif
    }

    private func desktopExited(_ status: Int32) {
        let resume = otaRestart && status == 0 ? current : nil
        let mode = linuxDesktop?.displayMode ?? .fallback
        let tracksWindow = linuxDesktop?.tracksWindow ?? false
        let offer = otaOffer
        let archive = otaArchive
        otaRestart = false
        otaTask?.cancel()
        otaTask = nil
        otaOffer = nil
        otaArchive = nil
        #if os(macOS)
        mediaWindows.closeAll()
        #endif
        linuxDesktop = nil
        current = nil
        ready = false
        returningToSelection = false
        consoleOutput = nil
        conversation = nil
        toolActivityVersion = 0
        toolsVisible = false
        publishedHistory = nil
        historyPreview = nil
        notice = status == 0 ? nil : "ARM64 Linux 桌面程序已結束（\(status)）。啟動紀錄存於這套安裝的 desktop.log。"
        if let resume, let offer, let archive, let resources = DesktopInstallation.linuxResources() {
            installing = true
            Task {
                defer { try? FileManager.default.removeItem(at: archive) }
                do {
                    _ = try await Task.detached(priority: .userInitiated) {
                        try resume.installation.applyDesktopUpdate(offer, archive: archive, resources: resources)
                    }.value
                    installing = false
                    await start(resume, displayMode: mode, tracksWindow: tracksWindow)
                } catch {
                    installing = false
                    await reloadEnvironments()
                    notice = error.localizedDescription
                }
            }
        } else {
            if let archive { try? FileManager.default.removeItem(at: archive) }
            Task { await reloadEnvironments() }
        }
    }

    func handleOTA(_ command: String) {
        guard let desktop = linuxDesktop, let environment = current, let version = version,
              let resources = DesktopInstallation.linuxResources(), otaTask == nil, !returningToSelection else { return }
        let updater = DesktopOTA(installation: environment.installation, resources: resources)
        if command == "restart", otaOffer != nil, otaArchive != nil {
            otaRestart = true
            returnToSelection()
            return
        }
        if otaArchive != nil { return }
        if command == "check" {
            otaOffer = nil
            otaTask = Task { [weak self, weak desktop] in
                guard let self, let desktop else { return }
                defer { if self.linuxDesktop === desktop { self.otaTask = nil } }
                do {
                    try updater.status("checking")
                    let offered = try await updater.latest(after: version)
                    guard self.linuxDesktop === desktop, !Task.isCancelled else { return }
                    if let offered, let asset = offered.apple_userland {
                        try updater.status("available", version: offered.version, token: asset.sha256, bytes: asset.size,
                                           items: "AgenticOS ARM64")
                        self.otaOffer = offered
                    } else {
                        try updater.status("current", version: version)
                    }
                } catch {
                    if self.linuxDesktop === desktop && !Task.isCancelled {
                        try? updater.status("error", error: error.localizedDescription)
                    }
                }
            }
        } else if let offer = otaOffer, let asset = offer.apple_userland, command == "apply\t" + asset.sha256 {
            otaTask = Task { [weak self, weak desktop] in
                guard let self, let desktop else { return }
                defer { if self.linuxDesktop === desktop { self.otaTask = nil } }
                do {
                    try updater.status("downloading", version: offer.version, bytes: asset.size)
                    let archive = try await updater.download(offer)
                    guard self.linuxDesktop === desktop, !Task.isCancelled else {
                        try? FileManager.default.removeItem(at: archive)
                        return
                    }
                    self.otaArchive = archive
                    try updater.status("staged", percent: 100, version: offer.version, bytes: asset.size)
                } catch {
                    if self.linuxDesktop === desktop && !Task.isCancelled {
                        if let archive = self.otaArchive { try? FileManager.default.removeItem(at: archive) }
                        self.otaArchive = nil
                        try? updater.status("error", error: error.localizedDescription)
                    }
                }
            }
        }
    }

    @discardableResult
    func post(_ type: UInt8, _ text: String = "") -> Bool {
        let accepted = linuxDesktop?.send(["frame", String(UnicodeScalar(type)), text])
            ?? text.withCString { aos_desktop_message(CChar(bitPattern: type), $0) }
        if !accepted {
            notice = "桌面暫時無法接收訊息。"
        }
        return accepted
    }

    func makeMicrophoneMeter() -> (Int) -> Void {
        // 桌面會保留音量值到錄音結束；每次錄音各自記住最後成功送達的值。
        var delivered: Int?
        return { level in
            guard level != delivered else { return }
            if self.post(UInt8(ascii: ","), String(level)) { delivered = level }
        }
    }

    @discardableResult
    func postFrames(_ frames: [Frame]) -> Bool {
        guard !frames.isEmpty else { return true }
        let accepted = linuxDesktop?.send(["frames", frames.map { [String(UnicodeScalar($0.0)), $0.1] }])
            ?? frames.allSatisfy { type, text in
                text.withCString { aos_desktop_message(CChar(bitPattern: type), $0) }
            }
        if !accepted {
            publishedHistory = nil
            notice = "桌面暫時無法接收訊息。"
        }
        return accepted
    }

    static func textFrames(first: UInt8, continuation: UInt8? = nil, _ text: String) -> [Frame] {
        let limit = Int(AOS_FRAME_LIMIT)
        if text.utf8.count <= limit { return [(first, text)] }
        var frames = [Frame]()
        var type = first
        var chunk = ""
        var bytes = 0
        for scalar in text.unicodeScalars {
            let size = scalar.utf8.count
            if bytes + size > limit {
                frames.append((type, chunk))
                guard let continuation else { return frames }
                type = continuation
                chunk.removeAll(keepingCapacity: true)
                bytes = 0
            }
            chunk.unicodeScalars.append(scalar)
            bytes += size
        }
        frames.append((type, chunk))
        return frames
    }

    private var visibleHistory: [TranscriptEntry] {
        TranscriptEntry.visibleSuffix(conversation?.entries ?? [], limit: Self.historyCapacity)
    }

    func synchronizeHistory(force: Bool = false) {
        let reset = force || historyPreview != nil
        historyPreview = nil
        let visible = visibleHistory
        var entries = visible[...]
        var frames: [Frame] = [(84, ""), (73, "apple\tAgenticOS"), (67, "apple")] // T、I、C
        if !reset, linuxDesktop != nil, let previous = publishedHistory {
            if previous == visible { return }
            if let last = previous.last, let index = visible.lastIndex(of: last) {
                entries = visible.suffix(from: index + 1)
            }
            // 桌面的環形緩衝區只有滿載才會移除最舊的訊息。
            if (previous + entries).suffix(Self.historyCapacity).elementsEqual(visible) {
                frames.removeAll()
            } else {
                entries = visible[...]
            }
        }
        for entry in entries {
            frames += entry.kind == .user
                ? Self.textFrames(first: 117, entry.text) // u
                : Self.textFrames(first: 97, continuation: 0x1e, entry.text) // a
        }
        if postFrames(frames) { publishedHistory = visible }
    }

    private static func suffix(of text: String, after previous: String) -> String? {
        guard !previous.isEmpty else { return text }
        var text = text
        var previous = previous
        return previous.withUTF8 { prefix in
            text.withUTF8 { bytes in
                guard bytes.count >= prefix.count,
                      memcmp(bytes.baseAddress!, prefix.baseAddress!, prefix.count) == 0 else { return nil }
                return String(decoding: bytes.dropFirst(prefix.count), as: UTF8.self)
            }
        }
    }

    static func homeReplyFrames(_ text: String, after previous: String?) -> [Frame] {
        if let previous, let delta = suffix(of: text, after: previous) {
            return delta.isEmpty ? [] : textFrames(first: 41, continuation: 41, delta) // )
        }
        return textFrames(first: 95, continuation: 41, text) // _
    }

    func showToolActivity(_ activity: ToolActivity) {
        // 舊桌面只認得單行狀態。新版另顯示每項工作的來源與本批經過時間。
        let safe = activity.names.prefix(4).map { name in
            (1...64).contains(name.utf8.count) && name.utf8.allSatisfy {
                (97...122).contains($0) || (48...57).contains($0) || [45, 46, 95].contains($0)
            } ? name : "tool"
        }
        let text: String
        if let batch = activity.batch, toolActivityVersion > 0 {
            let event = toolsVisible ? "update" : "start"
            let header: String
            if toolActivityVersion == 2 {
                let queued = batch.total - batch.completed - safe.count
                header = "v2\t\(event)\t\(batch.completed)\t\(queued)\n"
            } else {
                header = "v1\t\(event)\n"
            }
            text = header + safe.map { "apple\t\($0)\n" }.joined()
        } else {
            text = safe.joined(separator: " · ")
        }
        if post(0x1c, text) { toolsVisible = activity.batch != nil }
    }

    func previewHistory(prompt: String, reply: String) {
        var frames: [Frame]
        if let previous = historyPreview {
            frames = Self.historyReplyFrames(reply, after: previous)
        } else {
            guard !reply.isEmpty else { return }
            synchronizeHistory()
            guard publishedHistory != nil else { return }
            frames = Self.textFrames(first: 117, prompt) // u
            frames += Self.textFrames(first: 68, continuation: 0x1e, reply) // D
        }
        // 保留暫存狀態。即使傳送失敗，回覆結束時仍可從已儲存的紀錄重建桌面。
        historyPreview = reply
        postFrames(frames)
    }

    private static func historyReplyFrames(_ reply: String, after previous: String) -> [Frame] {
        if let delta = suffix(of: reply, after: previous) {
            return delta.isEmpty ? [] : textFrames(first: 0x1e, continuation: 0x1e, delta)
        }
        return [(0x1d, "")] + textFrames(first: 0x1e, continuation: 0x1e, reply)
    }

    func finishHistoryReply(saved: Bool) {
        guard let preview = historyPreview else {
            if saved { synchronizeHistory() }
            return
        }
        let visible = visibleHistory
        let turn = visible.suffix(2)
        guard saved, let publishedHistory, turn.first?.kind == .user,
              let reply = turn.last, reply.kind == .assistant,
              (publishedHistory + turn).suffix(Self.historyCapacity).elementsEqual(visible) else {
            synchronizeHistory(force: true)
            return
        }
        if postFrames(Self.historyReplyFrames(reply.text, after: preview) + [(69, "")]) { // E
            self.publishedHistory = visible
            historyPreview = nil
        } else {
            synchronizeHistory(force: true)
        }
    }

    func processFrames(receive: (UInt8, String) -> Void) {
        if let linuxDesktop {
            for (type, text) in linuxDesktop.drainFrames() { dispatch(type, text, receive: receive) }
            return
        }
        var payload = [CChar](repeating: 0, count: Int(AOS_FRAME_LIMIT) + 1)
        for _ in 0..<32 {
            let type = aos_desktop_receive(&payload, payload.count)
            guard type != 0 else { break }
            dispatch(UInt8(type), String(cString: payload), receive: receive)
        }
    }

    private func dispatch(_ type: UInt8, _ text: String, receive: (UInt8, String) -> Void) {
        switch type {
        #if os(macOS)
        case 94 where linuxDesktop != nil:
            ready = true
            _ = post(UInt8(HOST_MEDIA_FRAME), "ready")
            _ = post(UInt8(HOST_MEDIA_FRAME), "clips")
            _ = post(UInt8(HOST_MEDIA_FRAME), "queue-v1")
            _ = post(UInt8(HOST_MEDIA_FRAME), "volume-v1")
            _ = post(UInt8(HOST_MEDIA_FRAME), "seek-v1")
            mediaWindows.audioReport = { [weak self] value in
                _ = self?.post(UInt8(HOST_MEDIA_FRAME), value)
            }
            mediaWindows.timelineReport = mediaWindows.audioReport
            mediaWindows.volumeReport = { [weak self] value in
                self?.post(UInt8(HOST_MEDIA_FRAME), value) ?? false
            }
        case 76 where linuxDesktop != nil && ["media.netflix","media.spotify","media.player"].contains(text):
            _ = post(UInt8(HOST_MEDIA_FRAME), String(text.dropFirst("media.".count)))
            return
        case UInt8(HOST_MEDIA_FRAME):
            if let current, let linuxDesktop {
                mediaWindows.receive(text, installation:current.installation, volumes:linuxDesktop.volumes)
            }
            return
        #endif
        case 94: ready = true
        case 0x1c where text == "enable" || text == "enable-v2":
            toolActivityVersion = text == "enable-v2" ? 2 : 1
            return
        case 99: consoleOutput = text
        default: break
        }
        receive(type, text)
    }
}

struct DesktopScreenshot: FileDocument {
    static let readableContentTypes: [UTType] = [.png]
    let png: Data

    init(configuration: ReadConfiguration) throws {
        guard let data = configuration.file.regularFileContents else { throw CocoaError(.fileReadCorruptFile) }
        png = data
    }

    func fileWrapper(configuration: WriteConfiguration) throws -> FileWrapper {
        FileWrapper(regularFileWithContents: png)
    }

    init?(video: AppleMetalFrames?) async throws {
        let width = video?.width ?? Int(AOS_DESKTOP_WIDTH)
        let height = video?.height ?? Int(AOS_DESKTOP_HEIGHT)
        var pixels = Data(count: width * height * 3)
        if let video {
            let deadline = ContinuousClock.now + .seconds(1)
            while !pixels.withUnsafeMutableBytes({ aos_metal_copy_rgb(video.queue, $0.baseAddress, $0.count) }) {
                guard ContinuousClock.now < deadline else { return nil }
                try await Task.sleep(for: .milliseconds(8))
            }
        } else {
            guard pixels.withUnsafeMutableBytes({ aos_desktop_copy_rgb($0.baseAddress, $0.count) })
            else { return nil }
        }
        // 取樣和編碼都在交還畫格後執行，不讓壓縮工作阻塞下一次翻頁。
        let filter = Self.preferredFilter(pixels, width: width, height: height)
        png = try Self.encode(pixels, width: width, height: height, filter: filter)
    }

    private static func encode(_ pixels: Data, width: Int, height: Int, filter: Int32?) throws -> Data {
        let output = NSMutableData()
        guard let provider = CGDataProvider(data: pixels as CFData),
              let image = CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 24,
                                  bytesPerRow: width * 3, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.none.rawValue), provider: provider, decode: nil,
                                  shouldInterpolate: false, intent: .defaultIntent),
              let writer = CGImageDestinationCreateWithData(output, UTType.png.identifier as CFString, 1, nil)
        else { throw CocoaError(.fileWriteUnknown) }
        let properties = filter.map { [kCGImagePropertyPNGDictionary: [kCGImagePropertyPNGCompressionFilter: $0]] as CFDictionary }
        CGImageDestinationAddImage(writer, image, properties)
        guard CGImageDestinationFinalize(writer) else { throw CocoaError(.fileWriteUnknown) }
        return output as Data
    }

    // 文字和大片平色常以原色直接壓縮較小。照片和漸層則通常適合列間差分。
    // 分散擷取連續列，保留垂直方向的關聯。最多試算 1/16，完整畫面只編碼一次。
    private static func preferredFilter(_ pixels: Data, width: Int, height: Int) -> Int32? {
        let bands = min(8, max(4, height / 256))
        let rows = min(16, height / (16 * bands))
        guard rows >= 8, width >= 256 else { return nil }
        let bytes = rows * width * 3
        var sample = Data(capacity: bytes * bands)
        for band in 0..<bands {
            let y = (2 * band + 1) * height / (2 * bands) - rows / 2
            let start = y * width * 3
            sample.append(pixels[start..<(start + bytes)])
        }
        func size(_ filter: Int32) -> Int? {
            try? encode(sample, width: width, height: rows * bands, filter: filter).count
        }
        let raw = IMAGEIO_PNG_FILTER_NONE
        let delta = IMAGEIO_PNG_FILTER_UP | IMAGEIO_PNG_FILTER_PAETH
        guard let direct = size(raw), let predicted = size(delta) else { return nil }
        // 取樣段首列無法參考上一列，會高估差分所需空間。差距很小時優先用差分。
        return direct * 100 < predicted * 98 ? raw : delta
    }
}

// 分享表單只取得此刻的 PNG，使用者確認後才交給選定的服務。
private struct DesktopShareImage: Transferable, Identifiable {
    let id = UUID()
    let filename: String
    let png: Data
    let thumbnail: CGImage

    init(document: DesktopScreenshot, name: String) throws {
        try self.init(png: document.png, name: name)
    }

    init(png: Data, name: String) throws {
        filename = name + ".png"
        self.png = png
        let options: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceThumbnailMaxPixelSize: 1024
        ]
        guard let source = CGImageSourceCreateWithData(png as CFData, nil),
              let preview = CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary)
        else { throw CocoaError(.fileReadCorruptFile) }
        thumbnail = preview
    }

    static var transferRepresentation: some TransferRepresentation {
        DataRepresentation(exportedContentType: .png) { image in image.png }
            .suggestedFileName { $0.filename }
    }
}

private struct DesktopSharePreview: View {
    let image: DesktopShareImage
    var title: LocalizedStringKey = "分享螢幕截圖"
    @Environment(\.dismiss) private var dismiss
    var body: some View {
        let preview = Image(decorative: image.thumbnail, scale: 1)
        VStack(spacing: 16) {
            Text(title).font(.headline)
            preview.resizable().scaledToFit().clipShape(RoundedRectangle(cornerRadius: 8))
            Text(verbatim: image.filename).font(.caption).foregroundStyle(.secondary)
            HStack {
                Button("關閉") { dismiss() }.keyboardShortcut(.cancelAction)
                Spacer()
                ShareLink(item: image, preview: SharePreview(image.filename, image: preview)) {
                    Label("分享", systemImage: "square.and.arrow.up")
                }
                .buttonStyle(.borderedProminent)
                .accessibilityIdentifier("desktop-share-confirm")
            }
        }
        .padding(20)
        #if os(macOS)
        .frame(width: 540, height: 420)
        #endif
    }
}

// 跟隨傳輸項目的生命週期持有檔案權限，分享表單消失後仍可能正在讀取。
private final class DesktopSharedFile: Identifiable, Transferable, Sendable {
    let id = UUID()
    let url: URL
    let bytes: Int64
    private let scoped: Bool
    private let temporaryFolder: URL?

    convenience init(_ url: URL) throws { try self.init(url, temporaryFolder: nil) }

    private init(_ url: URL, temporaryFolder: URL?) throws {
        self.temporaryFolder = temporaryFolder
        guard url.isFileURL else { throw CocoaError(.fileReadUnsupportedScheme) }
        let access = url.startAccessingSecurityScopedResource()
        do {
            let info = try url.resourceValues(forKeys: [.isRegularFileKey, .isSymbolicLinkKey, .fileSizeKey])
            guard info.isRegularFile == true, info.isSymbolicLink != true,
                  let size = info.fileSize, FileManager.default.isReadableFile(atPath: url.path)
            else { throw CocoaError(.fileReadNoPermission) }
            self.url = url
            bytes = Int64(size)
            scoped = access
        } catch {
            if access { url.stopAccessingSecurityScopedResource() }
            throw error
        }
    }

    deinit {
        if scoped { url.stopAccessingSecurityScopedResource() }
        if let temporaryFolder { try? FileManager.default.removeItem(at: temporaryFolder) }
    }

    static var transferRepresentation: some TransferRepresentation {
        FileRepresentation(exportedContentType: .data) { item in
            let info = try item.url.resourceValues(forKeys: [.isRegularFileKey, .isSymbolicLinkKey])
            guard info.isRegularFile == true, info.isSymbolicLink != true else {
                throw CocoaError(.fileReadNoPermission)
            }
            return SentTransferredFile(item.url, allowAccessingOriginalFile: false)
        }
        .suggestedFileName { $0.url.lastPathComponent }
    }
}

private struct DesktopShareFiles: View {
    @Environment(\.dismiss) private var dismiss
    @State private var choosing = false
    @State private var files: [DesktopSharedFile] = []
    @State private var error: String?
    let directory: URL?

    init(directory: URL?, initial: [DesktopSharedFile] = []) {
        self.directory = directory
        _files = State(initialValue: initial)
    }

    var body: some View {
        VStack(spacing: 14) {
            Text("分享檔案").font(.headline)
            List {
                ForEach(files) { file in
                    HStack {
                        Image(systemName: "doc")
                        Text(verbatim: file.url.lastPathComponent).truncationMode(.middle)
                        Spacer()
                        Text(file.bytes.formatted(.byteCount(style: .file))).foregroundStyle(.secondary)
                        Button("移除", systemImage: "xmark.circle") {
                            files.removeAll { $0.id == file.id }
                        }.labelStyle(.iconOnly).buttonStyle(.borderless)
                    }
                }
            }
            .overlay {
                if files.isEmpty {
                    Button("選取檔案", systemImage: "folder") { choosing = true }
                }
            }
            if let error { Text(verbatim: error).foregroundStyle(.red) }
            HStack {
                Button("關閉") { dismiss() }.keyboardShortcut(.cancelAction)
                if !files.isEmpty {
                    Button("選取檔案", systemImage: "plus") { choosing = true }
                }
                Spacer()
                if !files.isEmpty {
                    Text(files.reduce(Int64(0)) { $0 + $1.bytes }.formatted(.byteCount(style: .file)))
                        .font(.caption).foregroundStyle(.secondary)
                    ShareLink(items: files, preview: { SharePreview($0.url.lastPathComponent) }) {
                        Label("分享", systemImage: "square.and.arrow.up")
                    }.buttonStyle(.borderedProminent)
                    .accessibilityIdentifier("desktop-share-files-confirm")
                }
            }
        }
        .padding(20)
        #if os(macOS)
        .frame(width: 560, height: 420)
        #endif
        .fileImporter(isPresented: $choosing, allowedContentTypes: [.data], allowsMultipleSelection: true) { result in
            do {
                var seen = Set(files.map { $0.url.standardizedFileURL })
                let additions = try result.get().filter { seen.insert($0.standardizedFileURL).inserted }
                    .map(DesktopSharedFile.init)
                files.append(contentsOf: additions)
                error = nil
            } catch let failure {
                if (failure as NSError).code != NSUserCancelledError { error = failure.localizedDescription }
            }
        }
        .fileDialogDefaultDirectory(directory)
    }
}

private struct DesktopClipboardShare: Identifiable {
    let id = UUID()
    enum Content {
        case text(String), link(URL), image(DesktopShareImage), files([DesktopSharedFile])
    }
    let content: Content

    static func message(_ text: String) -> Content? {
        guard !text.isEmpty else { return nil }
        if let url = URL(string: text, encodingInvalidCharacters: false),
           let scheme = url.scheme?.lowercased(), ["http","https"].contains(scheme),
           url.host?.isEmpty == false, url.user == nil, url.password == nil {
            return .link(url)
        }
        return .text(text)
    }

    #if os(macOS)
    @MainActor static func read(_ board: NSPasteboard) throws -> Content? {
        let files = board.readObjects(forClasses: [NSURL.self], options: [.urlReadingFileURLsOnly: true]) as? [URL] ?? []
        if !files.isEmpty { return .files(try files.map(DesktopSharedFile.init)) }
        if let png = board.data(forType: .png) {
            return .image(try DesktopShareImage(png: png, name: "Clipboard"))
        }
        if let tiff = board.data(forType: .tiff),
           let png = NSBitmapImageRep(data: tiff)?.representation(using: .png, properties: [:]) {
            return .image(try DesktopShareImage(png: png, name: "Clipboard"))
        }
        return (board.string(forType: .string) ?? board.string(forType: .URL)).flatMap(message)
    }
    #else
    @MainActor static func read(_ board: UIPasteboard) throws -> Content? {
        if board.hasURLs, let urls = board.urls, !urls.isEmpty, urls.allSatisfy(\.isFileURL) {
            return .files(try urls.map(DesktopSharedFile.init))
        }
        if board.hasImages, let png = board.data(forPasteboardType: UTType.png.identifier) ?? board.image?.pngData() {
            return .image(try DesktopShareImage(png: png, name: "Clipboard"))
        }
        return (board.string ?? board.url?.absoluteString).flatMap(message)
    }
    #endif
}

private struct DesktopClipboardPreview: View {
    let content: DesktopClipboardShare.Content
    @Environment(\.dismiss) private var dismiss
    var body: some View {
        switch content {
        case .files(let files): DesktopShareFiles(directory: nil, initial: files)
        case .image(let image): DesktopSharePreview(image: image, title: "分享剪貼簿")
        case .text(let text): preview(text) { ShareLink(item: text) }
        case .link(let url): preview(url.absoluteString) { ShareLink(item: url) }
        }
    }

    private func preview<Action: View>(_ text: String, @ViewBuilder action: () -> Action) -> some View {
        VStack(spacing: 16) {
            Text("分享剪貼簿").font(.headline)
            ScrollView {
                Text(verbatim: text).textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }
            HStack {
                Button("關閉") { dismiss() }.keyboardShortcut(.cancelAction)
                Spacer()
                action().buttonStyle(.borderedProminent).accessibilityIdentifier("desktop-share-clipboard-confirm")
            }
        }
        .padding(20)
        #if os(macOS)
        .frame(width: 520, height: 360)
        #endif
    }
}

// 只在使用者要求分享時索取資料，舊客體不認得此訊框時由呼叫端逾時取消。
private final class GuestClipboardRequest {
    let ticket = "V2:" + UUID().uuidString
    private var sequence = 0
    private var kind: Character?
    private var data = Data()
    private var paths: [String] = []

    func consume(_ packet: String, root: URL) throws -> DesktopClipboardShare.Content? {
        let bytes = packet.utf8
        guard bytes.starts(with: ticket.utf8) else { return nil }
        let body = bytes.dropFirst(ticket.utf8.count)
        // 使用位元組解析標頭，避免分段開頭的組合符號併入類型字元。
        guard body.count >= 9, body.count <= 16329, sequence <= 999,
              body.prefix(8).elementsEqual(String(format: "%03d%05d", sequence, body.count - 9).utf8),
              let code = body.dropFirst(8).first, code < 128 else { throw CocoaError(.fileReadCorruptFile) }
        sequence += 1
        let tag = Character(UnicodeScalar(code))
        let payload = body.dropFirst(9)
        if tag == "E", payload.isEmpty {
            switch kind {
            case "P":
                guard let png = Data(base64Encoded: data), png.starts(with: [137,80,78,71,13,10,26,10])
                else { throw CocoaError(.fileReadCorruptFile) }
                return .image(try DesktopShareImage(png: png, name: "AgenticOS-Clipboard"))
            case "T":
                guard let text = String(data: data, encoding: .utf8),
                      let content = DesktopClipboardShare.message(text) else { throw CocoaError(.fileReadCorruptFile) }
                return content
            case "F":
                return .files(try paths.map { try DesktopSharedFile.guest($0, root: root) })
            default: throw CocoaError(.fileReadCorruptFile)
            }
        }
        guard !payload.isEmpty, kind == nil || kind == tag else { throw CocoaError(.fileReadCorruptFile) }
        kind = tag
        switch tag {
        case "P", "T":
            guard data.count + payload.count <= (tag == "P" ? 4192256 : 16384) else {
                throw CocoaError(.fileReadTooLarge)
            }
            data.append(contentsOf: payload)
        case "F":
            guard paths.count < 256, payload.count < 4096 else { throw CocoaError(.fileReadTooLarge) }
            paths.append(String(decoding: payload, as: UTF8.self))
        default: throw CocoaError(.fileReadCorruptFile)
        }
        return nil
    }
}

private extension DesktopSharedFile {
    // 僅限客體使用者目錄。從已開啟的描述元建立快照，避免預覽後檔案被替換。
    static func guest(_ path: String, root: URL) throws -> DesktopSharedFile {
        let parts = path.split(separator: "/", omittingEmptySubsequences: false)
        guard parts.count >= 4, parts.prefix(3).elementsEqual(["", "home", "agenticos"]),
              parts.dropFirst(3).allSatisfy({ !$0.isEmpty && !$0.hasPrefix(".") }),
              !path.contains("\0"), !path.contains("\u{FFFD}"), let name = parts.last
        else { throw CocoaError(.fileReadNoPermission) }
        // 系統容器可能經過 /var 等別名。先開啟可信的安裝目錄，再禁止客體路徑內的所有連結。
        let parent = open(root.deletingLastPathComponent().path, O_RDONLY | O_DIRECTORY | O_CLOEXEC)
        guard parent >= 0 else { throw CocoaError(.fileReadNoPermission) }
        defer { _ = close(parent) }
        let fd = openat(parent, root.lastPathComponent + path, O_RDONLY | O_NOFOLLOW_ANY | O_NONBLOCK | O_CLOEXEC)
        guard fd >= 0 else { throw CocoaError(.fileReadNoPermission) }
        defer { _ = close(fd) }
        var info = stat()
        guard fstat(fd, &info) == 0, info.st_mode & S_IFMT == S_IFREG, info.st_nlink == 1
        else { throw CocoaError(.fileReadNoPermission) }
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: false,
                                                 attributes: [.posixPermissions: 0o700])
        do {
            let url = folder.appendingPathComponent(String(name), isDirectory: false)
            guard fclonefileat(fd, AT_FDCWD, url.path, 0) == 0 else { throw CocoaError(.fileWriteUnknown) }
            return try DesktopSharedFile(url, temporaryFolder: folder)
        } catch {
            try? FileManager.default.removeItem(at: folder)
            throw error
        }
    }
}

private struct DesktopVolumePicker: View {
    let desktop: LinuxDesktopProcess
    @Environment(\.dismiss) private var dismiss
    @State private var choosing = false

    var body: some View {
        NavigationStack {
            List {
                Section("已連接") {
                    if desktop.volumes.grants.isEmpty { Text("尚未連接外接磁碟").foregroundStyle(.secondary) }
                    ForEach(desktop.volumes.grants) { grant in
                        HStack {
                            VStack(alignment: .leading) {
                                Text(verbatim: grant.url.lastPathComponent)
                                if grant.mountPath.isEmpty || grant.disconnecting {
                                    ProgressView().controlSize(.small)
                                } else {
                                    Text(verbatim: grant.mountPath).font(.caption).foregroundStyle(.secondary)
                                }
                            }
                            Spacer()
                            Button("中斷連接") { desktop.volumes.detach(grant, from: desktop, forget: true) }
                                .disabled(grant.mountPath.isEmpty || grant.disconnecting)
                        }
                    }
                }
                Section("可連接的位置") {
                    ForEach(desktop.volumes.available, id: \.self) { url in
                        if !desktop.volumes.grants.contains(where: { $0.url.standardizedFileURL == url.standardizedFileURL }) {
                            Button { desktop.volumes.attach(url, to: desktop) } label: {
                                Label(url.lastPathComponent, systemImage: "externaldrive")
                            }
                        }
                    }
                    Button("選取磁碟或資料夾", systemImage: "folder.badge.plus") { choosing = true }
                }
                if let error = desktop.volumes.error { Text(verbatim: error).foregroundStyle(.red) }
            }
            .navigationTitle("外接磁碟")
            .toolbar { ToolbarItem(placement: .confirmationAction) { Button("完成") { dismiss() } } }
        }
        #if os(macOS)
        .frame(minWidth: 480, minHeight: 340)
        #endif
        .onAppear { desktop.volumes.refresh() }
        .fileImporter(isPresented: $choosing, allowedContentTypes: [.folder]) { result in
            switch result {
            case .success(let url): desktop.volumes.attach(url, to: desktop)
            case .failure(let error):
                if (error as NSError).code != NSUserCancelledError { desktop.volumes.error = error.localizedDescription }
            }
        }
    }
}

// 關閉即時提醒不會移除核對紀錄。
struct DesktopToolReview: View {
    let attempt: ToolAttempt
    var recordedAt: Date? = nil
    var reviewed: Binding<Bool>? = nil
    var dismiss: (() -> Void)? = nil

    private var title: LocalizedStringKey {
        switch attempt.status {
        case .interrupted: "上次派送未完整結束"
        case .cancelled: "已停止回覆"
        case .failed: "回覆未完成"
        default: "修改結果待確認"
        }
    }

    private func metric(_ label: LocalizedStringKey, _ count: Int) -> some View {
        HStack(spacing: 4) {
            Text(label).foregroundStyle(.secondary)
            Text(verbatim: String(count)).monospacedDigit().fontWeight(.semibold)
        }
        .accessibilityElement(children: .combine)
    }

    private var summary: some View {
        ViewThatFits(in: .horizontal) {
            HStack(spacing: 16) {
                metric("工具已回覆", attempt.replied)
                metric("其中回報錯誤", attempt.failed)
                metric("結果未確認", attempt.unconfirmed)
                metric("未派送", attempt.unsent)
            }.fixedSize()
            Grid(alignment: .leading, horizontalSpacing: 14) {
                GridRow { metric("工具已回覆", attempt.replied); metric("其中回報錯誤", attempt.failed) }
                GridRow { metric("結果未確認", attempt.unconfirmed); metric("未派送", attempt.unsent) }
            }
        }
        .font(.callout)
    }

    var body: some View {
        HStack(alignment: .top, spacing: 10) {
            Image(systemName: attempt.writes > 0 ? "exclamationmark.triangle.fill" : "info.circle.fill")
                .foregroundStyle(attempt.writes > 0 ? Color.orange : Color.accentColor)
                .accessibilityHidden(true)
            VStack(alignment: .leading, spacing: 6) {
                HStack(alignment: .firstTextBaseline) {
                    Text(title).font(.headline)
                    if let reviewed {
                        Spacer(minLength: 8)
                        Button {
                            reviewed.wrappedValue.toggle()
                        } label: {
                            Label(LocalizedStringKey(reviewed.wrappedValue ? "已核對" : "標為已核對"),
                                  systemImage: reviewed.wrappedValue ? "checkmark.circle.fill" : "circle")
                                .font(.callout).fixedSize()
                                .padding(.vertical, 4).contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .foregroundStyle(reviewed.wrappedValue ? Color.secondary : Color.accentColor)
                        .accessibilityLabel(LocalizedStringKey(reviewed.wrappedValue ? "改回待核對" : "標為已核對"))
                        .help(LocalizedStringKey(reviewed.wrappedValue ? "改回待核對" : "標為已核對"))
                    }
                }
                if let recordedAt {
                    Text(recordedAt, format: .dateTime.year().month().day().hour().minute().second())
                        .font(.caption).foregroundStyle(.secondary)
                    HStack(spacing: 14) {
                        metric("已派送修改", attempt.writes)
                        metric("修改未確認", attempt.unconfirmedWrites)
                    }.font(.callout)
                }
                summary
                if attempt.status == .interrupted {
                    Text("僅顯示最後一次修改的派送或回覆進度。請先核對實際狀態。")
                } else if attempt.unconfirmedWrites > 0 {
                    Text("有修改操作尚未收到結果。請先核對桌面或顯示設定，避免重複執行。")
                } else if attempt.writes > 0 {
                    Text("已派送的修改操作不會自動撤銷。重試前請先核對結果。")
                }
            }
            .fixedSize(horizontal: false, vertical: true)
            Spacer(minLength: 0)
            if let dismiss {
                Button(action: dismiss) {
                    Image(systemName: "xmark.circle.fill")
                        .foregroundStyle(.secondary)
                        .frame(width: 28, height: 28)
                        .contentShape(Rectangle())
                }
                    .buttonStyle(.plain)
                    .accessibilityLabel("關閉")
                    .help("關閉")
                    .accessibilityIdentifier("desktop-tool-review-close")
            }
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 10)
        .overlay(alignment: .top) { Divider() }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("desktop-tool-review")
    }
}

// 桌面提示和歷史沿用同一組計數與警語。歷史項目不提供重送操作。
struct DesktopReviewList: View {
    let log: ToolReviewLog
    var writesOnly = false
    var pendingOnly = false
    let edit: (ToolReviewLog.Edit) -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            if !log.saved {
                Label("無法讀寫核對紀錄。新紀錄可能只保留到本次桌面結束。", systemImage: "exclamationmark.triangle")
                    .foregroundStyle(.secondary).padding()
            }
            let visible = log.visibleIndices(writesOnly: writesOnly, pendingOnly: pendingOnly)
            if visible.isEmpty {
                Text("沒有符合條件的工具紀錄。").foregroundStyle(.secondary).padding()
            }
            ForEach(visible, id: \.self) { index in
                let entry = log.records[index]
                DesktopToolReview(attempt: entry.attempt, recordedAt: entry.date, reviewed: Binding(
                    get: { entry.isReviewed },
                    set: { edit(.setReviewed(index: index, value: $0)) }
                ))
                .disabled(!log.saved)
                .accessibilityIdentifier("desktop-review-\(index)")
            }
        }
    }
}

struct DesktopTurnList: View {
    let page: ConversationTurns.Page
    @Binding var expanded: Int?

    private func elapsed(_ ms: UInt32) -> String {
        if ms < 1000 { return "\(ms) ms" }
        return (Double(ms) / 1000).formatted(.number.precision(.fractionLength(0...3))) + " s"
    }

    private func metric(_ label: LocalizedStringKey, _ value: String) -> some View {
        HStack(spacing: 5) {
            Text(label).foregroundStyle(.secondary)
            Text(verbatim: value).fontWeight(.medium).monospacedDigit()
        }
        .accessibilityElement(children: .combine)
    }

    private func tokens(_ counts: ConversationUsage.Counts?) -> String {
        guard let counts, counts.reported > 0 else { return "—" }
        return String(counts.tokens)
    }

    private func portion(_ counts: ConversationUsage.Counts) -> String {
        counts.detailReported > 0 ? "\(counts.detailTokens) / \(counts.detailBase)" : "—"
    }

    private func summary(_ row: ConversationTurns.Row) -> some View {
        let tools = row.tools
        return VStack(alignment: .leading, spacing: 7) {
            HStack(spacing: 10) {
                Text(verbatim: "#\(row.id)").font(.headline).monospacedDigit()
                if let timing = row.timing {
                    Label(elapsed(timing.durationMS), systemImage: "clock")
                        .monospacedDigit().font(.subheadline)
                        .accessibilityLabel(Text("回覆耗時") + Text(verbatim: " " + elapsed(timing.durationMS)))
                }
                if row.usage?.incomplete ?? true {
                    Text("用量不完整").foregroundStyle(.secondary).font(.caption)
                }
                Spacer(minLength: 0)
                if tools.failed > 0 {
                    Label(String(tools.failed), systemImage: "exclamationmark.triangle.fill")
                        .foregroundStyle(.orange).accessibilityLabel(Text("工具失敗") + Text(verbatim: " \(tools.failed)"))
                }
                if tools.reused > 0 {
                    Label(String(tools.reused), systemImage: "arrow.triangle.2.circlepath")
                        .foregroundStyle(.tint).accessibilityLabel(Text("重用結果") + Text(verbatim: " \(tools.reused)"))
                }
                Image(systemName: expanded == row.id ? "chevron.up" : "chevron.down")
                    .foregroundStyle(.secondary).accessibilityHidden(true)
            }
            ViewThatFits(in: .horizontal) {
                HStack(spacing: 20) {
                    metric("輸入", tokens(row.usage?.input))
                    metric("輸出", tokens(row.usage?.output))
                    metric("工具呼叫", String(row.toolCalls))
                }.fixedSize()
                VStack(alignment: .leading, spacing: 5) {
                    metric("輸入", tokens(row.usage?.input))
                    metric("輸出", tokens(row.usage?.output))
                    metric("工具呼叫", String(row.toolCalls))
                }
            }
        }
        .contentShape(Rectangle())
    }

    private func timingDetail(_ timing: ReplyTiming) -> some View {
        let total = timing.durationMS
        let summary = min(total, timing.summaryMS)
        let tools = min(total - summary, timing.toolWaitMS)
        let retry = min(total - summary - tools, timing.retryWaitMS)
        let other = total - summary - tools - retry
        return VStack(alignment: .leading, spacing: 8) {
            LazyVGrid(columns: [GridItem(.adaptive(minimum: 138), alignment: .leading)], alignment: .leading, spacing: 6) {
                metric("回覆耗時", elapsed(total))
                metric("首段預覽", timing.firstPreviewMS.map(elapsed) ?? "—")
            }
            if summary > 0 || tools > 0 || retry > 0 {
                GeometryReader { area in
                    let unit = area.size.width / CGFloat(max(1, total))
                    HStack(spacing: 0) {
                        Color.indigo.frame(width: unit * CGFloat(summary))
                        Color.teal.frame(width: unit * CGFloat(tools))
                        Color.orange.frame(width: unit * CGFloat(retry))
                        Color.blue.frame(maxWidth: .infinity)
                    }
                }
                .frame(height: 6).clipShape(Capsule()).accessibilityHidden(true)
                LazyVGrid(columns: [GridItem(.adaptive(minimum: 134), alignment: .leading)], alignment: .leading, spacing: 6) {
                    if summary > 0 { stage("自動摘要", ms: summary, color: .indigo) }
                    if tools > 0 { stage("工具等待", ms: tools, color: .teal) }
                    if retry > 0 { stage("重試等待", ms: retry, color: .orange) }
                    stage("其餘時間", ms: other, color: .blue)
                }
                Text("工具並行時只計一次等待。其餘時間包含模型請求和準備工作。")
                    .foregroundStyle(.secondary).font(.caption).fixedSize(horizontal: false, vertical: true)
            }
        }
    }

    private func stage(_ label: LocalizedStringKey, ms: UInt32, color: Color) -> some View {
        HStack(spacing: 5) {
            Circle().fill(color).frame(width: 7, height: 7).accessibilityHidden(true)
            metric(label, elapsed(ms))
        }
    }

    private func detail(_ row: ConversationTurns.Row) -> some View {
        let tools = row.tools
        return VStack(alignment: .leading, spacing: 10) {
            if let timing = row.timing {
                timingDetail(timing)
                Divider()
            }
            if let usage = row.usage {
                LazyVGrid(columns: [GridItem(.adaptive(minimum: 138), alignment: .leading)], alignment: .leading, spacing: 8) {
                    metric("輸入回報", "\(usage.input.reported) / \(usage.rounds)")
                    metric("輸出回報", "\(usage.output.reported) / \(usage.rounds)")
                    metric("快取輸入", portion(usage.input))
                    metric("推理輸出", portion(usage.output))
                    if usage.retries > 0 {
                        metric("模型重試次數", String(usage.retries))
                        metric("預定重試等待", "\(usage.retryDelayMS) ms")
                    }
                }
                Text("回報顯示幾輪有資料。快取和推理的分母只計入有回報該細項的輪次。")
                    .foregroundStyle(.secondary).font(.caption).fixedSize(horizontal: false, vertical: true)
            } else {
                Text("這筆回覆沒有模型用量紀錄。").foregroundStyle(.secondary)
            }
            if tools.untracked > 0 && tools.untracked == row.toolCalls {
                Divider()
                Text("舊版只記錄工具呼叫次數，無法判斷執行結果與耗時。")
                    .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            } else if row.toolCalls > 0 {
                Divider()
                LazyVGrid(columns: [GridItem(.adaptive(minimum: 138), alignment: .leading)], alignment: .leading, spacing: 8) {
                    metric("實際執行", String(tools.executions))
                    metric("工具失敗", String(tools.failed))
                    metric("重用結果", String(tools.reused))
                    metric("未記錄狀態", String(tools.untracked))
                    metric("耗時合計", tools.executions > 0 ? "\(tools.milliseconds) ms" : "—")
                    metric("最久單次", tools.executions > 0 ? "\(tools.longest) ms" : "—")
                }
                Text("各工具耗時分別加總，並行執行時可能超過實際等待時間。")
                    .foregroundStyle(.secondary).font(.caption).fixedSize(horizontal: false, vertical: true)
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(12).background(.quaternary, in: RoundedRectangle(cornerRadius: 10))
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            if page.items.isEmpty {
                Text("沒有符合條件的回覆。").foregroundStyle(.secondary).padding()
            }
            ForEach(page.items) { row in
                Button { expanded = expanded == row.id ? nil : row.id } label: {
                    summary(row).padding(.vertical, 12).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityValue(expanded == row.id ? Text("已展開") : Text("已收合"))
                .accessibilityIdentifier("desktop-turn-\(row.id)")
                if expanded == row.id { detail(row).padding(.bottom, 12) }
                Divider()
            }
        }
        .font(.callout).padding(.horizontal)
    }
}

struct DesktopContextControls: View {
    let conversation: Conversation
    @State private var failed = false

    private func update(_ enabled: Bool, clear: Bool = false) {
        do { try conversation.setAutoCompact(enabled, clear: clear) }
        catch { failed = true }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            Toggle(isOn: Binding(get: { conversation.autoCompact }, set: { update($0) })) {
                Text("自動摘要較早對話")
                    .font(.headline)
            }
            .toggleStyle(.switch)
            .accessibilityIdentifier("desktop-auto-context")
            if conversation.summarizing {
                ProgressView("正在摘要較早的訊息…").controlSize(.small)
            } else {
                Text("對話過長時會使用目前模型，可能增加用量。關閉後保留已存摘要。")
                    .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            if let summary = conversation.contextSummary {
                HStack(alignment: .firstTextBaseline) {
                    DisclosureGroup("已存摘要") {
                        ScrollView {
                            Text(verbatim: summary).font(.callout).textSelection(.enabled).frame(maxWidth: .infinity, alignment: .leading)
                        }.frame(maxHeight: 110)
                    }
                    Spacer()
                    Button("清除摘要") { update(conversation.autoCompact, clear: true) }.buttonStyle(.borderless)
                }
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding().disabled(!conversation.storageAvailable || conversation.sending)
        .alert("無法儲存摘要設定。", isPresented: $failed) { Button("完成") {} }
    }
}

// 檔案配置包含檔案系統的區塊，文字用量只計內容，避免把兩者當成全機用量。
struct DesktopConversationStorage: View {
    let storage: ConversationStorage
    @Binding var expanded: Bool

    private func size(_ bytes: Int64) -> String {
        if bytes < 1000 { return "\(bytes) B" }
        return bytes.formatted(.byteCount(style: .file, spellsOutZero: false))
    }

    private func metric(_ title: LocalizedStringKey, _ bytes: Int64) -> some View {
        HStack(alignment: .firstTextBaseline) {
            Text(title).foregroundStyle(.secondary)
            Spacer(minLength: 12)
            Text(verbatim: size(bytes)).fontWeight(.medium)
        }
        .accessibilityElement(children: .combine)
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 11) {
            Button { expanded.toggle() } label: {
                HStack(spacing: 8) {
                    Image(systemName: "internaldrive").foregroundStyle(Color.accentColor)
                    Text("對話儲存空間").fontWeight(.semibold)
                    Spacer()
                    Text(verbatim: size(storage.fileBytes)).foregroundStyle(.secondary)
                    Image(systemName: expanded ? "chevron.up" : "chevron.down").font(.caption.weight(.semibold))
                        .foregroundStyle(.secondary)
                }
                .frame(minHeight: 44)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityValue(expanded ? Text("已展開") : Text("已收合"))
            .accessibilityIdentifier("desktop-show-conversation-storage")
            if expanded {
                metric("磁碟占用", storage.allocatedBytes)
                if let bytes = storage.lastWriteBytes {
                    metric(storage.incremental ? "上次寫入（僅尾端）" : "上次寫入（完整）", Int64(bytes))
                }
                Divider()
                HStack(spacing: 6) {
                    Text("工具文字").fontWeight(.semibold)
                    Spacer()
                    Text("已壓縮筆數").foregroundStyle(.secondary)
                    Text(verbatim: String(storage.compressedTools))
                }
                if storage.toolBytes > 0 {
                    GeometryReader { proxy in
                        let fraction = CGFloat(storage.storedToolBytes) / CGFloat(storage.toolBytes)
                        Capsule().fill(.quaternary)
                            .overlay(alignment: .leading) {
                                Capsule().fill(Color.accentColor).frame(width: max(2, proxy.size.width * fraction))
                            }
                    }.frame(height: 6).accessibilityHidden(true)
                }
                metric("工具原文", Int64(storage.toolBytes))
                metric("記憶體內的工具文字", Int64(storage.storedToolBytes))
                Text("僅計工具文字內容。對話檔仍保留完整原文。")
                    .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
        }
        .font(.callout).monospacedDigit()
        .padding(.horizontal, 14).padding(.bottom, expanded ? 14 : 0)
        .background(.secondary.opacity(0.08), in: RoundedRectangle(cornerRadius: 10))
        .accessibilityIdentifier("desktop-conversation-storage")
    }
}


private struct DesktopTurnHistory: View {
    @State private var showingStorage = false
    let conversation: Conversation
    @Environment(\.dismiss) private var dismiss
    @State private var filter = ConversationTurns.Filter.all
    @State private var minimumMS: UInt32?
    @State private var cursors = [String]()
    @State private var expanded: Int?

    var body: some View {
        NavigationStack {
            VStack(spacing: 0) {
                HStack {
                    Picker("篩選", selection: $filter) {
                        Text("全部").tag(ConversationTurns.Filter.all)
                        Text("有工具呼叫").tag(ConversationTurns.Filter.tools)
                        Text("工具失敗").tag(ConversationTurns.Filter.failed)
                        Text("重用結果").tag(ConversationTurns.Filter.reused)
                        Text("用量不完整").tag(ConversationTurns.Filter.incomplete)
                        Text("曾重試模型請求").tag(ConversationTurns.Filter.retried)
                    }
                    .pickerStyle(.menu).labelsHidden().fixedSize()
                    .accessibilityIdentifier("desktop-turn-filter")
                    .onChange(of: filter) { _, _ in cursors.removeAll(); expanded = nil }
                    Picker("回覆耗時下限", selection: $minimumMS) {
                        Text("不限耗時").tag(nil as UInt32?)
                        ForEach([1, 5, 10, 30, 60], id: \.self) { seconds in
                            Text(verbatim: "≥ \(seconds) s").tag(UInt32(seconds * 1000) as UInt32?)
                        }
                    }
                    .pickerStyle(.menu).labelsHidden().fixedSize()
                    .accessibilityIdentifier("desktop-turn-duration")
                    .onChange(of: minimumMS) { _, _ in cursors.removeAll(); expanded = nil }
                    Spacer()
                    ViewThatFits(in: .horizontal) {
                        Text("已保存回覆").fixedSize()
                        Image(systemName: "bubble.left").accessibilityLabel("已保存回覆")
                    }.foregroundStyle(.secondary)
                    Text(verbatim: String(conversation.usage.replies)).monospacedDigit().fontWeight(.semibold)
                }.padding()
                Divider()
                DesktopContextControls(conversation: conversation)
                Divider()
                let page = conversation.turnPage(filter: filter, cursor: cursors.last, limit: 8, minimumMS: minimumMS)
                ScrollView {
                    if conversation.storageAvailable {
                        DesktopConversationStorage(storage: conversation.storage, expanded: $showingStorage)
                            .padding(.horizontal).padding(.top, 12)
                    }
                    if let page {
                        DesktopTurnList(page: page, expanded: $expanded)
                    }
                }.id(cursors.last ?? "\(filter.rawValue)-\(minimumMS ?? 0)")
                Divider()
                HStack {
                    Button("較新回覆") { _ = cursors.popLast(); expanded = nil }.disabled(cursors.isEmpty)
                    Spacer()
                    Text("用量單位為 token，— 表示未回報。").font(.caption).foregroundStyle(.secondary)
                    Spacer()
                    Button("較舊回覆") {
                        if let next = page?.next { cursors.append(next); expanded = nil }
                    }.disabled(page?.next == nil)
                }.padding()
            }
            .navigationTitle("逐輪用量")
            .toolbar { ToolbarItem(placement: .confirmationAction) { Button("完成") { dismiss() } } }
        }
        #if os(macOS)
        .frame(minWidth: 440, idealWidth: 640, minHeight: 420, idealHeight: 620)
        #endif
    }
}

private struct DesktopReviewHistory: View {
    let conversation: Conversation
    @Environment(\.dismiss) private var dismiss
    @State private var clearing = false
    @State private var clearAll = false
    @State private var snapshot = [ToolReviewLog.Record]()
    @State private var failed = false
    @State private var writesOnly = false
    @State private var pendingOnly = false

    private func askToClear(_ records: [ToolReviewLog.Record], all: Bool) {
        snapshot = records
        clearAll = all
        clearing = true
    }

    var body: some View {
        let log = conversation.usage.reviews
        NavigationStack {
            VStack(spacing: 0) {
                HStack {
                    Picker("工具核對紀錄", selection: $pendingOnly) {
                        Text("全部").tag(false)
                        Text("只看待核對").tag(true)
                    }
                    .pickerStyle(.segmented).labelsHidden().frame(maxWidth: 235)
                    .accessibilityIdentifier("desktop-tool-reviews-filter")
                    Spacer()
                    Text("待核對").foregroundStyle(.secondary)
                    Text(verbatim: String(log.pendingCount)).monospacedDigit().fontWeight(.semibold)
                }.padding(.horizontal).padding(.top, 10)
                Toggle("只看有修改操作的紀錄", isOn: $writesOnly)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal).padding(.vertical, 10)
                ScrollView {
                    DesktopReviewList(log: log, writesOnly: writesOnly, pendingOnly: pendingOnly) { edit in
                        do { try conversation.editReviews(edit, matching: log.records) } catch { failed = true }
                    }
                    .disabled(conversation.sending)
                    .frame(maxWidth: .infinity, alignment: .leading)
                }
                Divider()
                HStack {
                    Text("最多保留 8 筆，優先保留待核對紀錄。").foregroundStyle(.secondary).font(.callout)
                    Spacer()
                    Menu("清除紀錄") {
                        Button("清除已核對", role: .destructive) { askToClear(log.records, all: false) }
                            .disabled(!log.saved || log.pendingCount == log.records.count)
                        Button("清除全部紀錄", role: .destructive) { askToClear(log.records, all: true) }
                    }
                    .fixedSize()
                    .disabled(conversation.sending || (log.records.isEmpty && log.saved))
                    .accessibilityIdentifier("desktop-tool-reviews-clear")
                }.padding()
            }
            .navigationTitle("工具核對紀錄")
            .toolbar { ToolbarItem(placement: .confirmationAction) { Button("完成") { dismiss() } } }
            .confirmationDialog(LocalizedStringKey(clearAll ? "清除這個環境的全部工具核對紀錄？" : "清除已核對的紀錄？"),
                                isPresented: $clearing, titleVisibility: .visible) {
                Button(LocalizedStringKey(clearAll ? "清除全部紀錄" : "清除已核對"), role: .destructive) {
                    do {
                        if clearAll { try conversation.clearReviews(matching: snapshot) }
                        else { try conversation.editReviews(.removeReviewed, matching: snapshot) }
                    } catch { failed = true }
                }
                Button("取消", role: .cancel) {}
            } message: {
                Text("包含篩選後隱藏的紀錄。對話及本次派送統計會保留，已送出的操作不會撤銷。")
            }
            .alert("無法更新核對紀錄，請確認清單及儲存狀態。", isPresented: $failed) { Button("完成") {} }
        }
        #if os(macOS)
        .frame(minWidth: 440, idealWidth: 580, minHeight: 330, idealHeight: 470)
        #endif
    }
}

// 統計只保留數值，避免解析度切換後持有舊的 Metal 緩衝區。
struct DesktopFramePoint {
    let time: TimeInterval
    let sample: DesktopFrameSample
}

struct DesktopFramePanel: View {
    let points: [DesktopFramePoint]
    private let mint = Color(red: 0.32, green: 0.93, blue: 0.79)
    private let blue = Color(red: 0.42, green: 0.72, blue: 1.0)

    private func rate(_ title: LocalizedStringKey, _ value: UInt64, _ color: Color) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: 4) {
            Text(title).font(.caption).foregroundStyle(color)
            Text(verbatim: String(value)).font(.system(size: 20, weight: .semibold, design: .rounded))
            Text(verbatim: "FPS").font(.caption2).foregroundStyle(.secondary)
        }
        .accessibilityElement(children: .combine)
    }

    private func chart(now: TimeInterval) -> some View {
        Canvas { context, size in
            let ceiling = points.reduce(UInt64(30)) { max($0, $1.sample.presented_1s, $1.sample.published_1s) }
            let top = CGFloat((ceiling + 29) / 30 * 30)
            let rect = CGRect(origin: .zero, size: size).insetBy(dx: 3, dy: 4)
            var grid = Path()
            for y in [rect.minY, rect.midY, rect.maxY] {
                grid.move(to: CGPoint(x: rect.minX, y: y))
                grid.addLine(to: CGPoint(x: rect.maxX, y: y))
            }
            context.stroke(grid, with: .color(.white.opacity(0.16)), style: StrokeStyle(lineWidth: 0.6, dash: [2, 3]))
            func plot(_ key: KeyPath<DesktopFrameSample, UInt64>, color: Color, filled: Bool) {
                var line = Path()
                var start: CGPoint?
                for point in points {
                    let x = rect.maxX - CGFloat((now - point.time) / 30) * rect.width
                    let y = rect.maxY - CGFloat(point.sample[keyPath: key]) / top * rect.height
                    let p = CGPoint(x: x, y: y)
                    if start == nil { line.move(to: p); start = p } else { line.addLine(to: p) }
                }
                guard let start, let end = line.currentPoint else { return }
                if filled {
                    var area = line
                    area.addLine(to: CGPoint(x: end.x, y: rect.maxY))
                    area.addLine(to: CGPoint(x: start.x, y: rect.maxY))
                    area.closeSubpath()
                    context.fill(area, with: .linearGradient(Gradient(colors: [color.opacity(0.24), color.opacity(0.02)]),
                                                            startPoint: .zero, endPoint: CGPoint(x: 0, y: size.height)))
                }
                context.stroke(line, with: .color(color), style: StrokeStyle(lineWidth: filled ? 1.8 : 1.4,
                                                                             lineJoin: .round, dash: filled ? [] : [4, 3]))
                context.fill(Path(ellipseIn: CGRect(x: end.x-2.5, y: end.y-2.5, width: 5, height: 5)), with: .color(color))
            }
            plot(\.published_1s, color: blue, filled: false)
            plot(\.presented_1s, color: mint, filled: true)
        }
        .frame(height: 45)
        .accessibilityHidden(true)
    }

    private func metric(_ title: LocalizedStringKey, value: String) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(title).foregroundStyle(.secondary)
            Text(verbatim: value).fontWeight(.medium)
        }
        .accessibilityElement(children: .combine)
    }

    private func memory(_ title: LocalizedStringKey, bytes: UInt64?) -> some View {
        metric(title, value: bytes.map { String(format: "%.1f MiB", Double($0) / 1048576) } ?? "—")
    }

    @ViewBuilder
    private func gpuRow(_ title: LocalizedStringKey, samples: UInt32?, high: UInt32?, peak: UInt32?) -> some View {
        if let samples, let high, let peak {
            GridRow {
                Text(title)
                Spacer(minLength: 0)
                Text(verbatim: samples == 0 ? "—" : "\(high) µs")
                Text(verbatim: samples == 0 ? "—" : "\(peak) µs")
            }
        }
    }

    @ViewBuilder
    private func failureRow(_ title: LocalizedStringKey, count: UInt64?) -> some View {
        if let count, count > 0 {
            HStack {
                Text(title)
                Spacer()
                Text(verbatim: "\(count)")
            }
            .foregroundStyle(.orange)
        }
    }

    var body: some View {
        if let point = points.last {
            let s = point.sample
            let p95 = s.p95_ms < 0 ? ">100" : s.p95_ms == 0 ? "—" : String(format: "%.1f", s.p95_ms)
            let peak = s.p95_ms == 0 ? "—" : String(format: "%.1f", s.longest_ms)
            VStack(alignment: .leading, spacing: 7) {
                HStack {
                    Label("桌面效能", systemImage: "waveform.path.ecg").fontWeight(.semibold)
                    Text(verbatim: "30 s").font(.caption2).foregroundStyle(.secondary)
                    Spacer()
                    Text(verbatim: "\(s.width) × \(s.height)").foregroundStyle(.secondary)
                }
                HStack {
                    rate("上屏", s.presented_1s, mint)
                    Spacer()
                    rate("發布", s.published_1s, blue)
                }
                chart(now: point.time)
                Grid(alignment: .trailing, horizontalSpacing: 6, verticalSpacing: 3) {
                    GridRow {
                        Text("近 1 秒").gridColumnAlignment(.leading)
                        Spacer(minLength: 0)
                        Text(verbatim: "P95").frame(minWidth: 63, alignment: .trailing)
                        Text(verbatim: "MAX").frame(minWidth: 63, alignment: .trailing)
                    }
                    .foregroundStyle(.secondary)
                    GridRow {
                        Text("上屏間隔")
                        Spacer(minLength: 0)
                        Text(verbatim: p95 == "—" ? p95 : "\(p95) ms")
                        Text(verbatim: peak == "—" ? peak : "\(peak) ms")
                    }
                    gpuRow("桌面 GPU", samples: s.gpu_samples_1s, high: s.gpu_p95_us, peak: s.gpu_max_us)
                    gpuRow("WebView GPU", samples: s.webview_gpu_samples_1s, high: s.webview_gpu_p95_us, peak: s.webview_gpu_max_us)
                }
                failureRow("桌面 GPU 累計失敗", count: s.gpu_failures)
                failureRow("WebView GPU 累計失敗", count: s.webview_gpu_failures)
                Rectangle().fill(.white.opacity(0.14)).frame(height: 1)
                Grid(alignment: .leading, verticalSpacing: 7) {
                    GridRow {
                        memory("App 記憶體", bytes: s.app_footprint_bytes)
                        Spacer()
                        memory("Metal 配置", bytes: UInt64(s.metal_allocated_bytes))
                    }
                    if let width = s.drawable_width, let height = s.drawable_height, let trims = s.drawable_trims {
                        GridRow {
                            metric("Metal 輸出", value: "\(width) × \(height)")
                            Spacer()
                            metric("閒置縮減次數", value: String(trims))
                        }
                    }
                    if let gpu = s.metal_snapshots, let cpu = s.cpu_snapshots {
                        GridRow {
                            memory("顯示緩衝區", bytes: s.framebuffer_active_bytes ?? UInt64(s.framebuffer_bytes))
                            Spacer()
                            metric("快照 GPU／CPU", value: "\(gpu) / \(cpu)")
                        }
                    }
                    if let active = s.framebuffer_active_bytes, let trims = s.framebuffer_trims, let expansions = s.framebuffer_expansions {
                        GridRow {
                            memory("省下的畫格容量", bytes: UInt64(s.framebuffer_bytes) - min(UInt64(s.framebuffer_bytes), active))
                            Spacer()
                            metric("擴充／回收次數", value: "\(expansions) / \(trims)")
                        }
                    }
                    if let regions = s.direct_panel_regions, let bytes = s.direct_panel_bytes {
                        GridRow {
                            memory("面板累計直寫量", bytes: bytes)
                            Spacer()
                            metric("直寫區域數", value: regions.formatted())
                        }
                    }
                    if let count = s.direct_panel_batches, count > 0, let bytes = s.direct_panel_batch_bytes {
                        GridRow {
                            memory("其中批次直寫", bytes: bytes)
                            Spacer()
                            metric("直寫批次數", value: count.formatted())
                        }
                    }
                    if let bytes = s.webview_buffer_bytes, let metal = s.webview_metal_bytes {
                        GridRow {
                            memory("WebView 快照", bytes: UInt64(bytes))
                            Spacer()
                            memory("快照中的 Metal", bytes: UInt64(metal))
                        }
                    }
                    if let packed = s.webview_packed_bytes, let original = s.webview_original_bytes,
                       packed > 0, original >= packed {
                        GridRow {
                            memory("靜止快照", bytes: UInt64(packed))
                            Spacer()
                            memory("較原圖減少", bytes: UInt64(original - packed))
                        }
                    }
                    if let sent = s.webview_payload_bytes, let full = s.webview_full_bytes, full > 0 {
                        GridRow {
                            memory("WebView 已傳送", bytes: sent)
                            Spacer()
                            let saved = Double(full - min(full, sent)) / Double(full)
                            metric("較全幅節省", value: saved.formatted(.percent.precision(.fractionLength(1))))
                        }
                    }
                }
                HStack {
                    Text("累計發布／上屏")
                    Spacer()
                    Text(verbatim: "\(s.published) / \(s.presented)")
                }
                .foregroundStyle(.secondary)
            }
            .font(.caption)
            .monospacedDigit()
            .lineLimit(1)
            .minimumScaleFactor(0.8)
            .foregroundStyle(.white)
            .padding(13)
            .frame(width: 270)
            .background(Color(red: 0.045, green: 0.087, blue: 0.145).opacity(0.95),
                        in: RoundedRectangle(cornerRadius: 14, style: .continuous))
            .overlay(RoundedRectangle(cornerRadius: 14, style: .continuous).strokeBorder(.white.opacity(0.18)))
            .environment(\.colorScheme, .dark)
        }
    }
}

private struct DesktopFrameCounter: View {
    let desktop: LinuxDesktopProcess
    var body: some View {
        let counter = desktop.frameCounter
        if counter.visible && counter.displayVisible {
            ZStack {
                Color.clear.frame(width: 1, height: 1)
                DesktopFramePanel(points: counter.points)
            }
            .padding(12)
            .allowsHitTesting(false)
            .task(id: ObjectIdentifier(desktop)) {
                var previous: ObjectIdentifier?
                while !Task.isCancelled {
                    let current = ObjectIdentifier(desktop.video)
                    let now = ProcessInfo.processInfo.systemUptime
                    if current != previous || now - (counter.points.last?.time ?? now) > 2 {
                        counter.points.removeAll(keepingCapacity: true)
                    }
                    previous = current
                    counter.points.removeAll { now - $0.time > 30 }
                    counter.points.append(DesktopFramePoint(time: now, sample: desktop.frameSample()))
                    do { try await Task.sleep(for: .seconds(1)) } catch { return }
                }
            }
            .onDisappear { counter.points.removeAll() }
        }
    }
}

// Apple 版由主機執行推論。桌面標籤和送出對話須使用相同的路由，金鑰留在主機。
private struct DesktopProviderManager {
    let local: LocalModel?
    let settings: ProviderSettings

    var kind: String {
        if local != nil { return "local" }
        guard let endpoint = try? settings.endpoint() else { return "" }
        return endpoint.host?.lowercased() == "api.openai.com" ? "openai" : "custom"
    }

    var model: String { local?.alias ?? (kind.isEmpty ? "" : settings.model) }
}

struct DesktopWorkspace: View {
    @Bindable var state: DesktopWorkspaceState

    @AppStorage("responsesBaseURL") private var providerURL = "https://api.openai.com/v1"
    @AppStorage("responsesModel") private var providerModel = ""
    @AppStorage("responsesStream") private var providerStream = false
    @AppStorage("localModelID") private var localModelID = ""
    @AppStorage("appLanguage") private var appLanguage: AppLanguage = .automatic
    @AppStorage("appPalette") private var appPalette: AppPalette = .bright
    @AppStorage(GuestAgentTools.workspacePermission) private var agentBackgroundDesktop = false
    @AppStorage(AppleDisplayTools.permissionKey) private var agentDisplayControl = false
    @AppStorage(AppleDisplayTools.policyKey) private var refreshPolicy: DesktopRefreshPolicy = .automatic
    @AppStorage(AppleDisplayTools.antialiasKey) private var antialiasScaling = false
    private var desktopScaling: DesktopScaling {
        .preference(pixel: pixelScaling, antialias: antialiasScaling)
    }
    @AppStorage(AppleDisplayTools.pixelKey) private var pixelScaling = false
    @AppStorage("appResolution") private var appResolution: AppResolution = .automatic
    @State private var localModels = LocalModels()
    @State private var apiKey = ""
    @State private var showReviews = false
    @State private var showTurns = false
    @State private var showSettings = false
    @State private var audio = DesktopAudio()
    @State private var replyTask: Task<Void, Never>?
    @State private var voiceRequest: UUID?
    @State private var voiceTask: Task<Void, Never>?
    @State private var voiceModelProgress: Progress?
    @State private var voiceStatus = ""
    @State private var voicePreview = ""
    @State private var voiceLanguage = "zh-TW"
    private enum HomeMode: String {
        case conversation = "simple", agent = "advanced", desktop

        static func restore(from environment: DesktopWorkspaceState.Environment?) -> Self {
            guard let environment,
                  let saved = try? String(contentsOf: file(in: environment), encoding: .utf8),
                  let mode = Self(rawValue: saved),
                  mode != .desktop || environment.manifest?.supportsLinuxDesktop == true
            else { return .agent }
            return mode
        }

        func save(in environment: DesktopWorkspaceState.Environment) throws {
            try rawValue.write(to: Self.file(in: environment), atomically: true, encoding: .utf8)
        }

        private static func file(in environment: DesktopWorkspaceState.Environment) -> URL {
            environment.installation.directory.appending(path: "desktop-mode")
        }
    }
    @State private var homeMode = HomeMode.agent
    @State private var homeExpiry: ContinuousClock.Instant?
    @State private var pendingVoicePrompt: (text: String, onHome: Bool)?
    @State private var speaking = false
    @State private var pendingDeletion: DesktopWorkspaceState.Environment?
    @State private var importingApp = false
    @State private var managingVolumes = false
    @State private var screenshot: DesktopScreenshot?
    @State private var guestShare: GuestClipboardRequest?
    @State private var clipboardShare: DesktopClipboardShare?
    @State private var sharingFiles = false
    @State private var shareImage: DesktopShareImage?
    @State private var capturingScreenshot = false
    @State private var exportingScreenshot = false
    @State private var screenshotName = ""
    @Environment(\.displayScale) private var displayScale
    @Environment(\.scenePhase) private var scenePhase
    @State private var displayPoints = CGSize.zero
    #if os(macOS)
    @Environment(\.openWindow) private var openWindow
    @State private var toolbarHeight: CGFloat = 0
    @State private var selectingISO = false
    @State private var desktopWindowNumber: Int?
    @State private var desktopFullscreen = false
    #endif
    #if os(iOS)
    @State private var nativePixelScale: CGFloat?
    @State private var guestFrameReady = false
    @State private var showDesktopKeyboard = false
    @State private var showDesktopControls = false
    @State private var desktopText = ""
    @FocusState private var desktopKeyboardFocused: Bool
    #endif

    #if DEBUG && os(macOS)
    var smoke: NativeDesktopSmoke?
    #endif

    private var connection: ProviderSettings {
        ProviderSettings(baseURL: providerURL, model: providerModel, apiKey: apiKey, stream: providerStream)
    }
    private var localModel: LocalModel? {
        localModels.catalog.first { $0.id == localModelID && localModels.installed.contains($0.id) }
    }
    private var neuralModelForDesktop: LocalModel? {
        guard state.started, scenePhase == .active, let model = localModel, model.usesNeuralEngine else { return nil }
        return model
    }

    private var displayMode: DesktopDisplayMode {
        if let fixed = appResolution.fixedMode { return fixed }
        #if os(iOS)
        return DesktopDisplayMode(points: displayPoints, scale: nativePixelScale ?? displayScale)
        #else
        var area = displayPoints
        if !desktopFullscreen { area.height -= toolbarHeight }
        return DesktopDisplayMode(points: area, scale: displayScale)
        #endif

    }

    private func handleLauncher(_ action: WorkspaceWebView.Action) {
        switch action {
        case .install:
            guard state.loaded, !state.busy else { return }
            #if os(macOS)
            selectingISO = true
            #else
            Task { await state.install() }
            #endif
        case .start(let id):
            if let environment = state.environments.first(where: { $0.id == id }) {
                Task {
                    await state.start(environment, displayMode: displayMode, tracksWindow: appResolution == .automatic)
                }
            }
        case .delete(let id):
            guard !state.busy else { return }
            pendingDeletion = state.environments.first(where: { $0.id == id })
        case .language(let selection): appLanguage = selection
        case .palette(let selection): appPalette = selection
        case .resolution(let selection): appResolution = selection
        }
    }

    var body: some View {
        VStack(spacing: 0) {
            if state.started {
                #if os(macOS)
                if !desktopFullscreen {
                    desktopToolbar.background(appPalette.surface)
                }
                DesktopCanvasSurface(linuxDesktop: state.linuxDesktop, scaling: desktopScaling, refreshPolicy: refreshPolicy, onTick: update, onAttach: attached)
                    .overlay { if !state.ready { BootSplashView() } }
                    .overlay(alignment: .topTrailing) {
                        if let desktop = state.linuxDesktop { DesktopFrameCounter(desktop: desktop) }
                    }
                    .overlay(alignment: .top) { conversationBanner }
                #else
                if let desktop = state.linuxDesktop {
                    if showDesktopControls { desktopToolbar }
                    iPadDesktopCanvasSurface(desktop: desktop, consoleOutput: state.consoleOutput,
                                             scaling: desktopScaling, refreshPolicy: refreshPolicy, fillsScreen: !showDesktopControls && desktop.tracksWindow, onTick: update,
                                             onGrab: showDesktopControls ? nil : { showDesktopControls = true },
                                             onFirstFrame: {
                                                 if state.linuxDesktop === desktop { guestFrameReady = true }
                                             })
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                        .background(.black)
                        .overlay {
                            if !state.ready {
                                BootSplashView(pixelScale: nativePixelScale,
                                               playback: guestFrameReady ? .guest : .waitingForGuest)
                            }
                        }
                        .overlay(alignment: .top) { conversationBanner }
                        .overlay(alignment: .topTrailing) { DesktopFrameCounter(desktop: desktop) }
                        .ignoresSafeArea(edges: showDesktopControls ? [] : .all)
                }
                #endif
                if let conversation = state.conversation, conversation.showToolReview,
                   let attempt = conversation.reviewAttempt {
                    DesktopToolReview(attempt: attempt) { conversation.showToolReview = false }
                        .background(appPalette.surface)
                }
                if let notice = state.notice {
                    Label(LocalizedStringKey(notice), systemImage: "exclamationmark.circle")
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(10)
                }
            } else {
                WorkspaceWebView(page: .init(state: state, language: appLanguage, palette: appPalette,
                                             resolution: appResolution),
                                 onAction: handleLauncher)
            }
        }
        .sheet(isPresented: $showReviews) {
            if let conversation = state.conversation { DesktopReviewHistory(conversation: conversation) }
        }
        .sheet(isPresented: $showTurns) {
            if let conversation = state.conversation {
                DesktopTurnHistory(conversation: conversation).id(ObjectIdentifier(conversation))
            }
        }
        .sheet(isPresented: $managingVolumes) {
            if let desktop = state.linuxDesktop { DesktopVolumePicker(desktop: desktop) }
        }
        #if os(macOS)
        .onReceive(NSWorkspace.shared.notificationCenter.publisher(for: NSWorkspace.didMountNotification)) { note in
            guard state.ready, let desktop = state.linuxDesktop,
                  let root = note.userInfo?[NSWorkspace.volumeURLUserInfoKey] as? URL else { return }
            desktop.volumes.reconnect(to: desktop, mountedAt: root)
        }
        .onReceive(NSWorkspace.shared.notificationCenter.publisher(for: NSWorkspace.didUnmountNotification)) { note in
            guard let desktop = state.linuxDesktop,
                  let root = note.userInfo?[NSWorkspace.volumeURLUserInfoKey] as? URL else { return }
            for grant in desktop.volumes.grants where grant.url.standardizedFileURL.pathComponents.starts(with: root.standardizedFileURL.pathComponents) {
                desktop.volumes.detach(grant, from: desktop)
            }
            desktop.volumes.refresh()
        }
        #endif
        .sheet(item: $clipboardShare) { item in
            DesktopClipboardPreview(content: item.content)
        }
        .sheet(isPresented: $sharingFiles) {
            DesktopShareFiles(directory: state.current?.installation.guestRoot.appending(path: "home/agenticos"))
        }
        .sheet(item: $shareImage) { image in
            DesktopSharePreview(image: image)
        }
        .fileExporter(isPresented: $exportingScreenshot, document: screenshot, contentType: .png,
                      defaultFilename: screenshotName) { result in
            if case .failure(let error) = result, (error as NSError).code != NSUserCancelledError {
                state.notice = error.localizedDescription
            }
        }
        .onChange(of: exportingScreenshot) { _, presented in
            if !presented { screenshot = nil }
        }
        .fileImporter(isPresented: $importingApp, allowedContentTypes: [UTType(filenameExtension: "aosapp") ?? .data]) { result in
            switch result {
            case .success(let url):
                let access = url.startAccessingSecurityScopedResource()
                defer { if access { url.stopAccessingSecurityScopedResource() } }
                do {
                    postAppLibrary(0x0f, try LinuxDesktopProcess.readPackage(url))
                } catch {
                    state.post(UInt8(ascii: "S"), "app_error")
                }
            case .failure:
                state.post(UInt8(ascii: "S"), "app_error")
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(appPalette.surface.ignoresSafeArea())
        .background {
            #if os(iOS)
            iPadDesktopGeometry { size, scale in
                displayPoints = size
                nativePixelScale = scale
            }
            .ignoresSafeArea()
            .accessibilityHidden(true)
            #else
            GeometryReader { geometry in
                Color.clear
                    .onAppear { displayPoints = geometry.size }
                    .onChange(of: geometry.size) { _, size in displayPoints = size }
            }
            .accessibilityHidden(true)
            #endif
        }
        #if os(macOS)
        .onReceive(NotificationCenter.default.publisher(for: NSWindow.didEnterFullScreenNotification)) { notification in
            if let number = desktopWindowNumber, (notification.object as? NSWindow)?.windowNumber == number {
                desktopFullscreen = true
            }
        }
        .onReceive(NotificationCenter.default.publisher(for: NSWindow.didExitFullScreenNotification)) { notification in
            if let number = desktopWindowNumber, (notification.object as? NSWindow)?.windowNumber == number {
                desktopFullscreen = false
            }
        }
        .fileImporter(isPresented: $selectingISO, allowedContentTypes: [UTType(filenameExtension: "iso") ?? .diskImage]) { result in
            switch result {
            case .success(let url): Task { await state.install(iso: url) }
            case .failure(let error): state.notice = error.localizedDescription
            }
        }
        .background(alignment: .top) {
            desktopToolbar.hidden()
                .background {
                    GeometryReader { geometry in
                        Color.clear
                            .onAppear { toolbarHeight = geometry.size.height }
                            .onChange(of: geometry.size.height) { _, height in toolbarHeight = height }
                    }
                }
                .accessibilityHidden(true)
                .allowsHitTesting(false)
        }
        #endif
        .alert("刪除系統環境？", isPresented: Binding(
            get: { pendingDeletion != nil },
            set: { if !$0 { pendingDeletion = nil } }
        ), presenting: pendingDeletion) { environment in
            Button("取消", role: .cancel) {}
                .keyboardShortcut(.defaultAction)
            #if os(macOS)
            Button("移到垃圾桶", role: .destructive) { state.remove(environment.id) }
            #else
            Button("刪除", role: .destructive) { state.remove(environment.id) }
            #endif
        } message: { environment in
            #if os(macOS)
            Text("「\(environment.name)」的安裝、資料卷和對話紀錄將一併移到垃圾桶。")
            #else
            Text("「\(environment.name)」的安裝、資料卷和對話紀錄將一併刪除。")
            #endif
        }
        .onChange(of: localModel?.id) { _, _ in
            if state.ready { publishModel() }
        }
        .sheet(isPresented: $showSettings, onDismiss: {
            guard let pending = pendingVoicePrompt else { return }
            pendingVoicePrompt = nil
            if state.started, localModel != nil || (try? connection.endpoint()) != nil {
                answer(pending.text, onHome: pending.onHome)
            }
        }) {
            ProviderSettingsView(connection: connection, local: LocalModelSettings(
                models: localModels, selected: $localModelID,
                selectedModel: {
                    publishModel()
                    showSettings = false
                }
            )) { settings in
                localModelID = ""
                providerURL = settings.baseURL
                providerModel = settings.model
                providerStream = settings.stream
                apiKey = settings.apiKey
                publishModel()
                showSettings = false
            }
        }
        .task(id: neuralModelForDesktop.map { localModels.file(for: $0) }) {
            if let model = neuralModelForDesktop {
                try? await LocalInference.shared.prepareNeuralModel(model, directory: localModels.file(for: model))
            }
        }
        #if os(iOS)
        .statusBarHidden(state.started && !showDesktopControls)
        .persistentSystemOverlays(state.started && !showDesktopControls ? .hidden : .automatic)
        #if DEBUG
        .onChange(of: state.ready) { _, ready in
            if ready && ProcessInfo.processInfo.environment["AGENTICOS_UI_TEST_DESKTOP_CONTROLS"] == "1" {
                showDesktopControls = true
            }
        }
        #endif
        .onChange(of: state.started) { _, started in
            showDesktopControls = false
            if !started {
                guestFrameReady = false
                showDesktopKeyboard = false
                showSettings = false
                desktopText = ""
            }
        }
        .sheet(isPresented: $showDesktopKeyboard) {
            NavigationStack {
                Form {
                    TextField("輸入桌面文字", text: $desktopText)
                        .autocorrectionDisabled()
                        .textInputAutocapitalization(.never)
                        .focused($desktopKeyboardFocused)
                        .accessibilityIdentifier("desktop-keyboard-text")
                        .onAppear { desktopKeyboardFocused = true }
                        .onSubmit { sendDesktopText(enter: true) }
                    Button("輸入到桌面") { sendDesktopText(enter: false) }
                        .disabled(desktopText.isEmpty)
                        .accessibilityIdentifier("desktop-insert-text")
                    Button("輸入並按 Enter") { sendDesktopText(enter: true) }
                }
                .navigationTitle("桌面鍵盤")
                .toolbar { ToolbarItem(placement: .cancellationAction) { Button("取消") { showDesktopKeyboard = false } } }
            }
            .presentationDetents([.medium])
        }
        #endif
        .task {
            await state.reloadEnvironments()
            #if DEBUG && os(macOS)
            // 使用一般持久環境，不建立測試輸入管道，也不擷取登入畫面。
            if smoke == nil, ProcessInfo.processInfo.environment["AGENTICOS_WAYDROID_HOME"] != nil,
               (CommandLine.arguments.contains("--google-account") || CommandLine.arguments.contains("--waydroid-desktop")) {
                let account = CommandLine.arguments.contains("--google-account")
                if account, state.environments.isEmpty { await state.install() }
                guard state.environments.count == 1, let environment = state.environments.first,
                      environment.canStart else { return }
                let marker = environment.installation.guestRoot.appending(path: "etc/agenticos/wifi-onboarded")
                if account, !FileManager.default.fileExists(atPath: marker.path) { try? Data().write(to: marker) }
                // Full HD 只套用於指定的 Waydroid 環境，保留一般桌面的顯示偏好。
                let fullHD = ProcessInfo.processInfo.environment["AGENTICOS_WAYDROID_FHD"] == "1"
                let mode = fullHD ? (AppResolution.fullHD.fixedMode ?? displayMode) : displayMode
                await state.start(environment, displayMode: mode, tracksWindow: !fullHD && appResolution == .automatic)
                for _ in 0..<450 {
                    if state.ready { break }
                    try? await Task.sleep(for: .milliseconds(100))
                }
                guard state.ready, !Task.isCancelled else { return }
                NSApp.activate(ignoringOtherApps: true)
                state.post(64, "desktop")
                if account { state.post(64, "account-google") }
            }
            #endif
            #if DEBUG && os(iOS)
            // 實機測試可指定已安裝的環境，沿用啟動器的完整性檢查與顯示設定。
            let arguments = ProcessInfo.processInfo.arguments
            if let flag = arguments.firstIndex(of: "--start-environment"),
               arguments.indices.contains(flag + 1),
               let id = UUID(uuidString: arguments[flag + 1]),
               let environment = state.environments.first(where: { $0.id == id && $0.canStart }) {
                await state.start(environment, displayMode: displayMode, tracksWindow: appResolution == .automatic)
            }
            #endif
        }
        .onChange(of: state.started) { _, started in
            if !started {
                managingVolumes = false
                showReviews = false
                showTurns = false
                replyTask?.cancel()
                homeExpiry = nil
                pendingVoicePrompt = nil
                homeMode = .agent
                stopAudio()
            }
        }
        .onChange(of: scenePhase) { _, phase in
            #if os(iOS)
            if phase == .active, state.ready, let desktop = state.linuxDesktop { desktop.volumes.reconnect(to: desktop) }
            #endif
            if phase == .background {
                stopAudio()
                Task { await LocalInference.shared.releaseContext() }
            }
        }
        #if os(iOS)
        .onReceive(NotificationCenter.default.publisher(for: UIApplication.didReceiveMemoryWarningNotification)) { _ in
            Task { await LocalInference.shared.reclaimWhenIdle() }
        }
        #endif
        #if DEBUG && os(macOS)
        .task(id: displayPoints) {
            guard let smoke, displayPoints.width > 0, displayPoints.height > 0 else { return }
            try? await Task.sleep(for: .milliseconds(150))
            guard !Task.isCancelled else { return }
            await state.reloadEnvironments()
            await smoke.prepare(state: state, displayMode: displayMode, tracksWindow: appResolution == .automatic)
        }
        #endif
        .environment(\.locale, appLanguage.locale)
        .preferredColorScheme(appPalette.scheme)
    }

    @ViewBuilder
    private var conversationBanner: some View {
        if let retry = state.conversation?.usage.retry {
            ModelRetryLabel(retry: retry)
                .padding(.horizontal, 14).padding(.vertical, 8)
                .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 10))
                .padding(.top, 8).allowsHitTesting(false)
        } else if voiceRequest != nil {
            VStack(alignment: .leading, spacing: 8) {
                HStack {
                    Text(LocalizedStringKey(voiceStatus)).font(.subheadline.weight(.semibold))
                    Spacer()
                    Button("取消", role: .cancel, action: cancelVoice)
                }
                if let voiceModelProgress {
                    ProgressView(voiceModelProgress)
                        .accessibilityLabel("下載語音辨識模型")
                }
                if !voicePreview.isEmpty {
                    Text(voicePreview)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .lineLimit(3)
                        .accessibilityIdentifier("desktop-voice-transcript")
                }
            }
            .padding(14)
            .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 10))
            .frame(maxWidth: 430)
            .padding()
            .accessibilityElement(children: .contain)
        }
    }

    private var desktopToolbar: some View {
        HStack {
            Text(state.current?.installation.name ?? "AgenticOS").font(.headline)
            if let manifest = state.current?.manifest {
                Text(manifest.displayDescription(locale: appLanguage.locale)).font(.caption).foregroundStyle(.secondary)
            }
            Spacer()
            #if os(macOS)
            Button("本機工具", systemImage: "wrench.and.screwdriver") {
                openWindow(id: LocalToolsWindow.windowID)
            }
            .labelStyle(.iconOnly)
            .help("本機工具")
            .accessibilityIdentifier("desktop-local-tools")
            #elseif os(iOS)
            Button("主控台", systemImage: "terminal") { sendKey(67) }
                .disabled(!state.ready)
                .accessibilityIdentifier("desktop-console")
            Button("鍵盤", systemImage: "keyboard") { showDesktopKeyboard = true }
                .disabled(!state.ready)
                .accessibilityIdentifier("desktop-keyboard")
            #endif
            if state.linuxDesktop != nil {
                Menu {
                    Picker("桌面更新率", selection: $refreshPolicy) {
                        Text("自動").tag(DesktopRefreshPolicy.automatic)
                        Text("跟隨螢幕").tag(DesktopRefreshPolicy.display)
                        Text("最高 60 FPS").tag(DesktopRefreshPolicy.limit60)
                        Text("最高 30 FPS").tag(DesktopRefreshPolicy.limit30)
                    }
                    .pickerStyle(.inline)
                    Divider()
                    if let desktop = state.linuxDesktop {
                        Toggle("顯示效能浮窗", isOn: Binding(get: { desktop.frameCounter.visible },
                                                        set: { desktop.frameCounter.visible = $0 }))
                            .accessibilityIdentifier("desktop-frame-counter")
                        Button("複製效能報告", systemImage: "doc.on.doc") {
                            let report = AppleDisplayTools(defaults: .standard).invoke(
                                AppleDisplayTools.read, arguments: [:], writable: false,
                                frameStatistics: { desktop.frameSample().fields })
                            let text = AppleDisplayTools.encode(report)
                            #if os(macOS)
                            NSPasteboard.general.clearContents()
                            NSPasteboard.general.setString(text, forType: .string)
                            #else
                            UIPasteboard.general.string = text
                            #endif
                        }
                        .disabled(!state.ready)
                        .accessibilityIdentifier("desktop-copy-frame-report")
                        Divider()
                    }
                    Toggle("允許對話 Agent 調整顯示", isOn: $agentDisplayControl)
                    Toggle("允許對話 Agent 查詢桌面與背景啟動程式", isOn: $agentBackgroundDesktop)
                } label: {
                    Label("桌面更新率", systemImage: "speedometer")
                }
                .labelStyle(.iconOnly)
                .help("桌面更新率")
                .accessibilityIdentifier("desktop-refresh-policy")
                Menu {
                    Picker("桌面縮放", selection: Binding(get: { desktopScaling }, set: { mode in
                        antialiasScaling = mode == .antialias
                        pixelScaling = mode == .pixel
                    })) {
                        Text("平滑縮放").tag(DesktopScaling.smooth)
                        Text("像素縮放").tag(DesktopScaling.pixel)
                        Text("縮小抗鋸齒").tag(DesktopScaling.antialias)
                    }
                    .pickerStyle(.inline)
                } label: {
                    Label("桌面縮放", systemImage: "square.grid.3x3")
                }
                .labelStyle(.iconOnly)
                .help("桌面縮放")
                .accessibilityIdentifier("desktop-pixel-scaling")
                Button("外接磁碟", systemImage: "externaldrive") { managingVolumes = true }
                    .labelStyle(.iconOnly)
                    .help("外接磁碟")
                    .accessibilityIdentifier("desktop-external-volumes")
            }
            Button("螢幕截圖", systemImage: "camera") { captureScreenshot() }
                .labelStyle(.iconOnly)
                .help("螢幕截圖")
                .disabled(!state.ready || capturingScreenshot || exportingScreenshot)
                .accessibilityIdentifier("desktop-screenshot")
            Menu {
                Button("分享螢幕截圖", systemImage: "camera") { captureScreenshot(share: true) }
                    .accessibilityIdentifier("desktop-share-screenshot")
                Button("分享檔案", systemImage: "doc") { sharingFiles = true }
                    .accessibilityIdentifier("desktop-share-files")
                if state.linuxDesktop != nil {
                    Button("分享桌面剪貼簿", systemImage: "desktopcomputer") {
                        let request = GuestClipboardRequest()
                        if state.post(UInt8(HOST_SHARE_FRAME), request.ticket) {
                            guestShare = request
                            Task {
                                try? await Task.sleep(for: .seconds(5))
                                if guestShare === request {
                                    guestShare = nil
                                    state.notice = "桌面未回應，請確認已解鎖並更新桌面。"
                                }
                            }
                        }
                    }
                    .accessibilityIdentifier("desktop-share-guest-clipboard")
                }
                Button("分享系統剪貼簿", systemImage: "doc.on.clipboard") {
                    do {
                        guard let content = try DesktopClipboardShare.read(.general) else {
                            state.notice = "剪貼簿沒有可分享的內容。"
                            return
                        }
                        clipboardShare = DesktopClipboardShare(content: content)
                    } catch { state.notice = error.localizedDescription }
                }
                .accessibilityIdentifier("desktop-share-clipboard")
            } label: {
                Label("分享", systemImage: "square.and.arrow.up").labelStyle(.iconOnly)
            }
            .help("分享")
            .disabled(!state.ready || capturingScreenshot || exportingScreenshot)
            .disabled(guestShare != nil)
            .accessibilityIdentifier("desktop-share")
            if let replyTask {
                Button("停止回覆", systemImage: "stop.fill") { replyTask.cancel() }
                    .accessibilityIdentifier("desktop-stop-reply")
            } else {
                Button(LocalizedStringKey(voiceRequest == nil ? "語音對話" : "停止錄音"), systemImage: "mic") {
                    toggleVoice(language: voiceLanguage, send: true, onHome: homeMode == .conversation)
                }
                .disabled(!state.ready || homeMode == .desktop || state.conversation?.sending == true ||
                          (voiceRequest != nil && !audio.recording))
                .accessibilityIdentifier("desktop-dictation")
            }
            Button(LocalizedStringKey(speaking ? "停止朗讀" : "朗讀回覆"),
                   systemImage: speaking ? "stop.circle" : "speaker.wave.2") {
                playReply(stop: speaking)
            }
            .disabled(state.conversation?.entries.contains { $0.kind == .assistant } != true || voiceRequest != nil)
            .accessibilityIdentifier("desktop-read-reply")
            Button("逐輪用量", systemImage: "chart.bar.xaxis") { showTurns = true }
                .labelStyle(.iconOnly).help("逐輪用量")
                .disabled(!state.ready || state.conversation?.storageAvailable != true)
                .accessibilityIdentifier("desktop-conversation-turns")
            Button("工具核對紀錄", systemImage: "clock.arrow.circlepath") { showReviews = true }
                .labelStyle(.iconOnly)
                .overlay(alignment: .topTrailing) {
                    if let count = state.conversation?.usage.reviews.pendingCount, count > 0 {
                        Text(verbatim: String(count)).font(.caption2.bold()).monospacedDigit()
                            .foregroundStyle(.white).frame(width: 15, height: 15)
                            .background(Color.accentColor, in: Circle()).offset(x: 5, y: -5)
                            .allowsHitTesting(false).accessibilityHidden(true)
                    }
                }
                .accessibilityValue(Text(verbatim: String(state.conversation?.usage.reviews.pendingCount ?? 0)))
                .help("工具核對紀錄")
                .disabled(!state.ready || state.conversation == nil)
                .accessibilityIdentifier("desktop-tool-reviews")
            Button("模型設定", systemImage: "slider.horizontal.3") { showSettings = true }
                .disabled(!state.ready || state.conversation?.sending == true)
                .accessibilityIdentifier("desktop-model-settings")
            Button("啟動選單", systemImage: "square.grid.2x2") { state.returnToSelection() }
                .disabled(state.returningToSelection || state.conversation?.sending == true)
            Button("全螢幕", systemImage: "arrow.up.left.and.arrow.down.right") { setDesktopFullscreen(true) }
                .accessibilityIdentifier("hide-desktop-controls")
        }
        .padding(.horizontal, 14).padding(.vertical, 8)
    }

    private func captureScreenshot(share: Bool = false) {
        guard let session = state.conversation, !capturingScreenshot else { return }
        let video = state.linuxDesktop?.video
        let timestamp = Date.now.formatted(.iso8601.year().month().day().time(includingFractionalSeconds: true))
        screenshotName = "AgenticOS-" + timestamp.replacingOccurrences(of: ":", with: "-")
        capturingScreenshot = true
        Task {
            defer { capturingScreenshot = false }
            do {
                let document = try await DesktopScreenshot(video: video)
                guard state.conversation === session else { return }
                guard let document else {
                    state.notice = "尚未取得桌面畫面，請再試一次。"
                    return
                }
                if share {
                    shareImage = try DesktopShareImage(document: document, name: screenshotName)
                    return
                }
                screenshot = document
                exportingScreenshot = true
            } catch {
                if state.conversation === session { state.notice = error.localizedDescription }
            }
        }
    }

    private func setDesktopFullscreen(_ fullscreen: Bool) {
        #if os(macOS)
        guard let number = desktopWindowNumber, let window = NSApp.window(withWindowNumber: number),
              window.styleMask.contains(.fullScreen) != fullscreen else { return }
        window.toggleFullScreen(nil)
        #else
        showDesktopControls = !fullscreen
        #endif
    }

    #if os(macOS)
    private func attached(_ canvas: DesktopCanvas) {
        state.mediaWindows.canvas = canvas
        canvas.mediaSurface = state.mediaWindows
        state.mediaWindows.layout()
        Task { @MainActor [weak canvas] in
            guard let window = canvas?.window else { return }
            desktopWindowNumber = window.windowNumber
            desktopFullscreen = window.styleMask.contains(.fullScreen)
        }
        #if DEBUG
        smoke?.run(canvas: canvas, state: state)
        #endif
    }
    #else
    private func sendKey(_ code: Int) {
        state.linuxDesktop?.send(["key", code, 1])
        state.linuxDesktop?.send(["key", code, 0])
    }

    private func sendDesktopText(enter: Bool) {
        if desktopText.isEmpty {
            if enter { sendKey(28) }
        } else if enter {
            if state.linuxDesktop?.send(["text-enter", desktopText]) != true {
                state.notice = "桌面暫時無法接收訊息。"
            }
        } else {
            state.post(86, desktopText)
        }
        desktopText = ""
        showDesktopKeyboard = false
    }
    #endif

    private func update() {
        state.processFrames { type, text in
            switch type {
            case 94: // ^ desktop-ready
                // Apple 的應用程式服務按需啟動。開機先查已安裝項目，讓服務送回
                // Dock 與螢幕保護場景。保留序號超出桌面 UI 的 Int32 範圍，不切換視窗。
                if state.linuxDesktop != nil {
                    postAppLibrary(70, "C\t\(UInt32.max)\t7\t0\t1")
                }
                state.post(72, "1") // H
                state.post(71, voiceLanguage) // G
                homeMode = HomeMode.restore(from: state.current)
                state.post(64, homeMode.rawValue) // @
                publishModel()
                state.synchronizeHistory(force: true)
            case 64: // @
                guard let mode = HomeMode(rawValue: text) else { return }
                if homeMode != mode {
                    stopAudio()
                    homeMode = mode
                    if let environment = state.current {
                        do {
                            try mode.save(in: environment)
                        } catch {
                            state.notice = "無法儲存桌面模式。\(error.localizedDescription)"
                        }
                    }
                }
                state.post(64, mode.rawValue)
            case 59: // 清除對話頁上的問答
                homeExpiry = nil
                pendingVoicePrompt = nil
                audio.stopSpeech()
                state.post(59)
            case 72 where text == "provider-settings":
                showSettings = true
            case 103: // g，使用量視窗只需要統計
                if let conversation = state.conversation, conversation.storageAvailable {
                    state.postFrames(conversation.usage.frames(for: text))
                } else {
                    state.post(103, "0\t0\t0")
                }
            case 81: // Q
                answer(text)
            case 79: // O
                state.synchronizeHistory(force: true)
            case 78: // N
                state.notice = "目前使用單一對話紀錄。"
            case 74: // J
                voiceLanguage = text
            case 63, 86: // ? 或 V
                toggleVoice(language: text, send: type == 63, onHome: type == 63)
            case 7: // HOME_PLAYBACK
                playReply(stop: text == "stop")
            case UInt8(HOST_VOLUME_PICKER_FRAME) where state.linuxDesktop != nil && text == "open":
                managingVolumes = true
            case UInt8(HOST_FULLSCREEN_FRAME) where state.linuxDesktop != nil && text == "exit":
                setDesktopFullscreen(false)
            case UInt8(HOST_OTA_FRAME):
                state.handleOTA(text)
            case UInt8(HOST_SHARE_FRAME) where state.linuxDesktop != nil:
                guard let request = guestShare, let root = state.current?.installation.guestRoot else { return }
                do {
                    if let content = try request.consume(text, root: root) {
                        guestShare = nil
                        clipboardShare = DesktopClipboardShare(content: content)
                    }
                } catch {
                    guestShare = nil
                    state.notice = "桌面剪貼簿為空或內容無法分享。"
                }
            case UInt8(HOST_CLIPBOARD_FRAME) where state.linuxDesktop != nil:
                if text.isEmpty {
                    state.post(UInt8(HOST_CLIPBOARD_FRAME), AppleClipboard.textForGuest())
                } else {
                    AppleClipboard.write(text)
                }
            case 70, 73, 76, 87, 90, 0x0f, 0x11, 0x18, 121:
                if state.linuxDesktop != nil { postAppLibrary(type, text) }
            case 89 where state.linuxDesktop != nil && text.isEmpty:
                importingApp = true
            case 65, 88:
                state.post(80, "0") // P
                state.notice = "這項功能尚未接上 Apple 使用者空間。"
            default:
                break
            }
        }
    }

    private func postAppLibrary(_ type: UInt8, _ text: String) {
        let locale = appLanguage.locale.identifier
        let language = locale == "zh-Hant" ? "zh-TW" : locale
        if state.linuxDesktop?.send(["app-library", Int(type), text, language]) != true {
            state.post(UInt8(ascii: "S"), "app_error")
        }
    }

    private func toggleVoice(language: String, send: Bool, onHome: Bool) {
        if audio.recording {
            audio.finishInput()
            return
        }
        guard language != "stop", voiceRequest == nil, let conversation = state.conversation, !conversation.sending else { return }
        let id = UUID()
        voiceRequest = id
        voiceStatus = "準備錄音"
        voicePreview = ""
        state.notice = nil
        state.post(80, "1")
        voiceTask = Task {
            do {
                let locale = language.isEmpty || language == "system" ? Locale.current.identifier : language
                try await audio.startInput(language: locale, progress: { progress in
                    guard voiceRequest == id else { return }
                    voiceModelProgress = progress
                    voiceStatus = progress == nil ? "準備錄音" : "下載語音辨識模型"
                }, meter: state.makeMicrophoneMeter(), preview: { text in
                    if voiceRequest == id { voicePreview = text }
                }, captureEnded: {
                    guard voiceRequest == id else { return }
                    voiceStatus = "正在完成語音辨識"
                    state.post(83, "decoding")
                    state.post(80, "1")
                }) { result in
                    guard voiceRequest == id, state.conversation === conversation else { return }
                    voiceRequest = nil
                    voiceTask = nil
                    state.post(80, "0")
                    switch result {
                    case .success(let transcript):
                        state.post(83, "ready")
                        if send {
                            if localModel == nil, (try? connection.endpoint()) == nil {
                                pendingVoicePrompt = (transcript, onHome)
                            }
                            answer(transcript, onHome: onHome)
                        } else {
                            state.post(86, transcript)
                        }
                    case .failure(let error):
                        voiceFailed(error)
                    }
                }
                guard voiceRequest == id, state.conversation === conversation else { return }
                voiceTask = nil
                voiceStatus = send ? "錄音中，停頓 3 秒後送出" : "錄音中，停頓 3 秒後填入文字"
                state.post(83, "recording")
                state.post(80, "R")
            } catch {
                guard voiceRequest == id, state.conversation === conversation else { return }
                voiceRequest = nil
                voiceTask = nil
                state.post(80, "0")
                voiceFailed(error)
            }
        }
    }

    private func voiceFailed(_ error: Error) {
        state.post(83, (error as? DesktopAudio.InputError) == .noSpeech ? "no_speech" : "voice_error")
        state.notice = error.localizedDescription
    }

    private func playReply(stop: Bool) {
        if stop || audio.speaking {
            audio.stopSpeech()
            return
        }
        guard voiceRequest == nil, let text = state.conversation?.entries.last(where: { $0.kind == .assistant })?.text,
              !text.isEmpty else { return }
        let detected = NLLanguageRecognizer.dominantLanguage(for: text)?.rawValue
        let language = ["zh-Hant": "zh-TW", "zh-Hans": "zh-CN"][detected ?? ""] ?? detected ?? Locale.current.identifier
        do {
            try audio.speak(text, locale: language) {
                speaking = false
                state.post(7, "idle")
            }
            speaking = true
            state.post(7, "playing")
        } catch {
            state.notice = error.localizedDescription
        }
    }

    private func cancelVoice() {
        if voiceRequest != nil, state.started {
            state.post(80, "0")
            state.post(83, "ready")
        }
        voiceRequest = nil
        voiceTask?.cancel()
        voiceTask = nil
        voiceModelProgress = nil
        audio.cancelInput()
    }

    private func stopAudio() {
        cancelVoice()
        audio.stopSpeech()
    }

    private var providerManager: DesktopProviderManager {
        DesktopProviderManager(local: localModel, settings: connection)
    }

    private func publishModel() {
        let route = providerManager
        let model = route.model
        state.postFrames([(42, "desktop-provider-host"), (66, model), (109, model),
                          (42, "desktop-provider\t" + route.kind)])
    }

    private func answer(_ text: String, onHome: Bool = false) {
        let route = providerManager
        let settings = route.settings
        let prompt = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard let conversation = state.conversation, let environment = state.current,
              replyTask == nil, !conversation.sending, !prompt.isEmpty else { return }
        let local = route.local
        let guest = state.linuxDesktop?.agentTools
        let now = ContinuousClock.now
        var opening: [DesktopWorkspaceState.Frame] = []
        if onHome {
            let expiry = homeExpiry.flatMap { $0 > now ? $0 : nil } ?? now.advanced(by: .seconds(30 * 60))
            homeExpiry = expiry
            let remaining = now.duration(to: expiry).components
            let milliseconds = remaining.seconds * 1000 + remaining.attoseconds / 1_000_000_000_000_000
            opening.append((59, String(milliseconds)))
            opening += DesktopWorkspaceState.textFrames(first: 40, prompt)
        }
        let expiry = homeExpiry
        guard !route.kind.isEmpty else {
            opening.append((80, "0"))
            if !onHome { opening += DesktopWorkspaceState.textFrames(first: 86, prompt) }
            state.postFrames(opening)
            state.notice = pendingVoicePrompt == nil ? "請選擇本地或遠端 AI 模型。" : "選好 AI 模型後會送出這段語音文字。"
            showSettings = true
            return
        }
        state.notice = nil
        opening.append((80, "1"))
        if onHome { opening.append((83, "working")) }
        state.postFrames(opening)
        replyTask = Task {
            defer { replyTask = nil }
            var homePreview: String?
            let success: Bool
            let preview: @MainActor @Sendable (String) -> Void = { reply in
                guard state.conversation === conversation else { return }
                if onHome {
                    guard let expiry, homeExpiry == expiry, ContinuousClock.now < expiry else { return }
                    if state.postFrames(DesktopWorkspaceState.homeReplyFrames(reply, after: homePreview)) {
                        homePreview = reply
                    }
                } else {
                    state.previewHistory(prompt: prompt, reply: reply)
                }
            }
            if let local {
                success = await conversation.send(prompt, model: local, file: localModels.file(for: local), onPreview: preview)
            } else {
                success = await conversation.send(prompt, settings: settings, onPreview: preview,
                                                  linuxTool: environment.installation.linuxTool, guest: guest,
                                                  onActivity: { activity in
                    guard state.conversation === conversation else { return }
                    state.showToolActivity(activity)
                })
            }
            guard state.conversation === conversation else { return }
            let homeVisible = onHome && expiry.map { homeExpiry == $0 && ContinuousClock.now < $0 } == true
            var closing: [DesktopWorkspaceState.Frame] = []
            var speak = false
            if success {
                closing.append((75, "")) // K
                if homeVisible,
                   let reply = conversation.entries.last(where: { $0.kind == .assistant }) {
                    closing += DesktopWorkspaceState.homeReplyFrames(reply.text, after: homePreview)
                    speak = homeMode == .conversation
                }
            } else {
                if !Task.isCancelled { state.notice = conversation.error ?? "這次對話未能送出，請重試。" }
                if homeVisible, let homePreview, !homePreview.isEmpty {
                    closing += DesktopWorkspaceState.homeReplyFrames("", after: homePreview)
                }
            }
            if !onHome {
                state.postFrames(closing)
                state.finishHistoryReply(saved: success)
                closing.removeAll()
            }
            if onHome { closing.append((83, success || Task.isCancelled ? "ready" : "voice_error")) }
            closing.append((80, "0"))
            state.postFrames(closing)
            if speak { playReply(stop: false) }
            if success, onHome { state.synchronizeHistory() }
        }
    }
}
#endif
