#if os(macOS) || (os(iOS) && !targetEnvironment(simulator))
import CryptoKit
import Darwin
import Foundation
import Metal
import Observation
#if os(macOS)
import AppKit
#elseif os(iOS)
import UIKit
#endif

@MainActor @Observable
final class DesktopVolumes {
    @Observable final class Grant: Identifiable {
        let id: UUID
        let url: URL
        let scoped: Bool
        var mountPath = ""
        var disconnecting = false
        @ObservationIgnored var watcher: DispatchSourceFileSystemObject?
        init(_ url: URL, id: UUID = UUID()) {
            self.id = id
            self.url = url
            scoped = url.startAccessingSecurityScopedResource()
        }
        deinit {
            watcher?.cancel()
            if scoped { url.stopAccessingSecurityScopedResource() }
        }
    }

    private(set) var grants = [Grant]()
    var error: String?
    var available = [URL]()

    private struct Approval: Codable {
        let bookmark: Data
        let volumeID: String?
    }
    private let approvalsFile: URL
    private var approvals: [UUID: Approval]

    init(directory: URL) {
        approvalsFile = directory.appendingPathComponent("external-folders.plist")
        approvals = (try? PropertyListDecoder().decode([UUID: Approval].self, from: Data(contentsOf: approvalsFile))) ?? [:]
    }

    private func saveApprovals() {
        do {
            try PropertyListEncoder().encode(approvals).write(to: approvalsFile, options: .atomic)
        } catch { self.error = error.localizedDescription }
    }

    private func remember(_ grant: Grant) {
        do {
            #if os(macOS)
            let options: URL.BookmarkCreationOptions = .withSecurityScope
            #else
            let options: URL.BookmarkCreationOptions = .minimalBookmark
            #endif
            let bookmark = try grant.url.bookmarkData(options: options, includingResourceValuesForKeys: [.volumeUUIDStringKey],
                                                      relativeTo: nil)
            let volumeID = try? grant.url.resourceValues(forKeys: [.volumeUUIDStringKey]).volumeUUIDString
            approvals[grant.id] = Approval(bookmark: bookmark, volumeID: volumeID)
            saveApprovals()
        } catch { self.error = error.localizedDescription }
    }

    func reconnect(to desktop: LinuxDesktopProcess, mountedAt root: URL? = nil) {
        refresh()
        for (id, approval) in approvals where !grants.contains(where: { $0.id == id }) {
            var stale = false
            #if os(macOS)
            let options: URL.BookmarkResolutionOptions = [.withSecurityScope, .withoutUI, .withoutMounting]
            #else
            let options: URL.BookmarkResolutionOptions = [.withoutUI]
            #endif
            guard let url = try? URL(resolvingBookmarkData: approval.bookmark, options: options,
                                     relativeTo: nil, bookmarkDataIsStale: &stale) else { continue }
            if let root, !url.standardizedFileURL.pathComponents.starts(with: root.standardizedFileURL.pathComponents) { continue }
            let grant = Grant(url, id: id)
            guard let info = try? url.resourceValues(forKeys: [.isDirectoryKey, .volumeUUIDStringKey]),
                  info.isDirectory == true, approval.volumeID == nil || approval.volumeID == info.volumeUUIDString else { continue }
            attach(grant, to: desktop)
        }
    }

    func refresh() {
        #if os(macOS)
        let keys: Set<URLResourceKey> = [.volumeIsInternalKey, .volumeIsLocalKey, .volumeIsBrowsableKey]
        let mounted = FileManager.default.mountedVolumeURLs(includingResourceValuesForKeys: Array(keys),
                                                           options: [.skipHiddenVolumes]) ?? []
        available = mounted.filter {
            guard let info = try? $0.resourceValues(forKeys: keys) else { return false }
            return info.volumeIsLocal == true && info.volumeIsInternal == false && info.volumeIsBrowsable != false
        }.sorted { $0.lastPathComponent.localizedStandardCompare($1.lastPathComponent) == .orderedAscending }
        #endif
    }

    func attach(_ url: URL, to desktop: LinuxDesktopProcess) {
        attach(Grant(url), to: desktop)
    }

