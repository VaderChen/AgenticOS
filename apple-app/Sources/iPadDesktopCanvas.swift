#if os(macOS) || (os(iOS) && !targetEnvironment(simulator))
import Foundation
import QuartzCore
import Metal
#if os(iOS)
import SwiftUI
import UIKit
#endif

// 輸入座標與 Metal 圖層共用同一個等比例桌面範圍。
func desktopPanelRect(source: CGSize, in bounds: CGRect, fillsScreen: Bool) -> CGRect {
    guard source.width > 0, source.height > 0, !bounds.isEmpty else { return .zero }
    let horizontal = bounds.width / source.width
    let vertical = bounds.height / source.height
    let scale = fillsScreen ? max(horizontal, vertical) : min(horizontal, vertical)
    let size = CGSize(width: source.width * scale, height: source.height * scale)
    return CGRect(x: bounds.midX - size.width / 2, y: bounds.midY - size.height / 2,
                  width: size.width, height: size.height)
}

// 只合併即時更新。FIFO 使用 Metal 的呈現時間，不在 CPU 再等待一次。
struct DesktopFramePacing {
    var interval: Double = 0
    private var lastSubmission: Double?

    mutating func submitted(at time: Double, fifo: Bool) {
        lastSubmission = fifo ? nil : time
    }

    func delay(at time: Double) -> Double {
        guard interval > 0, let lastSubmission else { return 0 }
        return max(0, lastSubmission + interval - time)
    }
}

// 固定更新率直接沿用顯示模式的週期。可變更新率以連續兩次顯示時鐘取樣確認。
@MainActor
final class AppleDesktopRefresh: NSObject {
    private let changed: (Int, Double) -> Void
    private var link: CADisplayLink?
    private var reported = 0
    private var previousSample = 0
    private var idleTicks = 0
    private var remaining = 0
    private var nextSample = 0.0
    private var highRefresh = false
    private var screenRate = 0
    private var targetRate = 0
    var policy: DesktopRefreshPolicy = .automatic {
        didSet { if policy != oldValue { updateTarget() } }
    }

    init(changed: @escaping (Int, Double) -> Void) { self.changed = changed }

    static func millihertz(period: CFTimeInterval) -> Int? {
        guard period > 0 else { return nil }
        let rate = (1000 / period).rounded()
        guard (1000...240_000).contains(rate) else { return nil }
        return Int(rate)
    }

