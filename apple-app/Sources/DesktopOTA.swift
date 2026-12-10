#if os(macOS) || (os(iOS) && !targetEnvironment(simulator))
import Darwin
import Foundation
import Security

struct DesktopOTA {
    struct Asset: Decodable, Sendable {
        let path: String
        let size: Int
        let sha256: String
    }

    struct Release: Decodable, Sendable {
        struct Package: Decodable, Sendable {
            let name: String
            let version: String
        }

        struct Packages: Decodable, Sendable {
            let aarch64: [Package]?
        }

        let version: String
        let id: String
        let sequence: UInt64
        let apple_userland: Asset?
        let packages: Packages?

        // Apple 更新包由發行索引中的 ARM64 桌面與字型套件組成。
        var applePackageNames: [String]? {
            guard let arm64 = packages?.aarch64 else { return nil }
            let names = ["agenticos-desktop", "agenticos-fonts"].compactMap { name -> String? in
                guard let package = arm64.first(where: { $0.name == name }),
                      package.version.range(of: #"^[0-9A-Za-z][0-9A-Za-z._+-]*$"#, options: .regularExpression) != nil
                else { return nil }
                return "\(name)-\(package.version).apk"
            }
            return names.count == 2 ? names : nil
        }
    }

    private struct Catalog: Decodable {
        let schema_version: Int
        let latest: String
        let releases: [Release]
    }

    enum UpdateError: LocalizedError {
        case signature, catalog, unsupported, download, filesystem

        var errorDescription: String? {
            switch self {
            case .signature: String(localized: "發行索引的簽章驗證失敗。")
            case .catalog: String(localized: "發行索引的格式不正確。")
            case .unsupported: String(localized: "最新版本尚未提供 Apple App 可用的 ARM64 更新。")
            case .download: String(localized: "無法下載或驗證更新檔案。")
            case .filesystem: String(localized: "無法安全寫入軟體更新的狀態。")
            }
        }
    }

    let origin: URL
    let installation: DesktopInstallation
    let key: URL

    init(installation: DesktopInstallation, resources: URL,
         origin: URL = URL(string: "https://backup.mars-cloud.com/apps/agenticos/")!) {
        self.installation = installation
        self.origin = origin
        key = resources.appending(path: "ota-public.der")
    }

    static func sequence(_ version: String) -> UInt64? {
        guard version.range(of: #"^0\.[0-9]{2}\.[0-9]{4} build [0-9]{4}$"#, options: .regularExpression) != nil else { return nil }
        return UInt64("20" + version.dropFirst(2).filter(\.isNumber))
    }

    func latest(after version: String) async throws -> Release? {
        async let catalog = get(origin.appending(path: "versions.json"), maxSize: 1 << 20)
        async let signature = get(origin.appending(path: "versions.json.sig"), maxSize: 4096)
        let (body, signed) = try await (catalog, signature)
        let publicKey = try Data(contentsOf: key)
        let options: [CFString: Any] = [kSecAttrKeyType: kSecAttrKeyTypeRSA, kSecAttrKeyClass: kSecAttrKeyClassPublic]
        guard let rsa = SecKeyCreateWithData(publicKey as CFData, options as CFDictionary, nil),
              SecKeyVerifySignature(rsa, .rsaSignatureMessagePKCS1v15SHA256, body as CFData, signed as CFData, nil) else {
            throw UpdateError.signature
        }
        let decoded = try JSONDecoder().decode(Catalog.self, from: body)
        guard decoded.schema_version == 1, let installed = Self.sequence(version),
              let release = decoded.releases.max(by: { $0.sequence < $1.sequence }),
              release.version == decoded.latest, release.sequence == Self.sequence(release.version),
              release.id == release.version.replacingOccurrences(of: " build ", with: "-build.") else {
            throw UpdateError.catalog
        }
        guard release.sequence > installed else { return nil }
        guard let archive = release.apple_userland else { throw UpdateError.unsupported }
        guard archive.path == "releases/\(release.id)/apple/agenticos-arm64.tar.gz",
              (1...128 * 1024 * 1024).contains(archive.size),
              archive.sha256.range(of: #"^[0-9a-f]{64}$"#, options: .regularExpression) != nil else {
            throw UpdateError.catalog
        }
        return release
    }

    private func fetch(_ url: URL, maxSize: Int) async throws -> URL {
        let (file, response) = try await URLSession.shared.download(from: url)
        do {
            guard let http = response as? HTTPURLResponse, http.statusCode == 200, http.url?.scheme == "https",
                  let size = try file.resourceValues(forKeys: [.fileSizeKey]).fileSize,
                  (1...maxSize).contains(size) else { throw UpdateError.download }
            return file
        } catch {
            try? FileManager.default.removeItem(at: file)
            throw error
        }
    }

    private func get(_ url: URL, maxSize: Int) async throws -> Data {
        let file = try await fetch(url, maxSize: maxSize)
        defer { try? FileManager.default.removeItem(at: file) }
        return try Data(contentsOf: file)
    }

    func download(_ release: Release) async throws -> URL {
        guard let archive = release.apple_userland else { throw UpdateError.unsupported }
        let file = try await fetch(origin.appending(path: archive.path), maxSize: archive.size)
        do {
            guard try file.resourceValues(forKeys: [.fileSizeKey]).fileSize == archive.size else {
                throw UpdateError.download
            }
            try DesktopInstallation.verifyFile(file, hash: archive.sha256)
            return file
        } catch {
            try? FileManager.default.removeItem(at: file)
            throw error
        }
    }

    func status(_ phase: String, percent: Int = 0, version: String = "", token: String = "",
                bytes: Int = 0, items: String = "", error: String = "") throws {
        let run = installation.guestRoot.appending(path: "run", directoryHint: .isDirectory)
        let folder = run.appending(path: "agenticos-ota", directoryHint: .isDirectory)
        var info = stat()
        guard lstat(run.path, &info) == 0 && info.st_mode & S_IFMT == S_IFDIR else { throw UpdateError.filesystem }
        if mkdir(folder.path, 0o700) != 0 && errno != EEXIST { throw UpdateError.filesystem }
        guard lstat(folder.path, &info) == 0 && info.st_mode & S_IFMT == S_IFDIR else { throw UpdateError.filesystem }
        let message = error.components(separatedBy: .newlines).joined(separator: " ")
        let report = [phase, String(percent), version, token, String(bytes), items, message].joined(separator: "\n") + "\n"
        try Data(report.utf8).write(to: folder.appending(path: "status"), options: .atomic)
    }
}
#endif