    private func attach(_ grant: Grant, to desktop: LinuxDesktopProcess) {
        let url = grant.url
        guard !grants.contains(where: { $0.url.standardizedFileURL == url.standardizedFileURL }) else { return }
        guard desktop.send(["mount-folder", grant.id.uuidString, url.path, url.lastPathComponent]) else {
            error = CocoaError(.fileReadUnknown).localizedDescription
            return
        }
        error = nil
        grants.append(grant)
        let fd = open(url.path, O_EVTONLY | O_CLOEXEC)
        if fd >= 0 {
            let source = DispatchSource.makeFileSystemObjectSource(fileDescriptor: fd, eventMask: [.revoke, .delete, .rename],
                                                                   queue: .main)
            source.setEventHandler { [weak self, weak desktop, weak grant] in
                guard let desktop, let grant else { return }
                self?.detach(grant, from: desktop)
            }
            source.setCancelHandler { Darwin.close(fd) }
            grant.watcher = source
            source.activate()
        }
    }

    func detach(_ grant: Grant, from desktop: LinuxDesktopProcess, forget: Bool = false) {
        guard !grant.disconnecting else { return }
        if desktop.send(["unmount-folder", grant.id.uuidString]) {
            grant.disconnecting = true
            if forget { approvals.removeValue(forKey: grant.id); saveApprovals() }
        } else {
            error = CocoaError(.fileWriteUnknown).localizedDescription
        }
    }

    func receive(_ text: String) {
        guard let reply = try? JSONDecoder().decode([String].self, from: Data(text.utf8)),
              reply.count == 3, let index = grants.firstIndex(where: { $0.id.uuidString == reply[0] }) else { return }
        if reply[1].isEmpty {
            grants.remove(at: index)
            if !reply[2].isEmpty { error = reply[2] }
        } else {
            grants[index].mountPath = reply[1]
            remember(grants[index])
        }
    }

    func endSession() { grants.removeAll() }
}

enum AppResolution: String, CaseIterable {
    case automatic, uhd = "2160p", qhd = "1440p", fullHD = "1080p", hd = "720p"

    var fixedMode: DesktopDisplayMode? {
        switch self {
        case .automatic: nil
        case .uhd: DesktopDisplayMode(width: 3840, height: 2160)
        case .qhd: DesktopDisplayMode(width: 2560, height: 1440)
        case .fullHD: DesktopDisplayMode(width: 1920, height: 1080)
        case .hd: DesktopDisplayMode(width: 1280, height: 720)
        }
    }
}

struct DesktopDisplayMode: Equatable {
    let width: Int
    let height: Int

    static let fallback = DesktopDisplayMode(width: Int(AOS_DESKTOP_WIDTH), height: Int(AOS_DESKTOP_HEIGHT))
    var size: CGSize { CGSize(width: width, height: height) }
    var byteCount: Int { width * height * 4 }
    var logicalSize: CGSize {
        let output = desktop_output(UInt32(width), UInt32(height), 0, false)
        return CGSize(width: Int(output.logical_width), height: Int(output.logical_height))
    }

    init(width: Int, height: Int) {
        self.width = width
        self.height = height
    }

    init(points: CGSize, scale: CGFloat) {
        let width = (points.width * scale).rounded()
        let height = (points.height * scale).rounded()
        guard width.isFinite, height.isFinite, width > 0, height > 0 else {
            self = Self.fallback
            return
        }
        let boundedWidth = min(width, height * CGFloat(DESKTOP_MAX_WIDTH) / 600)
        let boundedHeight = min(height, width * CGFloat(DESKTOP_MAX_HEIGHT) / 800)
        let minimum = max(1, 800 / boundedWidth, 600 / boundedHeight)
        let maxEdge = CGFloat(AOS_PANEL_MAX_EDGE)
        let maximum = min(maxEdge / boundedWidth, maxEdge / boundedHeight,
                          sqrt(CGFloat(AOS_PANEL_MAX_PIXELS) / boundedWidth / boundedHeight))
        let factor = min(minimum, maximum)
        let fittedWidth = Int((boundedWidth * factor).rounded(.down))
        let fittedHeight = Int((boundedHeight * factor).rounded(.down))
        self.init(width: max(fittedWidth, 800), height: max(fittedHeight, 600))
    }
}