    func configure(maximum: Int, fixedPeriod: CFTimeInterval? = nil,
                   createLink: (Any, Selector) -> CADisplayLink?) {
        stop()
        if let fixedPeriod, let rate = Self.millihertz(period: fixedPeriod) {
            screenRate = rate
        } else {
            guard maximum > 0 else { return }
            screenRate = min(maximum, 240) * 1000
            link = createLink(self, #selector(tick(_:)))
            link?.isPaused = true
            link?.add(to: .main, forMode: .common)
        }
        let center = NotificationCenter.default
        for name in [Notification.Name.NSProcessInfoPowerStateDidChange, ProcessInfo.thermalStateDidChangeNotification] {
            center.addObserver(self, selector: #selector(powerChanged), name: name, object: nil)
        }
        updateTarget()
    }

    @objc private nonisolated func powerChanged() {
        Task { @MainActor [weak self] in self?.updateTarget() }
    }

    private func updateTarget() {
        let system = ProcessInfo.processInfo
        updateTarget(lowPower: system.isLowPowerModeEnabled, thermal: system.thermalState)
    }

    func updateTarget(lowPower: Bool, thermal: ProcessInfo.ThermalState) {
        let rate = min(screenRate, policy.ceiling(lowPower: lowPower, thermal: thermal))
        guard rate > 0, rate != targetRate else { return }
        targetRate = rate
        highRefresh = rate > 60_000
        nextSample = 0
        previousSample = 0
        remaining = 3
        let hz = Float(rate) / 1000
        link?.preferredFrameRateRange = CAFrameRateRange(minimum: hz, maximum: hz, preferred: hz)
        publish(rate, force: true)
    }

    func stop() {
        NotificationCenter.default.removeObserver(self)
        link?.invalidate()
        link = nil
        screenRate = 0
        targetRate = 0
        reported = 0
        pause()
    }

    func pause() {
        link?.isPaused = true
        nextSample = 0
        previousSample = 0
    }

    func frameAvailable() {
        idleTicks = 0
        guard let link, link.isPaused, highRefresh || CACurrentMediaTime() >= nextSample else { return }
        remaining = 3
        previousSample = 0
        link.isPaused = false
    }

    private func publish(_ measured: Int, force: Bool = false) {
        // 顯示時鐘可能仍以原生速度回報，不能覆蓋使用者設定的上限。
        let rate = min(measured, targetRate)
        guard rate > 0, force || abs(rate - reported) > 5 else { return }
        reported = rate
        changed(rate, targetRate < screenRate ? 1000 / Double(targetRate) : 0)
    }

    private func sample(period: CFTimeInterval) {
        if let rate = Self.millihertz(period: period) {
            if abs(rate - previousSample) <= 5 { publish(rate) }
            previousSample = rate
        } else {
            previousSample = 0
        }
    }

    @objc private func tick(_ link: CADisplayLink) {
        sample(period: link.targetTimestamp - link.timestamp)
        idleTicks += 1
        remaining -= 1
        if idleTicks >= 3 || (!highRefresh && remaining <= 0) {
            link.isPaused = true
            nextSample = CACurrentMediaTime() + 0.25
        }
    }
}

final class AppleMetalFrames: @unchecked Sendable {
    let device: MTLDevice
    let width, height: Int
    let queue: OpaquePointer
    let updates: DispatchSourceUserDataOr
    // 不支援快照核心時，CPU 同步仍使用原有兩份共享緩衝區。
    private let fallback: (storage: [MTLBuffer], textures: [MTLTexture])?
    private let pressure: DispatchSourceMemoryPressure
    private let spareTimer: DispatchSourceTimer

    // 只有需要第二張畫格才啟動一次性檢查。連續動畫期間不逐幀取消或重設計時器。
    private func checkSpareLater() {
        spareTimer.schedule(deadline: .now() + 3, leeway: .milliseconds(300))
    }
    let rowBytes: Int
    var storageBytes: Int { rowBytes * height * Int(AOS_METAL_FRAME_SLOTS) }

    func texture(for slot: Int32) -> MTLTexture? {
        if let fallback { return fallback.textures[Int(slot)] }
        guard let handle = aos_metal_frame_texture(queue, slot) else { return nil }
        return Unmanaged<AnyObject>.fromOpaque(handle).takeUnretainedValue() as? MTLTexture
    }

    init?(mode: DesktopDisplayMode) {
        guard let device = MTLCreateSystemDefaultDevice() else { return nil }
        let alignment = device.minimumLinearTextureAlignment(for: .bgra8Unorm)
        let stride = (mode.width * 4 + alignment - 1) / alignment * alignment
        let bytes = stride * mode.height
        let format = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm, width: mode.width,
                                                               height: mode.height, mipmapped: false)
        format.storageMode = .shared
        format.usage = .shaderRead
        func makeSlot() -> (buffer: MTLBuffer, texture: MTLTexture)? {
            guard let buffer = device.makeBuffer(length: bytes, options: .storageModeShared),
                  let view = buffer.makeTexture(descriptor: format, offset: 0, bytesPerRow: stride) else { return nil }
            return (buffer, view)
        }
        guard let first = makeSlot() else { return nil }
        let queue: OpaquePointer
        if let display = aos_metal_frames_create_display(first.buffer.contents(),
            Unmanaged.passUnretained(first.buffer as AnyObject).toOpaque(),
            Unmanaged.passUnretained(first.texture as AnyObject).toOpaque(),
            UInt32(mode.width), UInt32(mode.height), stride) {
            queue = display
            fallback = nil
        } else {
            guard let second = makeSlot(),
                  let cpu = aos_metal_frames_create(first.buffer.contents(), second.buffer.contents(),
                                                    UInt32(mode.width), UInt32(mode.height), stride) else { return nil }
            queue = cpu
            fallback = ([first.buffer, second.buffer], [first.texture, second.texture])
        }
        rowBytes = stride
        self.device = device
        self.queue = queue
        width = mode.width
        height = mode.height
        pressure = DispatchSource.makeMemoryPressureSource(eventMask: [.warning, .critical], queue: .main)
        spareTimer = DispatchSource.makeTimerSource(queue: .main)
        // 只通知主執行緒有新版畫格。來不及處理的通知可合併，呈現器會取得最新畫面。
        updates = DispatchSource.makeUserDataOrSource(queue: .main)
        aos_metal_frames_set_update(queue, { context in
            guard let context else { return }
            let video = Unmanaged<AppleMetalFrames>.fromOpaque(context).takeUnretainedValue()
            video.updates.or(data: 1)
        }, { context in
            guard let context else { return }
            Unmanaged<AppleMetalFrames>.fromOpaque(context).takeUnretainedValue().checkSpareLater()
        }, Unmanaged.passUnretained(self).toOpaque())
        updates.activate()
        spareTimer.setEventHandler { [weak self] in
            guard let self else { return }
            if !aos_metal_frames_trim_idle(self.queue) { self.checkSpareLater() }
        }
        spareTimer.activate()
        // 接收系統事件，不額外輪詢。忙碌中的雙緩衝區由佇列保留。
        pressure.setEventHandler { [weak self] in
            guard let self else { return }
            _ = aos_metal_frames_trim(self.queue)
        }
        pressure.activate()
    }

    deinit {
        spareTimer.cancel()
        pressure.cancel()
        updates.cancel()
        aos_metal_frames_destroy(queue)
    }
}

final class AppleFrameSwitch: @unchecked Sendable {
    private let lock = NSLock()
    private var prepared: AppleMetalFrames?

    func prepare(width: Int, height: Int) -> AppleMetalFrames? {
        let video = AppleMetalFrames(mode: DesktopDisplayMode(width: width, height: height))
        lock.withLock { prepared = video }
        return video
    }

