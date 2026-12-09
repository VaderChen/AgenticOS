#if os(iOS) && !targetEnvironment(simulator)
import SwiftUI
import UIKit
import Metal

final class iPadMetalFrames: @unchecked Sendable {
    let device: MTLDevice
    let textures: [MTLTexture]
    let queue: OpaquePointer
    let updates: DispatchSourceUserDataOr
    private let storage: [MTLBuffer]

    init?(mode: DesktopDisplayMode) {
        guard let device = MTLCreateSystemDefaultDevice() else { return nil }
        let alignment = device.minimumLinearTextureAlignment(for: .bgra8Unorm)
        let stride = (mode.width * 4 + alignment - 1) / alignment * alignment
        let bytes = stride * mode.height
        let format = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm, width: mode.width,
                                                               height: mode.height, mipmapped: false)
        format.storageMode = .shared
        format.usage = .shaderRead
        var buffers: [MTLBuffer] = []
        var views: [MTLTexture] = []
        for _ in 0..<3 {
            guard let buffer = device.makeBuffer(length: bytes, options: .storageModeShared),
                  let view = buffer.makeTexture(descriptor: format, offset: 0, bytesPerRow: stride) else { return nil }
            buffers.append(buffer)
            views.append(view)
        }
        guard let queue = aos_ipad_frames_create(buffers[0].contents(), buffers[1].contents(), buffers[2].contents(),
                                                  UInt32(mode.width), UInt32(mode.height), stride) else { return nil }
        aos_ipad_frames_bind_buffers(queue, Unmanaged.passUnretained(buffers[0] as AnyObject).toOpaque(),
                                     Unmanaged.passUnretained(buffers[1] as AnyObject).toOpaque(),
                                     Unmanaged.passUnretained(buffers[2] as AnyObject).toOpaque())
        self.device = device
        self.queue = queue
        storage = buffers
        textures = views
        // 只通知主執行緒有新版畫格。來不及處理的通知可合併，呈現器會取得最新畫面。
        updates = DispatchSource.makeUserDataOrSource(queue: .main)
        aos_ipad_frames_set_update(queue, { context in
            guard let context else { return }
            let video = Unmanaged<iPadMetalFrames>.fromOpaque(context).takeUnretainedValue()
            video.updates.or(data: 1)
        }, Unmanaged.passUnretained(self).toOpaque())
        updates.activate()
    }

    deinit {
        updates.cancel()
        aos_ipad_frames_destroy(queue)
    }
}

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
    let onTick: () -> Void
    let onGrab: (() -> Void)?

    func makeUIView(context: Context) -> iPadDesktopCanvas {
        let canvas = iPadDesktopCanvas(desktop: desktop)
        canvas.onTick = onTick
        canvas.onGrab = onGrab
        return canvas
    }

    func updateUIView(_ canvas: iPadDesktopCanvas, context: Context) {
        canvas.onTick = onTick
        canvas.onGrab = onGrab
        canvas.accessibilityValue = consoleOutput
    }
}

// 同時只處理一張畫格。等待 Core Animation 釋出 drawable 時，觸控和主執行緒仍可運作。
@MainActor
final class iPadDesktopPresenter {
    private let video: iPadMetalFrames
    private let layer: CAMetalLayer
    private let commands: MTLCommandQueue?
    private let pipeline: MTLRenderPipelineState?
    private let drawableQueue = DispatchQueue(label: "dev.agenticos.desktop.drawable", qos: .userInteractive)
    private let canPresent: () -> Bool
    private let firstFrame: (Double) -> Void
    private var submitted: UInt64 = 0
    private var submissionID: UInt64 = 0
    private var drawing = false
    private var needsRedraw = true
    private var suspended = true
    private var recordedGPU = false
    private var retry: Task<Void, Never>?
    private var retryAfter: UInt64 = 0
    private var retryDelay: Double = 0
    var refreshPeriod = 1.0 / 60