// 客體處理大張快照時可能暫停讀取。主執行緒不可等候管線空間，
// 且部分寫入後必須先完成該筆 JSON，才可傳送下一筆事件。
@MainActor
final class DesktopControlPipe {
    let pipe = Pipe()
    private var pending = Data()
    // 從佇列開頭到最後一筆套件結尾的剩餘長度。後續控制訊息另有固定預算。
    private var packageEnd = 0
    private var retry: Task<Void, Never>?
    private var closed = false

    init() throws {
        let fd = pipe.fileHandleForWriting.fileDescriptor
        let flags = fcntl(fd, F_GETFL)
        guard flags >= 0, fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0,
              fcntl(fd, F_SETNOSIGPIPE, 1) == 0 else {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(errno))
        }
    }

    func close() {
        guard !closed else { return }
        closed = true
        retry?.cancel()
        retry = nil
        pending = Data()
        packageEnd = 0
        try? pipe.fileHandleForWriting.close()
    }

    // 套件本身就是 UTF-8。只編碼短標頭，正文可以包含換行及任意 JSON 字串。
    func sendPackage(_ text: String, language: String) -> Bool {
        let size = text.utf8.count
        guard size > 0, size <= LinuxDesktopProcess.packageLimit,
              var frame = try? JSONSerialization.data(withJSONObject: ["app-import", size, language]) else { return false }
        frame.reserveCapacity(frame.count + 1 + size)
        frame.append(10)
        frame.append(contentsOf: text.utf8)
        return send(frame, package: true)
    }

    func send(_ data: Data, package: Bool = false) -> Bool {
        let extra = LinuxDesktopProcess.packageLimit
        let limit = 4 * 1024 * 1024 + (package ? extra : min(packageEnd, extra))
        guard !closed, pending.count + data.count <= limit else { return false }
        if pending.isEmpty { pending = data } else { pending.append(data) }
        if package { packageEnd = pending.count }
        return retry != nil || flush()
    }

    private func flush() -> Bool {
        let fd = pipe.fileHandleForWriting.fileDescriptor
        while !pending.isEmpty {
            let n = pending.withUnsafeBytes { Darwin.write(fd, $0.baseAddress, $0.count) }
            if n > 0 {
                pending.removeFirst(n)
                packageEnd = max(0, packageEnd - n)
                continue
            }
            if n < 0 && errno == EINTR { continue }
            guard n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) else {
                close()
                return false
            }
            retry = Task { [weak self] in
                do { try await Task.sleep(for: .milliseconds(5)) } catch { return }
                guard let self, !closed else { return }
                retry = nil
                _ = flush()
            }
            break
        }
        return true
    }
}

@MainActor @Observable
final class FrameCounterVisibility {
    var visible = false
    var displayVisible = true
    var points = [DesktopFramePoint]()
}

// 與 /proc/agenticos-framebuffer 保留相同欄名。跨程序回傳時只解碼這些數字。
struct DesktopFrameSample: Codable {
    let width, height: Int
    let published, presented, published_1s, presented_1s: UInt64
    let p95_ms, longest_ms: Double
    // 舊版桌面沒有 GPU 指令耗時。無樣本與指令失敗分別計數。
    let gpu_samples_1s, gpu_p95_us, gpu_max_us: UInt32?
    let gpu_failures: UInt64?
    let framebuffer_bytes, metal_allocated_bytes: Int
    // 未掛接 Metal 圖層或查詢舊版桌面時，省略輸出尺寸與縮減次數。
    let drawable_width, drawable_height: Int?
    let drawable_trims: UInt64?
    // 舊版即時查詢沒有列距、槽數及同步路徑，保留其原有欄位。
    let framebuffer_slots, framebuffer_row_bytes: Int?
    let framebuffer_active_bytes, framebuffer_trims, framebuffer_expansions: UInt64?
    let metal_snapshots, cpu_snapshots, fifo_presented, fifo_waits: UInt64?
    let direct_panel_regions, direct_panel_bytes: UInt64?
    let direct_panel_batches, direct_panel_batch_bytes: UInt64?
    let fifo_depth, fifo_peak: UInt32?
    let app_footprint_bytes: UInt64?
    // 舊版桌面沒有快照統計，查詢時仍可解碼原有的畫格資料。
    let webview_buffers, webview_buffer_bytes, webview_metal_bytes: Int?
    let webview_packed_count, webview_packed_bytes, webview_original_bytes, webview_reused_bytes: Int?
    let webview_metal_frames: UInt64?
    let webview_gpu_samples_1s, webview_gpu_p95_us, webview_gpu_max_us: UInt32?
    let webview_gpu_failures: UInt64?
    let webview_frames: UInt64?
    let webview_row_frames: UInt64?
    let webview_payload_bytes: UInt64?
    let webview_full_bytes: UInt64?