    func takePrepared() -> AppleMetalFrames? {
        lock.withLock {
            defer { prepared = nil }
            return prepared
        }
    }
}

#if os(iOS)
// 取得這個視窗所在螢幕的實體像素比例。顯示縮放模式下，UIKit 的介面倍率可能不同。
private extension UIView {
    var desktopPixelScale: CGFloat {
        window?.windowScene?.screen.nativeScale ?? traitCollection.displayScale
    }
}

struct iPadDesktopGeometry: UIViewRepresentable {
    let changed: (CGSize, CGFloat) -> Void

    final class Area: UIView {
        var changed: ((CGSize, CGFloat) -> Void)?
        private var reportedSize: CGSize = .zero
        private var reportedScale: CGFloat = 0

        override func didMoveToWindow() {
            super.didMoveToWindow()
            setNeedsLayout()
        }

        override func layoutSubviews() {
            super.layoutSubviews()
            let size = bounds.size, scale = desktopPixelScale
            guard window != nil, !bounds.isEmpty, size != reportedSize || scale != reportedScale else { return }
            reportedSize = size
            reportedScale = scale
            Task { @MainActor [weak self] in
                guard let self, window != nil, size == reportedSize, scale == reportedScale else { return }
                changed?(size, scale)
            }
        }
    }

    func makeUIView(context: Context) -> Area {
        let view = Area()
        view.isUserInteractionEnabled = false
        view.changed = changed
        return view
    }

    func updateUIView(_ view: Area, context: Context) {
        view.changed = changed
    }
}

struct iPadDesktopCanvasSurface: UIViewRepresentable {
    let desktop: LinuxDesktopProcess
    let consoleOutput: String?
    let scaling: DesktopScaling
    let refreshPolicy: DesktopRefreshPolicy
    let fillsScreen: Bool
    let onTick: () -> Void
    let onGrab: (() -> Void)?
    let onFirstFrame: () -> Void

    func makeUIView(context: Context) -> iPadDesktopCanvas {
        let canvas = iPadDesktopCanvas(desktop: desktop)
        canvas.scaling = scaling
        canvas.refreshPolicy = refreshPolicy
        canvas.fillsScreen = fillsScreen
        canvas.onTick = onTick
        canvas.onGrab = onGrab
        canvas.onFirstFrame = onFirstFrame
        return canvas
    }

    func updateUIView(_ canvas: iPadDesktopCanvas, context: Context) {
        canvas.scaling = scaling
        canvas.refreshPolicy = refreshPolicy
        canvas.fillsScreen = fillsScreen
        canvas.onTick = onTick
        canvas.onGrab = onGrab
        canvas.accessibilityValue = consoleOutput
    }
}

#endif

// 同時只處理一張畫格。等待 Core Animation 釋出 drawable 時，觸控和主執行緒仍可運作。
@MainActor
final class AppleDesktopPresenter {
    private var video: AppleMetalFrames
    private let layer: CAMetalLayer
    private let commands: MTLCommandQueue?
    private let pipeline: MTLRenderPipelineState?
    private let presentation: MTLComputePipelineState?
    // 只在第一次大幅縮小且選用抗鋸齒時建立，無法建立時沿用平滑縮放。
    private lazy var downsamplePipeline: MTLRenderPipelineState? = {
        guard let shaders = video.device.makeDefaultLibrary(),
              let vertex = shaders.makeFunction(name: "desktop_vertex"),
              let fragment = shaders.makeFunction(name: "desktop_downsample") else { return nil }
        let descriptor = MTLRenderPipelineDescriptor()
        descriptor.vertexFunction = vertex
        descriptor.fragmentFunction = fragment
        descriptor.colorAttachments[0].pixelFormat = layer.pixelFormat
        return try? video.device.makeRenderPipelineState(descriptor: descriptor)
    }()
    private let nearest: MTLSamplerState?
    private let linear: MTLSamplerState?
    var scaling: DesktopScaling = .smooth {
        didSet {
            guard oldValue != scaling else { return }
            // 放大和拖曳縮放的過渡期間由圖層取樣，正式縮圖由 Metal 取樣。
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            layer.magnificationFilter = scaling == .pixel ? .nearest : .linear
            layer.minificationFilter = scaling == .pixel ? .nearest : .linear
            CATransaction.commit()
            invalidate()
        }
    }
    private let drawableQueue = DispatchQueue(label: "dev.agenticos.desktop.drawable", qos: .userInteractive)
    private let canPresent: () -> Bool
    private let firstFrame: (Double) -> Void
    private var submitted: UInt64 = 0
    private var submissionID: UInt64 = 0
    private var drawing = false {
        didSet {
            if !drawing && trimPending { trimDrawable() }
        }
    }
    private var updateWhileDrawing = false
    private var needsRedraw = true
    private var suspended = true
    private var recordedGPU = false
    private var retry: Task<Void, Never>?
    private var retryAfter: UInt64 = 0
    private var retryDelay: Double = 0
    private var pacing = DesktopFramePacing()
    private var delayedDraw: Task<Void, Never>?
    private var refreshPeriod = 1.0 / 60

    func setRefresh(_ rate: Int, interval: Double) {
        refreshPeriod = 1000 / Double(rate)
        guard pacing.interval != interval else { return }
        pacing.interval = interval
        if let delayedDraw {
            delayedDraw.cancel()
            self.delayedDraw = nil
            drawLatest()
        }
    }
    private var rasterTarget = CGSize.zero
    private var rasterResize: Task<Void, Never>?
    private var trimTask: Task<Void, Never>?
    private var trimPending = false
    private(set) var drawableTrims: UInt64 = 0
    var drawableSize: CGSize { layer.drawableSize }