    init(video: iPadMetalFrames, layer: CAMetalLayer, canPresent: @escaping () -> Bool,
         firstFrame: @escaping (Double) -> Void) {
        self.video = video
        self.layer = layer
        self.canPresent = canPresent
        self.firstFrame = firstFrame
        commands = video.device.makeCommandQueue()
        let shaders = video.device.makeDefaultLibrary()
        let descriptor = MTLRenderPipelineDescriptor()
        descriptor.vertexFunction = shaders?.makeFunction(name: "desktop_vertex")
        descriptor.fragmentFunction = shaders?.makeFunction(name: "desktop_fragment")
        descriptor.colorAttachments[0].pixelFormat = layer.pixelFormat
        pipeline = try? video.device.makeRenderPipelineState(descriptor: descriptor)
    }

    func suspend() {
        suspended = true
        retry?.cancel()
        retry = nil
        retryDelay = 0
        needsRedraw = true
    }

    func resume() {
        suspended = false
        invalidate()
    }

    func invalidate() {
        needsRedraw = true
        drawLatest()
    }

    func drawLatest() {
        guard !suspended, !drawing, canPresent(), pipeline != nil, commands != nil else { return }
        if let retry {
            // 退避只延後同一張畫格的重送。Linux 已發布新畫格時，直接提交新內容。
            guard aos_ipad_frame_available(video.queue, retryAfter) else { return }
            retry.cancel()
            self.retry = nil
            retryDelay = 0
        }
        var sequence: UInt64 = 0
        let slot = aos_ipad_frame_acquire(video.queue, needsRedraw ? 0 : submitted, &sequence)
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
                    aos_ipad_frame_release(video.queue, slot)
                    return
                }
                self.submit(drawable, slot: slot, sequence: acquired)
            }
        }
    }

    private func submit(_ drawable: CAMetalDrawable?, slot acquiredSlot: Int32, sequence acquired: UInt64) {
        var slot = acquiredSlot
        var sequence = acquired
        var committed = false
        defer {
            if !committed {
                aos_ipad_frame_release(video.queue, slot)
                recover(after: sequence)
            }
        }
        guard !suspended, canPresent(), let drawable, let pipeline, let command = commands?.makeCommandBuffer() else { return }
        let pass = MTLRenderPassDescriptor()
        pass.colorAttachments[0].texture = drawable.texture
        pass.colorAttachments[0].loadAction = .clear
        pass.colorAttachments[0].storeAction = .store
        pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1)
        guard let encoder = command.makeRenderCommandEncoder(descriptor: pass) else { return }

        // 等待 drawable 時，只有即時更新可以換成較新的畫格。
        var fifo = aos_ipad_frame_is_fifo(video.queue, slot, sequence)
        if !fifo {
            var newer: UInt64 = 0
            let latest = aos_ipad_frame_acquire(video.queue, acquired, &newer)
            if latest >= 0 {
                aos_ipad_frame_release(video.queue, slot)
                slot = latest
                sequence = newer
                fifo = aos_ipad_frame_is_fifo(video.queue, slot, sequence)
            }
        }
        let source = video.textures[Int(slot)]
        let width = Double(drawable.texture.width), height = Double(drawable.texture.height)
        let scale = min(width / Double(source.width), height / Double(source.height))
        let w = scale * Double(source.width), h = scale * Double(source.height)
        encoder.setViewport(MTLViewport(originX: (width - w) / 2, originY: (height - h) / 2,
                                        width: w, height: h, znear: 0, zfar: 1))
        encoder.setRenderPipelineState(pipeline)
        encoder.setFragmentTexture(source, index: 0)
        encoder.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
        encoder.endEncoding()
        let frame = sequence, rendered = slot
        submissionID &+= 1
        let attempt = submissionID, recovering = retryDelay > 0
        drawable.addPresentedHandler { [weak self, video, fifo] shown in
            let time = shown.presentedTime
            aos_ipad_frame_presented(video.queue, rendered, frame, attempt, fifo, time)
            if time == 0 || recovering {
                Task { @MainActor in
                    guard let self else { return }
                    if time > 0 {
                        self.retryDelay = 0
                    } else if fifo || self.submissionID == attempt {
                        self.scheduleRedraw(after: frame)
                    }
                }
            }
        }
        if fifo {
            aos_ipad_frame_submit_fifo(video.queue, rendered, attempt)
            command.present(drawable, afterMinimumDuration: refreshPeriod)
        } else {
            command.present(drawable)
        }
        command.addCompletedHandler { [weak self, video, fifo] result in
            let duration = (result.gpuEndTime - result.gpuStartTime) * 1000
            let completed = result.status == .completed
            if fifo && !completed {
                aos_ipad_frame_presented(video.queue, rendered, frame, attempt, true, 0)
            }
            aos_ipad_frame_release(video.queue, rendered)
            Task { @MainActor in
                guard let self else { return }
                if completed {
                    self.submitted = max(self.submitted, frame)
                    self.drawing = false
                    if !self.recordedGPU {
                        self.recordedGPU = true
                        self.firstFrame(duration)
                    }
                    self.drawLatest()
                } else {
                    self.recover(after: frame)
                }
            }
        }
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