    var fields: [String: Any]? {
        guard let data = try? JSONEncoder().encode(self) else { return nil }
        return try? JSONSerialization.jsonObject(with: data) as? [String: Any]
    }

    static func footprint() -> UInt64? {
        var info = task_vm_info_data_t()
        var count = mach_msg_type_number_t(MemoryLayout.size(ofValue: info) / MemoryLayout<integer_t>.size)
        let result = withUnsafeMutablePointer(to: &info) { pointer in
            pointer.withMemoryRebound(to: integer_t.self, capacity: Int(count)) {
                task_info(mach_task_self_, task_flavor_t(TASK_VM_INFO), $0, &count)
            }
        }
        return result == KERN_SUCCESS ? info.phys_footprint : nil
    }
}

@MainActor
final class LinuxDesktopProcess {
    let frameCounter = FrameCounterVisibility()
    weak var presenter: AppleDesktopPresenter?

    #if os(iOS)
    private static var batteryClients = 0
    private static var restoreMonitoring = false
    private var batteryObservers: [NSObjectProtocol] = []
    private var lastBattery: String?

    private func reportBattery() {
        guard !batteryObservers.isEmpty else { return }
        let device = UIDevice.current
        let level = device.batteryLevel
        let status: String
        switch device.batteryState {
        case .charging: status = "C"
        case .full: status = "F"
        case .unplugged: status = "D"
        default: status = "U"
        }
        let value = (0...1).contains(level) ? "\(status):\(Int((level * 100).rounded()))" : "unavailable"
        if lastBattery != value, send(["frame", String(UnicodeScalar(UInt8(HOST_BATTERY_FRAME))), value]) {
            lastBattery = value
        }
    }

    private func startBatteryUpdates() {
        guard batteryObservers.isEmpty else { return }
        if Self.batteryClients == 0 {
            Self.restoreMonitoring = UIDevice.current.isBatteryMonitoringEnabled
            UIDevice.current.isBatteryMonitoringEnabled = true
        }
        Self.batteryClients += 1
        let names = [UIDevice.batteryLevelDidChangeNotification, UIDevice.batteryStateDidChangeNotification,
                     UIApplication.didBecomeActiveNotification]
        batteryObservers = names.map { name in
            NotificationCenter.default.addObserver(forName: name, object: nil, queue: .main) { [weak self] _ in
                Task { @MainActor [weak self] in self?.reportBattery() }
            }
        }
        reportBattery()
    }

    private func stopBatteryUpdates() {
        guard !batteryObservers.isEmpty else { return }
        for token in batteryObservers { NotificationCenter.default.removeObserver(token) }
        batteryObservers.removeAll()
        Self.batteryClients -= 1
        if Self.batteryClients == 0 {
            UIDevice.current.isBatteryMonitoringEnabled = Self.restoreMonitoring
        }
    }
    #endif