    func layout(in bounds: CGRect, scale: CGFloat, fillsScreen: Bool) {
        guard !bounds.isEmpty, scale > 0 else { return }
        let source = CGSize(width: video.width, height: video.height)
        let area = desktopPanelRect(source: source, in: bounds, fillsScreen: fillsScreen)
        let factor = area.width / source.width
        let transform = CGAffineTransform(scaleX: factor, y: factor)
        let center = CGPoint(x: bounds.midX, y: bounds.midY)
        let newSource = layer.bounds.size != source
        if newSource || layer.position != center || layer.affineTransform() != transform {
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            layer.bounds = CGRect(origin: .zero, size: source)
            layer.position = center
            layer.setAffineTransform(transform)
            CATransaction.commit()
        }

        // 拖曳期間只改圖層的位置與比例。逐次更換 drawable 會捨棄已經畫好的影格。
        let rasterScale = min(1, factor * scale)
        let size = CGSize(width: max(1, (source.width * rasterScale).rounded()),
                          height: max(1, (source.height * rasterScale).rounded()))
        guard newSource || size != rasterTarget else { return }
        rasterTarget = size
        rasterResize?.cancel()
        rasterResize = nil
        // 隱藏期間只記錄最新目標，避免縮放或換螢幕時重新配置可繪製表面。
        guard !suspended, layer.drawableSize != size else { return }
        if newSource {
            layer.drawableSize = size
            invalidate()
        } else {
            // 停止縮放後才調整取樣解析度，小視窗不必持續繪製整張 4K 貼圖。
            rasterResize = Task { [weak self] in
                try? await Task.sleep(for: .milliseconds(120))
                guard !Task.isCancelled, let self else { return }
                layer.drawableSize = size
                rasterResize = nil
                invalidate()
            }
        }
    }

    init(video: AppleMetalFrames, layer: CAMetalLayer, canPresent: @escaping () -> Bool,
         firstFrame: @escaping (Double) -> Void) {
        self.video = video
        self.layer = layer
        self.canPresent = canPresent
        self.firstFrame = firstFrame
        commands = video.device.makeCommandQueue()
        let sampler = MTLSamplerDescriptor()
        sampler.minFilter = .nearest
        sampler.magFilter = .nearest
        nearest = video.device.makeSamplerState(descriptor: sampler)
        sampler.minFilter = .linear
        sampler.magFilter = .linear
        linear = video.device.makeSamplerState(descriptor: sampler)
        let shaders = video.device.makeDefaultLibrary()
        #if os(macOS)
        // 共用桌面合成的 GPU 運算資源。無法建立時沿用原本的三角形繪製。
        presentation = shaders?.makeFunction(name: "desktop_present").flatMap {
            try? video.device.makeComputePipelineState(function: $0)
        }
        if presentation != nil { layer.framebufferOnly = false }
        #else
        presentation = nil
        #endif
        let descriptor = MTLRenderPipelineDescriptor()
        descriptor.vertexFunction = shaders?.makeFunction(name: "desktop_vertex")
        descriptor.fragmentFunction = shaders?.makeFunction(name: "desktop_fragment")
        descriptor.colorAttachments[0].pixelFormat = layer.pixelFormat
        pipeline = try? video.device.makeRenderPipelineState(descriptor: descriptor)
    }

    func suspend() {
        guard !suspended else { return }
        suspended = true
        rasterResize?.cancel()
        rasterResize = nil
        delayedDraw?.cancel()
        delayedDraw = nil
        retry?.cancel()
        retry = nil
        retryDelay = 0
        needsRedraw = true
        guard rasterTarget != .zero else { return }
        // 略過短暫遮蔽。保留客體共用緩衝區與最後一張畫格。
        trimTask = Task { [weak self] in
            try? await Task.sleep(for: .seconds(1))
            guard !Task.isCancelled, let self else { return }
            trimTask = nil
            trimDrawable()
        }
    }

    private func trimDrawable() {
        // nextDrawable 或 GPU 命令未完成時，由 drawing 結束後接手。
        trimPending = drawing && suspended
        guard suspended, !drawing else { return }
        if drawableSize.width > 1 || drawableSize.height > 1 {
            layer.drawableSize = CGSize(width: 1, height: 1)
            drawableTrims &+= 1
        }
        if !aos_metal_frames_trim(video.queue) {
            // 客體最後一次非同步快照可能比輸出圖層晚完成。只補試一次，不定時喚醒。
            trimTask = Task { [weak self] in
                try? await Task.sleep(for: .milliseconds(200))
                guard !Task.isCancelled, let self, suspended, !drawing else { return }
                trimTask = nil
                _ = aos_metal_frames_trim(video.queue)
            }
        }
    }

    func resume() {
        if suspended {
            trimTask?.cancel()
            trimTask = nil
            trimPending = false
            if rasterTarget != .zero && layer.drawableSize != rasterTarget {
                layer.drawableSize = rasterTarget
            }
        }
        suspended = false
        invalidate()
    }

    func invalidate() {
        needsRedraw = true
        drawLatest()
    }

