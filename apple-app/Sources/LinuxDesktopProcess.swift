#if os(macOS) || (os(iOS) && !targetEnvironment(simulator))
import Darwin
import Foundation

struct DesktopDisplayMode {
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
        let minimum = max(1, 800 / width, 600 / height)
        let maxEdge = CGFloat(AOS_PANEL_MAX_EDGE)
        let maximum = min(maxEdge / width, maxEdge / height, sqrt(CGFloat(AOS_PANEL_MAX_PIXELS) / width / height))
        let factor = min(minimum, maximum)
        let fittedWidth = Int((width * factor).rounded(.down))
        let fittedHeight = Int((height * factor).rounded(.down))
        // 同一比例縮放兩軸，保留客體桌面支援的最小有效畫面。
        self = fittedWidth >= 800 && fittedHeight >= 600
            ? DesktopDisplayMode(width: fittedWidth, height: fittedHeight) : Self.fallback
    }
}

@MainActor
final class LinuxDesktopProcess {
    #if os(macOS)
    private let task = Process()
    #endif
    private let control = Pipe()
    private let output = Pipe()
    #if os(macOS)
    private let frame: URL
    private var framebuffer: Data?
    #else
    let video: iPadMetalFrames
    var onUpdate: (() -> Void)?
    #endif
    let log: URL
    let displayMode: DesktopDisplayMode
    private var messages = Data()
    private(set) var exitStatus: Int32?
    var onExit: ((Int32) -> Void)?

    init(installation: DesktopInstallation, resources: URL, displayMode: DesktopDisplayMode) throws {
        self.displayMode = displayMode
        log = installation.directory.appending(path: "desktop.log")
        FileManager.default.createFile(atPath: log.path, contents: nil)
        #if os(macOS)
        frame = installation.directory.appending(path: "framebuffer.bin")
        if FileManager.default.fileExists(atPath: frame.path) {
            // 舊畫面依然可讀，但只在收到新程序的 desktop-ready 後才顯示。
            framebuffer = try? Data(contentsOf: frame)
        }
        #else
        guard let video = iPadMetalFrames(mode: displayMode) else {
            throw NSError(domain: "AgenticOS.Metal", code: 1,
                          userInfo: [NSLocalizedDescriptionKey: "無法建立 Metal 桌面顯示。"])
        }
        self.video = video
        #endif
        let diagnostics = try FileHandle(forWritingTo: log)
        try diagnostics.truncate(atOffset: 0)
        _ = fcntl(control.fileHandleForWriting.fileDescriptor, F_SETNOSIGPIPE, 1)
        output.fileHandleForReading.readabilityHandler = { [weak self] handle in
            let bytes = handle.availableData
            if bytes.isEmpty { handle.readabilityHandler = nil }
            Task { @MainActor in
                self?.messages.append(bytes)
                #if os(iOS)
                self?.onUpdate?()
                #endif
            }
        }
        #if os(macOS)
        task.executableURL = URL(filePath: "/usr/bin/python3")
        task.arguments = ["-B", resources.appending(path: "linuxarm64.py").path,
                          "--root", installation.guestRoot.path, "--profile", installation.directory.path,
                          "--apple-host", "--width", String(displayMode.width), "--height", String(displayMode.height),
                          "/opt/agenticos/agenticos-desktop", "/var/lib/agenticos/system-volume.img"]
        task.standardInput = control
        task.standardOutput = output
        task.standardError = diagnostics
        task.terminationHandler = { [weak self] process in
            let status = process.terminationStatus
            Task { @MainActor in self?.didExit(status) }
        }
        try task.run()
        #else
        let embedded = EmbeddedLinuxResources(resources)
        let source = control.fileHandleForReading
        let sink = output.fileHandleForWriting
        let root = installation.guestRoot.path
        let profile = installation.directory.path
        Task.detached(priority: .userInitiated) { [weak self] in
            let status = aos_ipad_run(embedded.home.path, embedded.modules.path, embedded.engine.path, root, profile,
                                      source.fileDescriptor, sink.fileDescriptor, diagnostics.fileDescriptor, video.queue)
            try? source.close()
            try? sink.close()
            try? diagnostics.close()
            await MainActor.run { [weak self] in self?.didExit(status) }
        }
        #endif
    }

    func close() {
        try? control.fileHandleForWriting.close()
    }

    private func didExit(_ status: Int32) {
        exitStatus = status
        close()
        onExit?(status)
    }

    @discardableResult
    func send(_ values: [Any]) -> Bool {
        guard exitStatus == nil, var data = try? JSONSerialization.data(withJSONObject: values) else { return false }
        data.append(10)
        do { try control.fileHandleForWriting.write(contentsOf: data) }
        catch { return false }
        return true
    }

    func drainFrames() -> [(UInt8, String)] {
        var frames: [(UInt8, String)] = []
        while messages.count >= 5 {
            let header = Array(messages.prefix(5))
            if header[0] != 0xa5 || header[1] != 0x5a {
                messages.removeFirst()
                continue
            }
            let size = Int(header[3]) | Int(header[4]) << 8
            guard messages.count >= 5 + size else { break }
            let text = String(decoding: messages.dropFirst(5).prefix(size), as: UTF8.self)
            messages.removeFirst(5 + size)
            frames.append((header[2], text))
        }
        return frames
    }

    #if os(macOS)
    func nextFrame(size: Int) -> Data? {
        guard let bytes = try? Data(contentsOf: frame), bytes.count >= size else { return nil }
        let visible = Data(bytes.prefix(size))
        guard visible != framebuffer else { return nil }
        framebuffer = visible
        return visible
    }
    #endif
}

#if os(iOS)
struct EmbeddedLinuxResources {
    let home: URL
    let modules: URL
    let engine: URL

    init(_ resources: URL) {
        let app = resources.deletingLastPathComponent()
        home = app.appending(path: "python", directoryHint: .isDirectory)
        modules = app.appending(path: "LinuxUserland", directoryHint: .isDirectory)
        engine = app.appending(path: "Frameworks/Unicorn.framework", directoryHint: .isDirectory)
    }
}
#endif
#endif