@MainActor
final class iPadDesktopCanvas: UIView {
    var onTick: (() -> Void)?
    var onGrab: (() -> Void)?
    private let desktop: LinuxDesktopProcess
    private var screenSize: CGSize { desktop.displayMode.size }
    private lazy var presenter = iPadDesktopPresenter(video: desktop.video, layer: metalLayer) { [weak self] in
        guard let self else { return false }
        return window?.windowScene?.activationState == .foregroundActive && !bounds.isEmpty &&
            metalLayer.drawableSize.width > 0 && metalLayer.drawableSize.height > 0
    } firstFrame: { [weak desktop] duration in
        guard let desktop else { return }
        desktop.send(["diagnostic", "ipad_metal_present device=\(desktop.video.device.name) gpu_ms=\(duration)"])
    }
    private var displayLink: CADisplayLink?
    private var refreshMillihertz = 0
    private var lastFrameActivity: CFTimeInterval = 0
    private var contacts = Set<UITouch>()
    private var grab = FiveFingerGrab()
    private var pointerTouch: UITouch?
    private var pointerOrigin = CGPoint.zero
    private var lastPointer: CGPoint?
    private var pendingPress: Task<Void, Never>?

    override class var layerClass: AnyClass { CAMetalLayer.self }
    private var metalLayer: CAMetalLayer { layer as! CAMetalLayer }

    init(desktop: LinuxDesktopProcess) {
        self.desktop = desktop
        let device = desktop.video.device
        super.init(frame: .zero)
        isOpaque = true
        isMultipleTouchEnabled = true
        backgroundColor = .black
        metalLayer.device = device
        metalLayer.pixelFormat = .bgra8Unorm
        metalLayer.framebufferOnly = true
        isAccessibilityElement = true
        accessibilityTraits = [.image, .allowsDirectInteraction]
        accessibilityIdentifier = "native-desktop"
        let mode = desktop.displayMode
        let logical = mode.logicalSize
        accessibilityLabel = "AgenticOS Linux 桌面 \(Int(logical.width))×\(Int(logical.height))，輸出 \(mode.width)×\(mode.height)"
        NotificationCenter.default.addObserver(self, selector: #selector(activated(_:)),
                                               name: UIScene.didActivateNotification, object: nil)
        NotificationCenter.default.addObserver(self, selector: #selector(deactivated(_:)),
                                               name: UIScene.willDeactivateNotification, object: nil)
    }

    required init?(coder: NSCoder) { return nil }

    private var screenRect: CGRect {
        let scale = min(bounds.width / screenSize.width, bounds.height / screenSize.height)
        let width = screenSize.width * scale
        let height = screenSize.height * scale
        return CGRect(x: (bounds.width - width) / 2, y: (bounds.height - height) / 2, width: width, height: height)
    }