    func useVideo(_ replacement: AppleMetalFrames) {
        video = replacement
        submitted = 0
        retry?.cancel()
        retry = nil
        retryDelay = 0
        invalidate()
    }

    func drawLatest() {
        guard !suspended else { return }
        if drawing {
            updateWhileDrawing = true
            return
        }
        updateWhileDrawing = false
        guard canPresent(), pipeline != nil, commands != nil else { return }
        if let retry {
            // 退避只延後同一張畫格的重送。Linux 已發布新畫格時，直接提交新內容。
            guard aos_metal_frame_available(video.queue, retryAfter) else { return }
            retry.cancel()
            self.retry = nil
            retryDelay = 0
        }
        // 等候期間不保留畫格或向圖層要求 drawable。重設解析度與復原畫面優先。
        if needsRedraw {
            delayedDraw?.cancel()
            delayedDraw = nil
        } else if pacing.interval > 0 {
            guard delayedDraw == nil else { return }
            let delay = pacing.delay(at: CACurrentMediaTime())
            if delay > 0 {
                guard aos_metal_frame_available(video.queue, submitted) else { return }
                delayedDraw = Task { [weak self] in
                    try? await Task.sleep(for: .seconds(delay))
                    guard !Task.isCancelled, let self else { return }
                    delayedDraw = nil
                    drawLatest()
                }
                return
            }
        }
        var sequence: UInt64 = 0
        let slot = aos_metal_frame_acquire(video.queue, needsRedraw ? 0 : submitted, &sequence)
        guard slot >= 0 else { return }
        needsRedraw = false
        drawing = true
        let acquired = sequence
        // 背景佇列只向圖層索取 drawable，圖層設定與送出命令都在主執行緒。
        nonisolated(unsafe) let drawableLayer = layer
        drawableQueue.async { [weak self, video] in
            let drawable = autoreleasepool { drawableLayer.nextDrawable() }
            Task { @MainActor in
                guard let self else {
                    aos_metal_frame_release(video.queue, slot)
                    return
                }
                guard video === self.video else {
                    aos_metal_frame_release(video.queue, slot)
                    self.drawing = false
                    self.drawLatest()
                    return
                }
                self.submit(drawable, slot: slot, sequence: acquired)
            }
        }
    }

    private func submit(_ drawable: CAMetalDrawable?, slot acquiredSlot: Int32, sequence acquired: UInt64) {
        let video = video
        var slot = acquiredSlot
        var sequence = acquired
        var committed = false
        defer {
            if !committed {
                aos_metal_frame_release(video.queue, slot)
                recover(after: sequence)
            }
        }
        guard !suspended, canPresent(), let drawable, let pipeline, let command = commands?.makeCommandBuffer() else { return }
        guard let nearest = nearest ?? linear, let linear = linear ?? self.nearest else { return }

        // 只在送出前替換即時畫格，同時確認替換後是否需依 FIFO 呈現。
        var fifo = false
        slot = aos_metal_frame_prepare(video.queue, acquiredSlot, &sequence, &fifo)
        guard slot >= 0, let source = video.texture(for: slot) else { return }
        let target = drawable.texture
        let filter = scaling.needsFilter(width: source.width, height: source.height,
                                         outputWidth: target.width, outputHeight: target.height)
        let nativeSize = source.width == target.width && source.height == target.height
        let sampler = scaling == .pixel || nativeSize ? nearest : linear
        if let presentation, !target.isFramebufferOnly, let encoder = command.makeComputeCommandEncoder() {
            var downsample: UInt32 = filter ? 1 : 0
            encoder.setComputePipelineState(presentation)
            encoder.setTexture(source, index: 0)
            encoder.setTexture(target, index: 1)
            encoder.setSamplerState(sampler, index: 0)
            encoder.setBytes(&downsample, length: MemoryLayout<UInt32>.size, index: 0)
            encoder.dispatchThreadgroups(MTLSize(width: (target.width+15)/16, height: (target.height+7)/8, depth: 1),
                                         threadsPerThreadgroup: MTLSize(width: 16, height: 8, depth: 1))
            encoder.endEncoding()
        } else {
            let pass = MTLRenderPassDescriptor()
            pass.colorAttachments[0].texture = target
            pass.colorAttachments[0].loadAction = .dontCare
            pass.colorAttachments[0].storeAction = .store
            guard let encoder = command.makeRenderCommandEncoder(descriptor: pass) else { return }
            encoder.setRenderPipelineState(filter ? (downsamplePipeline ?? pipeline) : pipeline)
            encoder.setFragmentTexture(source, index: 0)
            encoder.setFragmentSamplerState(sampler, index: 0)
            encoder.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
            encoder.endEncoding()
        }
        let frame = sequence, rendered = slot
        submissionID &+= 1
        let attempt = submissionID, recovering = retryDelay > 0
        drawable.addPresentedHandler { [weak self, video, fifo] shown in
            let time = shown.presentedTime
            aos_metal_frame_presented(video.queue, rendered, frame, attempt, fifo, time)
            if time == 0 || recovering {
                Task { @MainActor in
                    guard let self, video === self.video else { return }
                    if time > 0 {
                        self.retryDelay = 0
                    } else if fifo || self.submissionID == attempt {
                        self.scheduleRedraw(after: frame)
                    }
                }
            }
        }
        if fifo {
            aos_metal_frame_submit_fifo(video.queue, rendered, attempt)
            command.present(drawable, afterMinimumDuration: refreshPeriod)
        } else {
            command.present(drawable)
        }
        command.addCompletedHandler { [weak self, video, fifo] result in
            let start = result.gpuStartTime, end = result.gpuEndTime
            let completed = result.status == .completed
            if fifo && !completed {
                aos_metal_frame_presented(video.queue, rendered, frame, attempt, true, 0)
            }
            aos_metal_frame_completed(video.queue, rendered, completed, start, end)
            Task { @MainActor in
                guard let self else { return }
                guard video === self.video else {
                    self.drawing = false
                    self.drawLatest()
                    return
                }
                if completed {
                    self.submitted = max(self.submitted, frame)
                    self.drawing = false
                    if !self.recordedGPU {
                        self.recordedGPU = true
                        self.firstFrame((end - start) * 1000)
                    }
                    // FIFO 可能已累積多張畫格。即時模式只需處理繪製期間收到的更新。
                    if fifo || self.updateWhileDrawing || self.needsRedraw {
                        self.drawLatest()
                    }
                } else {
                    self.recover(after: frame)
                }
            }
        }
        pacing.submitted(at: CACurrentMediaTime(), fifo: fifo)
        committed = true
        command.commit()
    }

