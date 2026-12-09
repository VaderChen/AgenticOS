import CryptoKit
import Foundation
import Darwin

struct DesktopInstallation {
    struct Manifest: Decodable {
        let format: Int
        let systemID: String
        let systemName: String
        let architecture: String
        let launcher: String
        let version: String
        let linuxToolSHA256: String?
        let desktopSHA256: String?
        let serviceSHA256: String?
        let rootfsSHA256: String?
        let packages: [String]?

        var supportsAppleDesktop: Bool { launcher == "agenticos-desktop" && architecture == "arm64" }
        var supportsLinuxDesktop: Bool { launcher == "linux-arm64-desktop" && architecture == "arm64" }

        var displayDescription: String {
            if launcher == "agenticos-desktop" {
                return "Apple 使用者空間原型 · 原始碼版本 \(version) · \(architecture)"
            }
            if supportsLinuxDesktop { return "Linux 發行版 · \(version) · \(architecture)" }
            return "\(systemName) · \(version) · \(architecture)"
        }
    }

    let directory: URL
    private let bundle: Bundle

    init(directory: URL, bundle: Bundle = .main) {
        self.directory = directory
        self.bundle = bundle
    }

    var volume: URL { directory.appending(path: "system-volume.img") }
    var linuxTool: URL { directory.appending(path: "linux-uname.elf") }
    var guestRoot: URL { directory.appending(path: "linux-root", directoryHint: .isDirectory) }
    var linuxVolume: URL { guestRoot.appending(path: "var/lib/agenticos/system-volume.img") }
    var name: String {
        (try? String(contentsOf: directory.appending(path: "name.txt"), encoding: .utf8)) ?? "AgenticOS"
    }

    private var storedManifest: URL { directory.appending(path: "manifest.json") }

    static func linuxResources(in bundle: Bundle = .main) -> URL? {
        guard let folder = bundle.resourceURL?.appending(path: "Arm64Userland", directoryHint: .isDirectory),
              FileManager.default.fileExists(atPath: folder.appending(path: "linux-release.json").path) else { return nil }
        return folder
    }

    func installed() throws -> Manifest? {
        guard FileManager.default.fileExists(atPath: directory.path) else { return nil }
        let manifest = try readManifest(storedManifest)
        let storage = manifest.supportsLinuxDesktop ? linuxVolume : volume
        guard try storage.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile == true else {
            throw InstallationError.invalidVolume
        }
        try verify(manifest)
        return manifest
    }

    func install(name: String) throws -> Manifest {
        if let manifest = try installed() { return manifest }
        let resources = Self.linuxResources(in: bundle)
        let source = resources?.appending(path: "linux-release.json")
            ?? bundle.url(forResource: "userland-manifest", withExtension: "json")
        guard let manifestURL = source else { throw InstallationError.missingPackage }
        let manifest = try readManifest(manifestURL)
        let manager = FileManager.default
        let parent = directory.deletingLastPathComponent()
        try manager.createDirectory(at: parent, withIntermediateDirectories: true)
        let staged = parent.appending(path: ".userland-\(UUID().uuidString)", directoryHint: .isDirectory)
        try manager.createDirectory(at: staged, withIntermediateDirectories: false)
        defer { try? manager.removeItem(at: staged) }
        let installation = DesktopInstallation(directory: staged, bundle: bundle)

        try manager.copyItem(at: manifestURL, to: installation.storedManifest)
        if let tool = bundle.url(forResource: "linux-uname", withExtension: "elf") {
            try manager.copyItem(at: tool, to: installation.linuxTool)
        }
        if manifest.supportsLinuxDesktop {
            guard let resources else { throw InstallationError.missingPackage }
            try installation.unpack(manifest, from: resources)
        }
        try name.write(to: staged.appending(path: "name.txt"), atomically: true, encoding: .utf8)
        var bytes = Data("AgenticFS-v1\0".utf8)
        bytes.count = 2 << 20
        let storage = manifest.supportsLinuxDesktop ? installation.linuxVolume : installation.volume
        try manager.createDirectory(at: storage.deletingLastPathComponent(), withIntermediateDirectories: true)
        try bytes.write(to: storage, options: .atomic)
        try installation.verify(manifest)
        // 整份安裝一次移入，重開 App 時不會看見只複製一半的使用者空間。
        try manager.moveItem(at: staged, to: directory)
        return manifest
    }

    private func readManifest(_ url: URL) throws -> Manifest {
        let metadata = try JSONDecoder().decode(Manifest.self, from: Data(contentsOf: url))
        guard metadata.format == 1, !metadata.systemID.isEmpty, !metadata.systemName.isEmpty, !metadata.version.isEmpty else {
            throw InstallationError.invalidPackage
        }
        return metadata
    }

    private func verify(_ manifest: Manifest) throws {
        if manifest.supportsLinuxDesktop {
            try verifyFile(guestRoot.appending(path: "opt/agenticos/agenticos-desktop"), hash: manifest.desktopSHA256)
            try verifyFile(guestRoot.appending(path: "opt/agenticos/agenticos"), hash: manifest.serviceSHA256)
        } else {
            try verifyFile(linuxTool, hash: manifest.linuxToolSHA256)
        }
    }

