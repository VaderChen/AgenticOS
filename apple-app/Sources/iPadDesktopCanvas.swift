#if os(iOS) && !targetEnvironment(simulator)
import SwiftUI
import UIKit
import Metal

final class iPadMetalFrames: @unchecked Sendable {
    let device: MTLDevice
    let textures: [MTLTexture]
    let queue: OpaquePointer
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
        self.device = device
        self.queue = queue
        storage = buffers
        textures = views
    }

    deinit { aos_ipad_frames_destroy(queue) }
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

@MainActor
final class iPadDesktopCanvas: UIView {
    var onTick: (() -> Void)?
    var onGrab: (() -> Void)?
    private let desktop: LinuxDesktopProcess
    private var screenSize: CGSize { desktop.displayMode.size }
    private let commands: MTLCommandQueue?
    private let pipeline: MTLRenderPipelineState?
    private var submitted: UInt64 = 0
    private var drawing = false
    private var needsRedraw = true
    private var recordedGPU = false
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
        commands = device.makeCommandQueue()
        let shaders = device.makeDefaultLibrary()
        let descriptor = MTLRenderPipelineDescriptor()
        descriptor.vertexFunction = shaders?.makeFunction(name: "desktop_vertex")
        descriptor.fragmentFunction = shaders?.makeFunction(name: "desktop_fragment")
        descriptor.colorAttachments[0].pixelFormat = .bgra8Unorm
        pipeline = try? device.makeRenderPipelineState(descriptor: descriptor)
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
        NotificationCenter.default.addObserver(self, selector: #selector(refresh),
                                               name: UIApplication.didBecomeActiveNotification, object: nil)
    }

    required init?(coder: NSCoder) { return nil }

    private var screenRect: CGRect {
        let scale = min(bounds.width / screenSize.width, bounds.height / screenSize.height)
        let width = screenSize.width * scale
        let height = screenSize.height * scale
        return CGRect(x: (bounds.width - width) / 2, y: (bounds.height - height) / 2, width: width, height: height)
    }

    override func didMoveToWindow() {
        super.didMoveToWindow()
        displayLink?.invalidate()
        displayLink = nil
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
        desktop.onUpdate = { [weak self] in self?.refresh() }
        refresh()
    }

    private func reportRefresh(_ millihertz: Int) {
        guard millihertz > 0, millihertz != refreshMillihertz else { return }
        refreshMillihertz = millihertz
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
        let scale = traitCollection.displayScale
        let size = CGSize(width: (bounds.width * scale).rounded(), height: (bounds.height * scale).rounded())
        if size != metalLayer.drawableSize {
            metalLayer.drawableSize = size
            needsRedraw = true
        }
        drawLatest()
    }

    @objc private func refresh() {
        onTick?()
        lastFrameActivity = CACurrentMediaTime()
        displayLink?.isPaused = false
        drawLatest()
    }

    private func drawLatest() {
        guard !drawing, window != nil, UIApplication.shared.applicationState == .active,
              bounds.width > 0, bounds.height > 0,
              metalLayer.drawableSize.width > 0, metalLayer.drawableSize.height > 0,
              let pipeline, let commands else { return }
        let video = desktop.video
        var sequence: UInt64 = 0
        let slot = aos_ipad_frame_acquire(video.queue, needsRedraw ? 0 : submitted, &sequence)
        guard slot >= 0 else { return }
        var committed = false
        defer { if !committed { aos_ipad_frame_release(video.queue, slot) } }
        guard let drawable = metalLayer.nextDrawable(), let command = commands.makeCommandBuffer() else { return }
        let pass = MTLRenderPassDescriptor()
        pass.colorAttachments[0].texture = drawable.texture
        pass.colorAttachments[0].loadAction = .clear
        pass.colorAttachments[0].storeAction = .store
        pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1)
        guard let encoder = command.makeRenderCommandEncoder(descriptor: pass) else { return }
        let rect = screenRect
        let sx = Double(drawable.texture.width) / bounds.width
        let sy = Double(drawable.texture.height) / bounds.height
        encoder.setViewport(MTLViewport(originX: rect.minX * sx, originY: rect.minY * sy,
                                        width: rect.width * sx, height: rect.height * sy, znear: 0, zfar: 1))
        encoder.setRenderPipelineState(pipeline)
        encoder.setFragmentTexture(video.textures[Int(slot)], index: 0)
        encoder.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
        encoder.endEncoding()
        drawing = true
        needsRedraw = false
        submitted = sequence
        committed = true
        let frameSequence = sequence
        drawable.addPresentedHandler { [video] shown in
            aos_ipad_frame_presented(video.queue, frameSequence, shown.presentedTime)
        }
        command.present(drawable)
        command.addCompletedHandler { [weak self, video] result in
            let duration = (result.gpuEndTime - result.gpuStartTime) * 1000
            let completed = result.status == .completed
            aos_ipad_frame_release(video.queue, slot)
            Task { @MainActor in
                guard let self else { return }
                self.drawing = false
                if completed && !self.recordedGPU {
                    self.recordedGPU = true
                    self.desktop.send(["diagnostic", "ipad_metal_present device=\(video.device.name) gpu_ms=\(duration)"])
                }
                self.drawLatest()
            }
        }
        command.commit()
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