    private func recover(after sequence: UInt64) {
        drawing = false
        scheduleRedraw(after: sequence)
    }

    private func scheduleRedraw(after sequence: UInt64) {
        needsRedraw = true
        guard !suspended, canPresent(), retry == nil else { return }
        retryAfter = sequence
        retryDelay = min(0.25, max(refreshPeriod, retryDelay * 2))
        let delay = retryDelay
        retry = Task { [weak self] in
            try? await Task.sleep(for: .seconds(delay))
            guard !Task.isCancelled, let self else { return }
            retry = nil
            drawLatest()
        }
        drawLatest()
    }
}

#if os(iOS)
@MainActor
final class iPadDesktopCanvas: UIView {
    var onTick: (() -> Void)?
    var onGrab: (() -> Void)?
    var onFirstFrame: (() -> Void)?
    var refreshPolicy: DesktopRefreshPolicy = .automatic {
        didSet { if oldValue != refreshPolicy { refreshRate.policy = refreshPolicy } }
    }
    var scaling: DesktopScaling = .smooth {
        didSet {
            if scaling != oldValue { presenter.scaling = scaling }
        }
    }
    var fillsScreen = false {
        didSet {
            if oldValue != fillsScreen { setNeedsLayout() }
        }
    }
    private let desktop: LinuxDesktopProcess
    private lazy var presenter = AppleDesktopPresenter(video: desktop.video, layer: metalLayer) { [weak self] in
        guard let self else { return false }
        return window?.windowScene?.activationState == .foregroundActive && !bounds.isEmpty &&
            metalLayer.drawableSize.width > 0 && metalLayer.drawableSize.height > 0
    } firstFrame: { [weak self, weak desktop] duration in
        guard let desktop else { return }
        // 靜止開機畫面遮住圖層時，Core Animation 可能略過呈現。首張畫格繪製完成即可揭開。
        let firstFrame = self?.onFirstFrame
        self?.onFirstFrame = nil
        firstFrame?()
        desktop.send(["diagnostic", "ipad_metal_present device=\(desktop.video.device.name) gpu_ms=\(duration)"])
    }
    private lazy var refreshRate = AppleDesktopRefresh { [weak self] rate, interval in
        guard let self else { return }
        presenter.setRefresh(rate, interval: interval)
        desktop.setDisplayRefresh(rate)
    }
    private var contacts = Set<UITouch>()
    private var grab = FiveFingerGrab()
    private var pointerTouch: UITouch?
    private var pointerOrigin = CGPoint.zero
    private var lastPointer: CGPoint?
    private var pendingPress: Task<Void, Never>?
    private var pressedKeys = Set<Int>()
    private var counterKeyHeld = false
    private var scrollOffset: CGFloat = 0
    private var secondaryPointer: UITouch?

    override var canBecomeFirstResponder: Bool { true }

    private let metalLayer = CAMetalLayer()