    func frameSample() -> DesktopFrameSample {
        let stats = aos_metal_frame_stats(video.queue)
        let (web, webGPU) = webViewHost.snapshotUsage.sample()
        let output = presenter?.drawableSize
        return DesktopFrameSample(width: displayMode.width, height: displayMode.height,
                                  published: stats.published, presented: stats.presented,
                                  published_1s: stats.published_1s, presented_1s: stats.presented_1s,
                                  p95_ms: stats.p95_ms, longest_ms: stats.longest_ms,
                                  gpu_samples_1s: stats.gpu_samples_1s, gpu_p95_us: stats.gpu_p95_us,
                                  gpu_max_us: stats.gpu_max_us, gpu_failures: stats.gpu_failures,
                                  framebuffer_bytes: video.storageBytes, metal_allocated_bytes: video.device.currentAllocatedSize,
                                  drawable_width: output.map { Int($0.width) }, drawable_height: output.map { Int($0.height) },
                                  drawable_trims: presenter?.drawableTrims,
                                  framebuffer_slots: Int(AOS_METAL_FRAME_SLOTS), framebuffer_row_bytes: video.rowBytes,
                                  framebuffer_active_bytes: stats.framebuffer_active_bytes,
                                  framebuffer_trims: stats.framebuffer_trims, framebuffer_expansions: stats.framebuffer_expansions,
                                  metal_snapshots: stats.metal_snapshots, cpu_snapshots: stats.cpu_snapshots,
                                  fifo_presented: stats.fifo_presented, fifo_waits: stats.fifo_waits,
                                  direct_panel_regions: stats.direct_panel_regions, direct_panel_bytes: stats.direct_panel_bytes,
                                  direct_panel_batches: stats.direct_panel_batches, direct_panel_batch_bytes: stats.direct_panel_batch_bytes,
                                  fifo_depth: stats.fifo_depth, fifo_peak: stats.fifo_peak,
                                  app_footprint_bytes: DesktopFrameSample.footprint(),
                                  webview_buffers: web.buffers, webview_buffer_bytes: web.bytes,
                                  webview_metal_bytes: web.metalBytes,
                                  webview_packed_count: web.packedCount, webview_packed_bytes: web.packedBytes,
                                  webview_original_bytes: web.originalBytes, webview_reused_bytes: web.reusedBytes,
                                  webview_metal_frames: web.metalFrames,
                                  webview_gpu_samples_1s: webGPU.count, webview_gpu_p95_us: webGPU.p95_us,
                                  webview_gpu_max_us: webGPU.max_us, webview_gpu_failures: web.metalFailures,
                                  webview_frames: web.frames, webview_row_frames: web.rowFrames,
                                  webview_payload_bytes: web.payloadBytes, webview_full_bytes: web.fullBytes)
    }

    let volumes: DesktopVolumes
    private let control: DesktopControlPipe
    private let output = Pipe()
    private let videoSwitch = AppleFrameSwitch()
    private let webViewHost = GuestWebViewHost()
    private(set) var video: AppleMetalFrames
    var onUpdate: (() -> Void)?
    let log: URL
    private(set) var displayMode: DesktopDisplayMode
    var onDisplayModeChanged: (() -> Void)?
    let tracksWindow: Bool
    private var resizeSupported = false
    private var desktopReady = false
    private var requestedMode: DesktopDisplayMode?
    private var pendingMode: DesktopDisplayMode?
    private var resizeTask: Task<Void, Never>?
    private var messages = Data()
    private(set) lazy var agentTools = GuestAgentTools(
        display: AppleDisplayTools(defaults: .standard),
        frameStatistics: { [weak self] in self?.frameSample().fields }
    ) { [weak self] payload in
        self?.send(["app-library", Int(GuestAgentTools.frame), payload, ""]) == true
    }
    private(set) var exitStatus: Int32?
    var onExit: ((Int32) -> Void)?