    private func verifyFile(_ file: URL, hash: String?) throws {
        guard let hash, try file.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile == true else {
            throw InstallationError.missingPackage
        }
        let actual = SHA256.hash(data: try Data(contentsOf: file, options: .mappedIfSafe))
            .map { String(format: "%02x", $0) }.joined()
        guard actual == hash else { throw InstallationError.invalidPackage }
    }

    func removeFromWorkspace() throws {
        let values = try directory.resourceValues(forKeys: [.isDirectoryKey, .isSymbolicLinkKey])
        guard values.isDirectory == true, values.isSymbolicLink != true else {
            throw InstallationError.invalidDirectory
        }
        // 兩種桌面執行層各自持有既有的鎖，刪除時同時防止其他 App 程序啟動該環境。
        guard let linuxLock = try lockForRemoval(directory.appending(path: "desktop.lock"), flags: O_RDWR | O_CREAT) else {
            throw InstallationError.invalidDirectory
        }
        defer { close(linuxLock) }
        let prototypeLock = try lockForRemoval(volume, flags: O_RDONLY, allowMissing: true)
        defer { if let prototypeLock { close(prototypeLock) } }
        #if os(macOS)
        try FileManager.default.trashItem(at: directory, resultingItemURL: nil)
        #else
        try FileManager.default.removeItem(at: directory)
        #endif
    }

    private func lockForRemoval(_ path: URL, flags: Int32, allowMissing: Bool = false) throws -> Int32? {
        let fd: Int32 = path.withUnsafeFileSystemRepresentation { representation in
            guard let representation else { errno = EINVAL; return -1 }
            return Darwin.open(representation, flags | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0o600)
        }
        if fd < 0 {
            let code = errno
            if allowMissing, code == ENOENT { return nil }
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(code))
        }
        var info = stat()
        if fstat(fd, &info) != 0 || (info.st_mode & mode_t(S_IFMT)) != mode_t(S_IFREG) {
            close(fd)
            throw InstallationError.invalidDirectory
        }
        if flock(fd, LOCK_EX | LOCK_NB) != 0 {
            let code = errno
            close(fd)
            if code == EWOULDBLOCK { throw InstallationError.running }
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(code))
        }
        return fd
    }

    private func unpack(_ manifest: Manifest, from resources: URL) throws {
        let manager = FileManager.default
        try manager.createDirectory(at: guestRoot, withIntermediateDirectories: true)
        #if os(macOS)
        guard let packages = manifest.packages, !packages.isEmpty,
              packages.allSatisfy({ !$0.contains("/") && $0.hasSuffix(".apk") }) else {
            throw InstallationError.invalidPackage
        }
        let paths = packages.map { resources.appending(path: $0).path }
        let keys = ["--keys-dir", resources.appending(path: "keys", directoryHint: .isDirectory).path]
        let command = resources.appending(path: "extractor/apk")
        try run(command, keys + ["verify"] + paths)
        try run(command, keys + ["extract", "--no-chown", "--destination", guestRoot.path] + paths)
        #elseif !targetEnvironment(simulator)
        let archive = resources.appending(path: "rootfs.tar.gz")
        try verifyFile(archive, hash: manifest.rootfsSHA256)
        let embedded = EmbeddedLinuxResources(resources)
        let status = aos_ipad_unpack(embedded.home.path, embedded.modules.path, embedded.engine.path,
                                     archive.path, guestRoot.path)
        guard status == 0 else { throw InstallationError.extractor("解包程序狀態 \(status)") }
        #else
        throw InstallationError.missingPackage
        #endif
        for path in ["dev/input", "root", "run", "tmp"] {
            try manager.createDirectory(at: guestRoot.appending(path: path), withIntermediateDirectories: true)
        }
    }

    #if os(macOS)
    private func run(_ executable: URL, _ arguments: [String]) throws {
        let process = Process()
        let output = Pipe()
        process.executableURL = executable
        process.arguments = arguments
        process.standardOutput = output
        process.standardError = output
        try process.run()
        let data = output.fileHandleForReading.readDataToEndOfFile()
        process.waitUntilExit()
        guard process.terminationStatus == 0 else {
            throw InstallationError.extractor(String(decoding: data, as: UTF8.self))
        }
    }
    #endif

    private enum InstallationError: LocalizedError {
        case missingPackage, invalidPackage, invalidVolume, invalidDirectory, running, extractor(String)

        var errorDescription: String? {
            switch self {
            case .missingPackage: "找不到 AgenticOS 使用者空間套件。"
            case .invalidPackage: "使用者空間套件格式或校驗值不符。"
            case .invalidVolume: "AgenticFS 資料卷無效。"
            case .invalidDirectory: "安裝目錄或鎖定檔案無效。"
            case .running: "這套環境正在執行，請先關閉桌面再刪除。"
            case .extractor(let message): "ARM64 套件驗證或解包失敗。\n\(message)"
            }
        }
    }
}