    init(desktop: LinuxDesktopProcess) {
        self.desktop = desktop
        let device = desktop.video.device
        super.init(frame: .zero)
        isOpaque = true
        isMultipleTouchEnabled = true
        backgroundColor = .black
        clipsToBounds = true
        layer.addSublayer(metalLayer)
        metalLayer.device = device
        metalLayer.pixelFormat = .bgra8Unorm
        metalLayer.framebufferOnly = true
        isAccessibilityElement = true
        accessibilityTraits = [.image, .allowsDirectInteraction]
        accessibilityIdentifier = "native-desktop"
        updateAccessibilityLabel()
        let hover = UIHoverGestureRecognizer(target: self, action: #selector(pointerHovered(_:)))
        addGestureRecognizer(hover)
        let scroll = UIPanGestureRecognizer(target: self, action: #selector(pointerScrolled(_:)))
        scroll.allowedScrollTypesMask = .all
        scroll.allowedTouchTypes = []
        scroll.cancelsTouchesInView = false
        addGestureRecognizer(scroll)
        NotificationCenter.default.addObserver(self, selector: #selector(activated(_:)),
                                               name: UIScene.didActivateNotification, object: nil)
        NotificationCenter.default.addObserver(self, selector: #selector(deactivated(_:)),
                                               name: UIScene.willDeactivateNotification, object: nil)
    }

    required init?(coder: NSCoder) { return nil }

    @objc private func activated(_ notification: Notification) {
        guard let scene = notification.object as? UIWindowScene, scene === window?.windowScene else { return }
        desktop.setDisplayVisible(true)
        presenter.resume()
        refresh()
    }

    @objc private func deactivated(_ notification: Notification) {
        guard let scene = notification.object as? UIWindowScene, scene === window?.windowScene else { return }
        desktop.setDisplayVisible(false)
        presenter.suspend()
        refreshRate.pause()
        releaseKeys()
        finishPointer()
    }

    override func didMoveToWindow() {
        super.didMoveToWindow()
        refreshRate.stop()
        presenter.suspend()
        guard let scene = window?.windowScene else {
            desktop.setDisplayVisible(false)
            releaseKeys()
            finishPointer()
            contacts.removeAll()
            grab = FiveFingerGrab()
            desktop.onUpdate = nil
            desktop.onDisplayModeChanged = nil
            return
        }
        let screen = scene.screen
        desktop.presenter = presenter
        desktop.setDisplayVisible(scene.activationState == .foregroundActive)
        refreshRate.configure(maximum: screen.maximumFramesPerSecond) { target, selector in
            screen.displayLink(withTarget: target, selector: selector)
        }
        desktop.onUpdate = { [weak self] in self?.onTick?() }
        desktop.setWebViewContainer(window?.rootViewController?.view)
        desktop.onDisplayModeChanged = { [weak self] in self?.updateDisplayMode() }
        desktop.video.updates.setEventHandler { [weak self] in self?.refresh() }
        if window?.windowScene?.activationState == .foregroundActive { presenter.resume() }
        becomeFirstResponder()
        onTick?()
        refresh()
    }

    private func updateAccessibilityLabel() {
        let mode = desktop.displayMode
        let logical = mode.logicalSize
        accessibilityLabel = "AgenticOS Linux 桌面 \(Int(logical.width))×\(Int(logical.height))，輸出 \(mode.width)×\(mode.height)"
    }

    private func updateDisplayMode() {
        updateAccessibilityLabel()
        desktop.video.updates.setEventHandler { [weak self] in self?.refresh() }
        presenter.useVideo(desktop.video)
        setNeedsLayout()
    }

    override func layoutSubviews() {
        super.layoutSubviews()
        let scale = desktopPixelScale
        if window != nil { desktop.viewportChanged(points: bounds.size, scale: scale) }
        presenter.layout(in: bounds, scale: scale, fillsScreen: fillsScreen)
        presenter.drawLatest()
    }

    private func refresh() {
        guard window?.windowScene?.activationState == .foregroundActive else { return }
        refreshRate.frameAvailable()
        presenter.drawLatest()
    }

    private var panelRect: CGRect {
        desktopPanelRect(source: desktop.displayMode.size, in: bounds, fillsScreen: fillsScreen)
    }

    private func sendPointer(_ position: CGPoint, down: Bool, secondary: Bool = false) {
        let area = panelRect
        // 已從桌面開始的拖曳即使越界，也要讓客體收到放開事件。
        guard !area.isEmpty, pointerTouch != nil || area.contains(position) else { return }
        let x = (position.x - area.minX) / area.width
        let y = (position.y - area.minY) / area.height
        desktop.sendPointer(x: x, y: y, down: down, secondary: secondary)
    }

    private func pressPointer() {
        pendingPress?.cancel()
        pendingPress = nil
        guard lastPointer == nil else { return }
        sendPointer(pointerOrigin, down: true)
        lastPointer = pointerOrigin
    }

    private func finishPointer(at end: CGPoint? = nil) {
        if end != nil { pressPointer() }
        pendingPress?.cancel()
        pendingPress = nil
        if let position = end ?? lastPointer { sendPointer(position, down: false) }
        pointerTouch = nil
        lastPointer = nil
    }

    private func updateGrab() {
        guard let onGrab else { return }
        let directPoints = contacts.compactMap { $0.type == .direct ? $0.location(in: self) : nil }
        if grab.update(directPoints) { onGrab() }
    }

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
        if !isFirstResponder { becomeFirstResponder() }
        if let touch = touches.first, touch.type == .indirectPointer,
           event?.buttonMask.contains(.secondary) == true {
            secondaryPointer = touch
            sendPointer(touch.location(in: self), down: false, secondary: true)
            return
        }
        let wasEmpty = contacts.isEmpty
        contacts.formUnion(touches)
        guard wasEmpty, contacts.count == 1, let touch = touches.first else {
            finishPointer()
            updateGrab()
            return
        }
        pointerOrigin = touch.location(in: self)
        guard panelRect.contains(pointerOrigin) else { return }
        pointerTouch = touch
        if onGrab != nil && touch.type == .direct {
            // 讓同一批落下的手指先到齊，快速的單指點放與拖曳仍可立即送出。
            pendingPress = Task { [weak self] in
                try? await Task.sleep(for: .milliseconds(55))
                if !Task.isCancelled { self?.pressPointer() }
            }
        } else {
            pressPointer()
        }
    }

    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) {
        if let touch = pointerTouch, touches.contains(touch) {
            let position = touch.location(in: self)
            if lastPointer == nil && hypot(position.x - pointerOrigin.x, position.y - pointerOrigin.y) < 6 { return }
            pressPointer()
            sendPointer(position, down: true)
            lastPointer = position
        } else if contacts.count > 1 {
            updateGrab()
        }
    }

    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) {
        if let secondaryPointer, touches.contains(secondaryPointer) { self.secondaryPointer = nil }
        if let touch = pointerTouch, touches.contains(touch) { finishPointer(at: touch.location(in: self)) }
        contacts.subtract(touches)
        if contacts.isEmpty { grab = FiveFingerGrab() }
        else { updateGrab() }
    }

    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) {
        if let secondaryPointer, touches.contains(secondaryPointer) { self.secondaryPointer = nil }
        if let touch = pointerTouch, touches.contains(touch) { finishPointer() }
        contacts.subtract(touches)
        if contacts.isEmpty { grab = FiveFingerGrab() }
        else { updateGrab() }
    }

    @objc private func pointerHovered(_ recognizer: UIHoverGestureRecognizer) {
        guard pointerTouch == nil, recognizer.state == .began || recognizer.state == .changed else { return }
        sendPointer(recognizer.location(in: self), down: false)
    }

    @objc private func pointerScrolled(_ recognizer: UIPanGestureRecognizer) {
        if recognizer.state == .began { scrollOffset = 0 }
        let translation = recognizer.translation(in: self).y
        guard panelRect.contains(recognizer.location(in: self)) else {
            scrollOffset = translation
            return
        }
        let distance = translation - scrollOffset
        let lines = Int(distance / 16)
        if lines != 0 {
            scrollOffset += CGFloat(lines) * 16
            desktop.send(["scroll", min(16, max(-16, lines))])
        }
    }

    override func pressesBegan(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        let remaining = forward(presses, down: true)
        if !remaining.isEmpty { super.pressesBegan(remaining, with: event) }
    }

    override func pressesEnded(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        let remaining = forward(presses, down: false)
        if !remaining.isEmpty { super.pressesEnded(remaining, with: event) }
    }

    override func pressesCancelled(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        let remaining = forward(presses, down: false)
        if !remaining.isEmpty { super.pressesCancelled(remaining, with: event) }
    }

    override func resignFirstResponder() -> Bool {
        releaseKeys()
        return super.resignFirstResponder()
    }

    private func releaseKeys() {
        for key in pressedKeys.sorted() { desktop.send(["key", key, 0]) }
        pressedKeys.removeAll()
        counterKeyHeld = false
    }

    private func forward(_ presses: Set<UIPress>, down: Bool) -> Set<UIPress> {
        var remaining = presses
        for press in presses.sorted(by: {
            let left = $0.key?.keyCode.rawValue ?? 0
            let right = $1.key?.keyCode.rawValue ?? 0
            return down ? left > right : left < right
        }) {
            guard let usage = press.key?.keyCode.rawValue, let key = Self.linuxKey(Int(usage)) else { continue }
            remaining.remove(press)
            if press.key?.keyCode == .keyboardF {
                if counterKeyHeld {
                    if !down { counterKeyHeld = false }
                    continue
                }
                if down, !pressedKeys.contains(key),
                   press.key?.modifierFlags.intersection([.control, .alternate, .shift, .command]) == [.control, .alternate, .shift] {
                    counterKeyHeld = true
                    desktop.frameCounter.visible.toggle()
                    continue
                }
            }
            if down, pressedKeys.insert(key).inserted { desktop.send(["key", key, 1]) }
            if !down, pressedKeys.remove(key) != nil { desktop.send(["key", key, 0]) }
        }
        return remaining
    }

    private static func linuxKey(_ usage: Int) -> Int? {
        switch usage {
        case 4...29: return [30,48,46,32,18,33,34,35,23,36,37,38,50,49,24,25,16,19,31,20,22,47,17,45,21,44][usage - 4]
        case 30...39: return usage - 28
        case 58...67: return usage + 1
        case 224...231: return [29,42,56,125,97,54,100,126][usage - 224]
        default: return specialKeys[usage]
        }
    }

    private static let specialKeys = [
        40:28, 41:1, 42:14, 43:15, 44:57, 45:12, 46:13, 47:26, 48:27, 49:43, 50:86,
        51:39, 52:40, 53:41, 54:51, 55:52, 56:53, 57:58, 68:87, 69:88, 73:110, 74:102,
        75:104, 76:111, 77:107, 78:109, 79:106, 80:105, 81:108, 82:103, 83:69, 84:98,
        85:55, 86:74, 87:78, 88:96, 89:79, 90:80, 91:81, 92:75, 93:76, 94:77,
        95:71, 96:72, 97:73, 98:82, 99:83, 101:127, 103:117, 133:121,
    ]
}
#endif
#endif
