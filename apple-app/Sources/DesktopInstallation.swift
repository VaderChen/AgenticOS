import CryptoKit
import Foundation
import Darwin

struct DesktopInstallation: Sendable {
    struct Manifest: Codable, Sendable {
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
        var supersededOTAArchiveSHA256: String?

        var supportsAppleDesktop: Bool { launcher == "agenticos-desktop" && architecture == "arm64" }
        var supportsLinuxDesktop: Bool { launcher == "linux-arm64-desktop" && architecture == "arm64" }

        func displayDescription(locale: Locale) -> String {
            if launcher == "agenticos-desktop" {
                return String(localized: LocalizedStringResource(
                    "Apple 使用者空間原型 · 原始碼版本 \(version) · \(architecture)", locale: locale))
            }
            if supportsLinuxDesktop {
                return String(localized: LocalizedStringResource("Linux 發行版 · \(version) · \(architecture)", locale: locale))
            }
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

    static let appReleaseVersion: String? = {
        guard let manifest = Bundle.main.url(forResource: "userland-manifest", withExtension: "json") else { return nil }
        return (try? readManifest(manifest))?.version
    }()

    static func linuxResources(in bundle: Bundle = .main) -> URL? {
        guard let folder = bundle.resourceURL?.appending(path: "Arm64Userland", directoryHint: .isDirectory),
              FileManager.default.fileExists(atPath: folder.appending(path: "linux-release.json").path) else { return nil }
        return folder
    }

    func installed(check: (URL, String?) throws -> Void = DesktopInstallation.verifyFile) throws -> Manifest? {
        guard FileManager.default.fileExists(atPath: directory.path) else { return nil }
        let manifest = try Self.readManifest(storedManifest)
        let storage = manifest.supportsLinuxDesktop ? linuxVolume : volume
        guard try storage.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile == true else {
            throw InstallationError.invalidVolume
        }
        try verify(manifest, check: check)
        return manifest
    }

    func install(name: String, iso: URL? = nil) throws -> Manifest {
        if let manifest = try installed() { return manifest }
        let resources = Self.linuxResources(in: bundle)
        let manager = FileManager.default
        let parent = directory.deletingLastPathComponent()
        try manager.createDirectory(at: parent, withIntermediateDirectories: true)
        let staged = parent.appending(path: ".userland-\(UUID().uuidString)", directoryHint: .isDirectory)
        try manager.createDirectory(at: staged, withIntermediateDirectories: false)
        defer { try? manager.removeItem(at: staged) }
        let installation = DesktopInstallation(directory: staged, bundle: bundle)

        let manifest: Manifest
        if let iso {
            #if os(macOS)
            guard let resources else { throw InstallationError.missingPackage }
            manifest = try installation.installISO(iso, resources: resources)
            #else
            throw InstallationError.unsupportedISO
            #endif
            try JSONEncoder().encode(manifest).write(to: installation.storedManifest, options: .atomic)
        } else {
            let source = resources?.appending(path: "linux-release.json")
                ?? bundle.url(forResource: "userland-manifest", withExtension: "json")
            guard let manifestURL = source else { throw InstallationError.missingPackage }
            manifest = try Self.readManifest(manifestURL)
            try manager.copyItem(at: manifestURL, to: installation.storedManifest)
            if manifest.supportsLinuxDesktop {
                guard let resources else { throw InstallationError.missingPackage }
                try installation.unpack(manifest, from: resources)
            }
        }
        if let tool = bundle.url(forResource: "linux-uname", withExtension: "elf") {
            try manager.copyItem(at: tool, to: installation.linuxTool)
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

    private static func readManifest(_ url: URL) throws -> Manifest {
        let metadata = try JSONDecoder().decode(Manifest.self, from: Data(contentsOf: url))
        guard metadata.format == 1, !metadata.systemID.isEmpty, !metadata.systemName.isEmpty, !metadata.version.isEmpty else {
            throw InstallationError.invalidPackage
        }
        return metadata
    }

    private func verify(_ manifest: Manifest, check: (URL, String?) throws -> Void = DesktopInstallation.verifyFile) throws {
        if manifest.supportsLinuxDesktop {
            try check(guestRoot.appending(path: "opt/agenticos/agenticos-desktop"), manifest.desktopSHA256)
            try check(guestRoot.appending(path: "opt/agenticos/agenticos"), manifest.serviceSHA256)
        } else {
            try check(linuxTool, manifest.linuxToolSHA256)
        }
    }

    static func verifyFile(_ file: URL, hash: String?) throws {
        guard let hash, try file.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile == true else {
            throw InstallationError.missingPackage
        }
        let actual = SHA256.hash(data: try Data(contentsOf: file, options: .mappedIfSafe))
            .map { String(format: "%02x", $0) }.joined()
        guard actual == hash else { throw InstallationError.invalidPackage }
    }

    private static func digest(_ file: URL) throws -> String {
        let handle = try FileHandle(forReadingFrom: file)
        defer { try? handle.close() }
        var digest = SHA256()
        while let chunk = try handle.read(upToCount: 1 << 20), !chunk.isEmpty {
            digest.update(data: chunk)
        }
        return digest.finalize().map { String(format: "%02x", $0) }.joined()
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
        try unpackAPKs(packages.map { resources.appending(path: $0) }, resources: resources)
        #elseif !targetEnvironment(simulator)
        let archive = resources.appending(path: "rootfs.tar.gz")
        try Self.verifyFile(archive, hash: manifest.rootfsSHA256)
        let embedded = EmbeddedLinuxResources(resources)
        let status = aos_ipad_unpack(embedded.home?.path, embedded.modules.path, embedded.engine.path,
                                     archive.path, guestRoot.path)
        guard status == 0 else { throw InstallationError.extractor("解包程序狀態 \(status)") }
        #else
        throw InstallationError.missingPackage
        #endif
        for path in ["dev/input", "root", "run", "tmp"] {
            try manager.createDirectory(at: guestRoot.appending(path: path), withIntermediateDirectories: true)
        }
    }

    #if os(macOS) || (os(iOS) && !targetEnvironment(simulator))
    // 同一發行版內的相容層修正，沿用 App 隨附的已驗章桌面套件。
    func refreshBundledDesktop(_ previous: Manifest, resources: URL) throws -> Manifest {
        let bundled = try Self.readManifest(resources.appending(path: "linux-release.json"))
        func revision(_ manifest: Manifest) -> Int? {
            let name = "agenticos-desktop-" + manifest.version.replacingOccurrences(of: " build ", with: ".") + "-r"
            guard let package = manifest.packages?.first(where: { $0.hasPrefix(name) && $0.hasSuffix(".apk") }) else { return nil }
            return Int(package.dropFirst(name.count).dropLast(4))
        }
        guard previous.supportsLinuxDesktop, bundled.supportsLinuxDesktop, previous.systemID == bundled.systemID,
              previous.version == bundled.version, let new = revision(bundled) else { return previous }
        if let old = revision(previous) {
            guard old < new else { return previous }
        } else {
            guard previous.packages == nil, let archive = previous.rootfsSHA256,
                  archive == bundled.supersededOTAArchiveSHA256 else { return previous }
        }
        return try replaceGuestDesktop(expected: previous) { payload in
            try payload.unpack(bundled, from: resources)
            try payload.verify(bundled)
            return bundled
        }
    }

    func applyDesktopUpdate(_ release: DesktopOTA.Release, archive: URL, resources: URL) throws -> Manifest {
        guard let asset = release.apple_userland, let previous = try installed(), previous.supportsLinuxDesktop,
              let sequence = DesktopOTA.sequence(previous.version), sequence < release.sequence else {
            throw InstallationError.invalidPackage
        }
        try Self.verifyFile(archive, hash: asset.sha256)
        return try replaceGuestDesktop(expected: previous) { payload in
            let root = payload.guestRoot
            try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
            #if os(macOS)
            try payload.run(URL(filePath: "/usr/bin/bsdtar"), ["--no-same-owner", "-xzf", archive.path, "-C", root.path])
            #else
            let embedded = EmbeddedLinuxResources(resources)
            guard aos_ipad_unpack(embedded.home?.path, embedded.modules.path, embedded.engine.path,
                                  archive.path, root.path) == 0 else { throw InstallationError.invalidPackage }
            #endif
            let desktop = root.appending(path: "opt/agenticos/agenticos-desktop")
            let service = root.appending(path: "opt/agenticos/agenticos")
            return try Manifest(format: previous.format, systemID: previous.systemID, systemName: previous.systemName,
                                architecture: previous.architecture, launcher: previous.launcher,
                                version: release.version, linuxToolSHA256: nil,
                                desktopSHA256: Self.digest(desktop), serviceSHA256: Self.digest(service),
                                rootfsSHA256: asset.sha256, packages: release.applePackageNames)
        }
    }

    private func replaceGuestDesktop(expected: Manifest, prepare: (DesktopInstallation) throws -> Manifest) throws -> Manifest {
        let manager = FileManager.default
        let parent = directory.deletingLastPathComponent()
        let staged = DesktopInstallation(directory: parent.appending(path: ".desktop-update-" + UUID().uuidString), bundle: bundle)
        let payload = DesktopInstallation(directory: parent.appending(path: ".desktop-payload-" + UUID().uuidString), bundle: bundle)
        defer {
            try? manager.removeItem(at: staged.directory)
            try? manager.removeItem(at: payload.directory)
        }
        let manifest = try prepare(payload)
        guard let lock = try lockForRemoval(directory.appending(path: "desktop.lock"), flags: O_RDWR | O_CREAT)
        else { throw InstallationError.invalidDirectory }
        defer { close(lock) }
        let current = try Self.readManifest(storedManifest)
        guard current.version == expected.version, current.desktopSHA256 == expected.desktopSHA256 else {
            throw InstallationError.invalidPackage
        }
        try manager.copyItem(at: directory, to: staged.directory)
        try Self.mergeDesktopFiles(from: payload.guestRoot, into: staged.guestRoot)
        try JSONEncoder().encode(manifest).write(to: staged.storedManifest, options: .atomic)
        guard try staged.installed()?.desktopSHA256 == manifest.desktopSHA256,
              try Self.digest(staged.linuxVolume) == Self.digest(linuxVolume),
              let stagedLock = try staged.lockForRemoval(staged.directory.appending(path: "desktop.lock"), flags: O_RDWR)
        else { throw InstallationError.invalidPackage }
        defer { close(stagedLock) }
        guard renameatx_np(AT_FDCWD, directory.path, AT_FDCWD, staged.directory.path, UInt32(RENAME_SWAP)) == 0 else {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(errno))
        }
        return manifest
    }

    private static func mergeDesktopFiles(from source: URL, into destination: URL, relative: String = "") throws {
        let manager = FileManager.default
        for entry in try manager.contentsOfDirectory(at: source, includingPropertiesForKeys: [.isDirectoryKey, .isSymbolicLinkKey]) {
            let path = relative + entry.lastPathComponent
            // 每套環境的識別碼與信任設定由客體管理，更新包不得覆蓋。
            if path == "etc/machine-id" || path == "etc/ssl/certs/ca-certificates.crt" ||
                path == "etc/ssl/certs/.agenticos-ca.sha256" { continue }
            let target = destination.appending(path: entry.lastPathComponent)
            let values = try entry.resourceValues(forKeys: [.isDirectoryKey, .isSymbolicLinkKey])
            var info = stat()
            let exists = lstat(target.path, &info) == 0
            if values.isDirectory == true && values.isSymbolicLink != true {
                if exists {
                    guard info.st_mode & S_IFMT == S_IFDIR else { throw InstallationError.invalidDirectory }
                } else {
                    try manager.createDirectory(at: target, withIntermediateDirectories: false)
                }
                try mergeDesktopFiles(from: entry, into: target, relative: path + "/")
            } else {
                // 解包與合併都在同一檔案系統的暫存目錄內，可直接移入檔案並取代舊項目。
                guard !exists || info.st_mode & S_IFMT != S_IFDIR else { throw InstallationError.invalidDirectory }
                guard rename(entry.path, target.path) == 0 else {
                    throw NSError(domain: NSPOSIXErrorDomain, code: Int(errno))
                }
            }
        }
    }
    #endif

    #if os(macOS)
    private struct ReleaseCatalog: Decodable {
        struct Release: Decodable {
            struct Asset: Decodable {
                let name: String?
                let arch: String?
                let path: String
                let size: Int
                let sha256: String
            }
            let version: String
            let sequence: UInt64
            let installers: [Asset]
            let packages: [String: [Asset]]
        }
        let schema_version: Int
        let releases: [Release]
    }

    private func installISO(_ iso: URL, resources: URL) throws -> Manifest {
        let scoped = iso.startAccessingSecurityScopedResource()
        defer { if scoped { iso.stopAccessingSecurityScopedResource() } }
        let manager = FileManager.default
        guard iso.pathExtension.lowercased() == "iso",
              try iso.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile == true else {
            throw InstallationError.invalidISO
        }
        let image = try FileHandle(forReadingFrom: iso)
        defer { try? image.close() }
        try image.seek(toOffset: 16 * 2048 + 1)
        guard try image.read(upToCount: 5) == Data("CD001".utf8) else { throw InstallationError.invalidISO }
        let tar = URL(filePath: "/usr/bin/bsdtar")
        guard let contents = try? run(tar, ["-tf", iso.path]) else { throw InstallationError.invalidISO }
        let entries = String(decoding: contents, as: UTF8.self).split(separator: "\n").map(String.init)
        let inputs = directory.appending(path: ".iso-input", directoryHint: .isDirectory)
        try manager.createDirectory(at: inputs, withIntermediateDirectories: false)
        defer { try? manager.removeItem(at: inputs) }

        let packages: [URL]
        let releaseVersion: String?
        let kinds = ["agenticos-desktop", "agenticos-fonts"]
        let archived = kinds.map { name in
            entries.filter { $0.range(of: "^(?:\\./)?(?:repository|apks)/aarch64/\(name)-[A-Za-z0-9._+-]+\\.apk$",
                                      options: .regularExpression) != nil }
        }
        if archived.allSatisfy({ $0.count == 1 }) {
            packages = try archived.map { matches in
                let entry = matches[0]
                let file = inputs.appending(path: URL(filePath: entry).lastPathComponent)
                try Data().write(to: file)
                let output = try FileHandle(forWritingTo: file)
                defer { try? output.close() }
                try run(tar, ["-xOf", iso.path, "--", entry], stdout: output)
                return file
            }
            releaseVersion = nil
        } else if entries.contains(where: { $0 == "agenticos.apkovl.tar.gz" || $0 == "./agenticos.apkovl.tar.gz" }),
                  entries.contains(where: { $0.hasPrefix("apks/aarch64/") || $0.hasPrefix("./apks/aarch64/") }) {
            let release = try isoRelease(for: iso, kinds: kinds, inputs: inputs, resources: resources)
            packages = release.packages
            releaseVersion = release.version
        } else {
            throw InstallationError.unsupportedISO
        }

        try manager.createDirectory(at: guestRoot, withIntermediateDirectories: false)
        try unpackAPKs(packages, resources: resources)
        let apk = resources.appending(path: "extractor/apk")
        let metadata = try zip(kinds, packages).map { name, package in
            let dump = try run(apk, ["adbdump", package.path])
            let info = String(decoding: dump, as: UTF8.self).split(separator: "\n").prefix { !$0.hasPrefix("paths:") }
            guard info.contains("  name: \(name)"),
                  info.contains("  arch: aarch64") || (name == "agenticos-fonts" && info.contains("  arch: noarch")),
                  let version = info.first(where: { $0.hasPrefix("  version: ") })?.dropFirst(11) else {
                throw InstallationError.invalidPackage
            }
            return String(version)
        }
        guard let build = metadata[0].split(separator: "-", maxSplits: 1).first,
              let dot = build.lastIndex(of: ".") else { throw InstallationError.invalidPackage }
        let version = "\(build[..<dot]) build \(build[build.index(after: dot)...])"
        guard releaseVersion == nil || releaseVersion == version else { throw InstallationError.invalidPackage }
        for path in ["dev/input", "root", "run", "tmp"] {
            try manager.createDirectory(at: guestRoot.appending(path: path), withIntermediateDirectories: true)
        }
        return try Manifest(format: 1, systemID: "agenticos", systemName: "AgenticOS", architecture: "arm64",
                            launcher: "linux-arm64-desktop", version: version, linuxToolSHA256: nil,
                            desktopSHA256: Self.digest(guestRoot.appending(path: "opt/agenticos/agenticos-desktop")),
                            serviceSHA256: Self.digest(guestRoot.appending(path: "opt/agenticos/agenticos")),
                            rootfsSHA256: nil, packages: packages.map(\.lastPathComponent))
    }

    private func isoRelease(for iso: URL, kinds: [String], inputs: URL, resources: URL) throws
        -> (version: String, packages: [URL]) {
        let manager = FileManager.default
        let digest = try Self.digest(iso)
        let size = try iso.resourceValues(forKeys: [.fileSizeKey]).fileSize
        let official = URL(string: "https://backup.mars-cloud.com/apps/agenticos/")!
        var sources = [URL]()
        var ancestor = iso.standardizedFileURL.deletingLastPathComponent()
        while !ancestor.path.isEmpty, ancestor.path != "/" {
            for folder in [ancestor, ancestor.appending(path: "OTA", directoryHint: .isDirectory)] {
                if manager.fileExists(atPath: folder.appending(path: "versions.json").path) {
                    sources.append(folder)
                }
            }
            let parent = ancestor.deletingLastPathComponent()
            guard parent.path != ancestor.path else { break }
            ancestor = parent
        }
        for source in sources + [official] {
            let catalog = inputs.appending(path: "versions.json")
            let signature = inputs.appending(path: "versions.json.sig")
            do {
                try fetch(source.appending(path: "versions.json"), to: catalog, maximum: 1 << 20)
                try fetch(source.appending(path: "versions.json.sig"), to: signature, maximum: 4096)
                let key = resources.appending(path: "keys/package.rsa.pub")
                try run(URL(filePath: "/usr/bin/openssl"), ["dgst", "-sha256", "-verify", key.path,
                                                            "-signature", signature.path, catalog.path])
                let decoded = try JSONDecoder().decode(ReleaseCatalog.self, from: Data(contentsOf: catalog))
                guard decoded.schema_version == 1 else { continue }
                let matching = decoded.releases.filter { release in
                    release.installers.contains { $0.arch == "aarch64" && $0.size == size && $0.sha256 == digest }
                }
                guard let release = matching.max(by: { $0.sequence < $1.sequence }) else { continue }
                let files = try kinds.map { name in
                    guard let asset = release.packages["aarch64"]?.first(where: { $0.name == name }),
                          asset.path.range(of: "^releases/[A-Za-z0-9._-]+/repository/aarch64/\(name)-[A-Za-z0-9._+-]+\\.apk$",
                                           options: .regularExpression) != nil,
                          asset.size > 0 else { throw InstallationError.invalidPackage }
                    let remote = source.appending(path: asset.path)
                    let bundled = resources.appending(path: remote.lastPathComponent)
                    if (try? Self.verifyFile(bundled, hash: asset.sha256)) != nil { return bundled }
                    let file = inputs.appending(path: remote.lastPathComponent)
                    try fetch(remote, to: file, maximum: asset.size)
                    try Self.verifyFile(file, hash: asset.sha256)
                    return file
                }
                return (release.version, files)
            } catch {
                continue
            }
        }
        throw InstallationError.missingISORelease
    }

    private func fetch(_ source: URL, to destination: URL, maximum: Int) throws {
        if FileManager.default.fileExists(atPath: destination.path) {
            try FileManager.default.removeItem(at: destination)
        }
        if source.isFileURL {
            let file = source.resolvingSymlinksInPath()
            guard let length = try file.resourceValues(forKeys: [.fileSizeKey]).fileSize, length <= maximum else {
                throw InstallationError.invalidPackage
            }
            try FileManager.default.copyItem(at: file, to: destination)
        } else {
            try run(URL(filePath: "/usr/bin/curl"), ["--fail", "--silent", "--show-error", "--location",
                "--proto", "=https", "--proto-redir", "=https", "--connect-timeout", "10", "--max-time", "120",
                "--max-filesize", String(maximum), "--output", destination.path, source.absoluteString])
        }
        guard let length = try destination.resourceValues(forKeys: [.fileSizeKey]).fileSize, length <= maximum else {
            throw InstallationError.invalidPackage
        }
    }

    private func unpackAPKs(_ packages: [URL], resources: URL) throws {
        let keys = ["--keys-dir", resources.appending(path: "keys", directoryHint: .isDirectory).path]
        let command = resources.appending(path: "extractor/apk")
        let paths = packages.map(\.path)
        try run(command, keys + ["verify"] + paths)
        try run(command, keys + ["extract", "--no-chown", "--destination", guestRoot.path] + paths)
    }

    @discardableResult
    private func run(_ executable: URL, _ arguments: [String], stdout: FileHandle? = nil) throws -> Data {
        let process = Process()
        let output = Pipe()
        process.executableURL = executable
        process.arguments = arguments
        if let stdout { process.standardOutput = stdout } else { process.standardOutput = output }
        process.standardError = output
        try process.run()
        let data = output.fileHandleForReading.readDataToEndOfFile()
        process.waitUntilExit()
        guard process.terminationStatus == 0 else {
            throw InstallationError.extractor(String(decoding: data, as: UTF8.self))
        }
        return data
    }
    #endif

    private enum InstallationError: LocalizedError {
        case missingPackage, invalidPackage, invalidVolume, invalidDirectory, running, extractor(String)
        case invalidISO, unsupportedISO, missingISORelease

        var errorDescription: String? {
            switch self {
            case .missingPackage: "找不到 AgenticOS 使用者空間套件。"
            case .invalidPackage: "使用者空間套件格式或校驗值不符。"
            case .invalidVolume: "AgenticFS 資料卷無效。"
            case .invalidDirectory: "安裝目錄或鎖定檔案無效。"
            case .running: "這套環境正在執行，請先關閉桌面再刪除。"
            case .extractor(let message): "ARM64 套件驗證或解包失敗。\n\(message)"
            case .invalidISO: "無法從所選檔案讀取 AgenticOS 安裝 ISO。"
            case .unsupportedISO: "此 App 可安裝 AgenticOS ARM64 ISO。所選映像的系統或架構不受支援。"
            case .missingISORelease: "找不到這份 ISO 對應的已簽章 ARM64 發行套件。請確認網路連線，或選擇含桌面與字型套件的 AgenticOS ARM64 ISO。"
            }
        }
    }
}