    init(installation: DesktopInstallation, resources: URL, displayMode: DesktopDisplayMode, tracksWindow: Bool = false) throws {
        control = try DesktopControlPipe()
        volumes = DesktopVolumes(directory: installation.directory)
        self.displayMode = displayMode
        self.tracksWindow = tracksWindow
        log = installation.directory.appending(path: "desktop.log")
        FileManager.default.createFile(atPath: log.path, contents: nil)
        guard let video = AppleMetalFrames(mode: displayMode) else {
            throw NSError(domain: "AgenticOS.Metal", code: 1,
                          userInfo: [NSLocalizedDescriptionKey: "無法建立 Metal 桌面顯示。"])
        }
        self.video = video
        let diagnostics = try FileHandle(forWritingTo: log)
        try diagnostics.truncate(atOffset: 0)
        output.fileHandleForReading.readabilityHandler = { [weak self] handle in
            let bytes = handle.availableData
            if bytes.isEmpty { handle.readabilityHandler = nil }
            Task { @MainActor in
                self?.messages.append(bytes)
                self?.onUpdate?()
            }
        }
        let embedded = EmbeddedLinuxResources(resources)
        let source = control.pipe.fileHandleForReading
        let sink = output.fileHandleForWriting
        let root = installation.guestRoot.path
        let profile = installation.directory.path
        let videoSwitch = videoSwitch
        let webViewHost = webViewHost
        let wallpaperMailbox = webViewHost.wallpaperMailbox
        Task.detached(priority: .userInitiated) { [weak self] in
            let context = Unmanaged.passUnretained(videoSwitch).toOpaque()
            let status = aos_metal_run(embedded.home?.path, embedded.modules.path, embedded.engine.path, root, profile,
                                      source.fileDescriptor, sink.fileDescriptor, diagnostics.fileDescriptor, video.queue,
                                      context, { context, width, height, owner in
                guard let context, let owner else { return nil }
                let factory = Unmanaged<AppleFrameSwitch>.fromOpaque(context).takeUnretainedValue()
                guard let frames = factory.prepare(width: Int(width), height: Int(height)) else { return nil }
                owner.pointee = Unmanaged.passRetained(frames).toOpaque()
                return frames.queue
            }, { owner in
                if let owner { Unmanaged<AppleMetalFrames>.fromOpaque(owner).release() }
            }, Unmanaged.passUnretained(webViewHost).toOpaque(), { context, fd, video, width, height, fill, delta, share in
                guard let context else { Darwin.close(fd); return }
                let host = Unmanaged<GuestWebViewHost>.fromOpaque(context).takeUnretainedValue()
                if let video {
                    let path = FileManager.default.string(withFileSystemRepresentation: video, length: strlen(video))
                    Task { @MainActor in
                        host.openWallpaper(fd, path: path, width: Int(width), height: Int(height),
                                           fill: fill, delta: delta, share: share)
                    }
                } else {
                    Task { @MainActor in host.open(fd) }
                }
            }, wallpaperMailbox?.handle)
            withExtendedLifetime(videoSwitch) {}
            withExtendedLifetime(webViewHost) {}
            try? source.close()
            try? sink.close()
            try? diagnostics.close()
            await MainActor.run { [weak self] in self?.didExit(status) }
        }
    }

    func close() {
        resizeTask?.cancel()
        #if os(iOS)
        stopBatteryUpdates()
        #endif
        agentTools.close()
        webViewHost.close()
        control.close()
    }

    func setWebViewContainer(_ container: GuestWebViewContainer?) {
        webViewHost.container = container
    }

    func setDisplayRefresh(_ millihertz: Int) {
        webViewHost.setRefreshRate(millihertz)
        send(["display-refresh", millihertz])
    }

    private func didExit(_ status: Int32) {
        volumes.endSession()
        exitStatus = status
        close()
        onExit?(status)
    }

    nonisolated static let packageLimit = 64 * 1024 * 1024

    // 由桌面檔案選擇器與本機測試共用。讀到上限後再多檢查一個位元組。
    nonisolated static func readPackage(_ url: URL, expectedSHA256: String? = nil) throws -> String {
        let file = try FileHandle(forReadingFrom: url)
        defer { try? file.close() }
        guard let bytes = try file.read(upToCount: packageLimit + 1), bytes.count <= packageLimit else {
            throw CocoaError(.fileReadCorruptFile)
        }
        if let expectedSHA256 {
            let actual = SHA256.hash(data: bytes).map { String(format: "%02x", $0) }.joined()
            guard actual == expectedSHA256 else { throw CocoaError(.fileReadCorruptFile) }
        }
        guard let manifest = String(data: bytes, encoding: .utf8) else {
            throw CocoaError(.fileReadCorruptFile)
        }
        return manifest
    }

    @discardableResult
    func send(_ values: [Any]) -> Bool {
        guard exitStatus == nil else { return false }
        if values.count == 4, values[0] as? String == "app-library", values[1] as? Int == 15,
           let text = values[2] as? String, let language = values[3] as? String {
            return control.sendPackage(text, language: language)
        }
        guard var data = try? JSONSerialization.data(withJSONObject: values) else { return false }
        data.append(10)
        return control.send(data)
    }