    @objc private func activated(_ notification: Notification) {
        guard let scene = notification.object as? UIWindowScene, scene === window?.windowScene else { return }
        presenter.resume()
        refresh()
    }

    @objc private func deactivated(_ notification: Notification) {
        guard let scene = notification.object as? UIWindowScene, scene === window?.windowScene else { return }
        presenter.suspend()
        displayLink?.isPaused = true
    }

    override func didMoveToWindow() {
        super.didMoveToWindow()
        displayLink?.invalidate()
        displayLink = nil
        presenter.suspend()
        guard let screen = window?.windowScene?.screen else {
            finishPointer()
            contacts.removeAll()
            grab = FiveFingerGrab()
            desktop.onUpdate = nil
            return
        }
        let rate = Float(screen.maximumFramesPerSecond)
        if rate > 0 {
            reportRefresh(Int(rate) * 1000)
            let link = screen.displayLink(withTarget: self, selector: #selector(displayTick(_:)))
            link?.preferredFrameRateRange = CAFrameRateRange(minimum: rate, maximum: rate, preferred: rate)
            link?.add(to: .main, forMode: .common)
            displayLink = link
        }
        desktop.onUpdate = { [weak self] in self?.onTick?() }
        desktop.video.updates.setEventHandler { [weak self] in self?.refresh() }
        if window?.windowScene?.activationState == .foregroundActive { presenter.resume() }
        onTick?()
        refresh()
    }

    private func reportRefresh(_ millihertz: Int) {
        guard millihertz > 0, millihertz != refreshMillihertz else { return }
        refreshMillihertz = millihertz
        presenter.refreshPeriod = 1000.0 / Double(millihertz)
        desktop.send(["display-refresh", millihertz])
    }

    @objc private func displayTick(_ link: CADisplayLink) {
        let period = link.targetTimestamp - link.timestamp
        if period > 0, period < 1 {
            reportRefresh(Int((1 / period).rounded()) * 1000)
        }
        link.isPaused = CACurrentMediaTime() - lastFrameActivity > 0.25
    }

    override func layoutSubviews() {
        super.layoutSubviews()
        let scale = desktopPixelScale
        if metalLayer.contentsScale != scale { metalLayer.contentsScale = scale }
        let size = CGSize(width: (bounds.width * scale).rounded(), height: (bounds.height * scale).rounded())
        if size != metalLayer.drawableSize {
            metalLayer.drawableSize = size
            presenter.invalidate()
        } else {
            presenter.drawLatest()
        }
    }

    private func refresh() {
        guard window?.windowScene?.activationState == .foregroundActive else { return }
        lastFrameActivity = CACurrentMediaTime()
        displayLink?.isPaused = false
        presenter.drawLatest()
    }

    private func sendPointer(_ position: CGPoint, down: Bool) {
        let area = screenRect
        guard area.width > 0, area.height > 0 else { return }
        let x = Int((position.x - area.minX) * screenSize.width / area.width)
        let y = Int((position.y - area.minY) * screenSize.height / area.height)
        desktop.send(["pointer", x, y, down])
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
        let wasEmpty = contacts.isEmpty
        contacts.formUnion(touches)
        guard wasEmpty, contacts.count == 1, let touch = touches.first else {
            finishPointer()
            updateGrab()
            return
        }
        pointerTouch = touch
        pointerOrigin = touch.location(in: self)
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
        if let touch = pointerTouch, touches.contains(touch) { finishPointer(at: touch.location(in: self)) }
        contacts.subtract(touches)
        if contacts.isEmpty { grab = FiveFingerGrab() }
        else { updateGrab() }
    }

    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) {
        if let touch = pointerTouch, touches.contains(touch) { finishPointer() }
        contacts.subtract(touches)
        if contacts.isEmpty { grab = FiveFingerGrab() }
        else { updateGrab() }
    }
}
#endif