    func setDisplayVisible(_ visible: Bool) {
        webViewHost.setVisible(visible)
        guard visible != frameCounter.displayVisible else { return }
        if send(["frame", String(UnicodeScalar(UInt8(HOST_DISPLAY_VISIBILITY_FRAME))), visible ? "visible" : "hidden"]) {
            frameCounter.displayVisible = visible
        }
    }

    func sendPointer(x: CGFloat, y: CGFloat, down: Bool, secondary: Bool) {
        guard exitStatus == nil, x.isFinite, y.isFinite else { return }
        // 拖曳時每個取樣都會走這條路。直接編碼固定欄位並保留座標精度與事件順序。
        let line = "[\"pointer-unit\",\(Double(x)),\(Double(y)),\(down),\(secondary)]\n"
        _ = control.send(Data(line.utf8))
    }

    func viewportChanged(points: CGSize, scale: CGFloat) {
        guard tracksWindow, points.width > 0, points.height > 0 else { return }
        let mode = DesktopDisplayMode(points: points, scale: scale)
        guard requestedMode != mode else { return }
        requestedMode = mode
        scheduleResize()
    }

    private func scheduleResize() {
        resizeTask?.cancel()
        guard desktopReady, resizeSupported, exitStatus == nil, pendingMode == nil,
              let requestedMode, requestedMode != displayMode else { return }
        // 視窗大小連續變化時沿用當前畫面，停止拖曳後才交換 framebuffer。
        resizeTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(120))
            guard !Task.isCancelled, let self else { return }
            if send(["display-mode", requestedMode.width, requestedMode.height]) {
                pendingMode = requestedMode
            }
        }
    }

    private func finishResize(applied: Bool) {
        guard let pendingMode else { return }
        self.pendingMode = nil
        let prepared = videoSwitch.takePrepared()
        if applied, let prepared {
            video = prepared
            displayMode = pendingMode
            onDisplayModeChanged?()
        }
        if requestedMode != pendingMode { scheduleResize() }
    }

    func drainFrames() -> [(UInt8, String)] {
        var frames: [(UInt8, String)] = []
        while messages.count >= 5 {
            let header = Array(messages.prefix(5))
            if header[0] != 0xa5 || header[1] != 0x5a {
                messages.removeFirst()
                continue
            }
            var size = Int(header[3]) | Int(header[4]) << 8
            var offset = 5
            if header[2] == 15 && size == 65535 {
                guard messages.count >= 9 else { break }
                size = messages.dropFirst(5).prefix(4).reversed().reduce(0) { $0 << 8 | Int($1) }
                guard size <= Self.packageLimit else { messages.removeAll(); break }
                offset = 9
            }
            guard messages.count >= offset + size else { break }
            let text = String(decoding: messages.dropFirst(offset).prefix(size), as: UTF8.self)
            messages.removeFirst(offset + size)
            switch header[2] {
            case GuestAgentTools.frame:
                agentTools.receive(text)
            case UInt8(HOST_VOLUME_REPLY_FRAME):
                volumes.receive(text)
            case 0x80:
                resizeSupported = true
                scheduleResize()
            case 0x81:
                finishResize(applied: text == "applied")
            case 94:
                if !desktopReady { volumes.reconnect(to: self) }
                #if os(iOS)
                startBatteryUpdates()
                #endif
                desktopReady = true
                scheduleResize()
                frames.append((header[2], text))
            default:
                frames.append((header[2], text))
            }
        }
        return frames
    }

}

struct EmbeddedLinuxResources {
    let home: URL?
    let modules: URL
    let engine: URL

    init(_ resources: URL) {
        #if os(macOS)
        home = nil
        modules = resources
        engine = resources.appending(path: "unicorn/lib/libunicorn.2.dylib")
        #else
        let app = resources.deletingLastPathComponent()
        home = app.appending(path: "python", directoryHint: .isDirectory)
        modules = app.appending(path: "LinuxUserland", directoryHint: .isDirectory)
        engine = app.appending(path: "Frameworks/Unicorn.framework", directoryHint: .isDirectory)
        #endif
    }
}
#endif
