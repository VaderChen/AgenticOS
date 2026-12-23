import CryptoKit
import Darwin
import Foundation

// 用本機 App 隨附的簽章套件建立獨立環境，離開時只清除這次的暫存目錄。
@main struct InstallationStorageSmoke {
    static func rejects(_ file: URL, hash: String?) {
        do {
            try DesktopInstallation.verifyFile(file, hash: hash)
            preconditionFailure("驗證應拒絕此輸入")
        } catch {}
    }

    static func allocation(_ file: URL) throws -> Int64 {
        var info = stat()
        guard lstat(file.path, &info) == 0 else {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(errno))
        }
        return info.st_blocks * 512
    }

    // APFS 的 st_blocks 仍會計入共享區塊，因此額外比對獨占空間和複製識別碼。
    static func blocks(_ url: URL) throws -> (privateBytes: UInt64, clone: UInt64, inode: UInt64) {
        var request = attrlist()
        request.bitmapcount = UInt16(ATTR_BIT_MAP_COUNT)
        request.forkattr = UInt32(ATTR_CMNEXT_PRIVATESIZE | ATTR_CMNEXT_CLONEID)
        var fields = [UInt32](repeating: 0, count: 5)
        var info = stat()
        guard lstat(url.path, &info) == 0, info.st_mode & S_IFMT == S_IFREG,
              getattrlist(url.path, &request, &fields, 20, UInt32(FSOPT_ATTR_CMN_EXTENDED | FSOPT_NOFOLLOW)) == 0,
              fields[0] == 20 else { throw CocoaError(.fileReadUnknown) }
        func value(_ index: Int) -> UInt64 { UInt64(fields[index]) | UInt64(fields[index + 1]) << 32 }
        return (value(1), value(3), info.st_ino)
    }

    // 同版套件覆蓋舊 OTA 時，即使候選資料完全相同，也要排除即將被刪除的舊環境。
    static func refresh(_ first: DesktopInstallation, bundle: Bundle, root: URL, resources: URL) throws {
        let manager = FileManager.default
        let stage = root.appending(path: ".refresh")
        try manager.createDirectory(at: stage, withIntermediateDirectories: false)
        defer { try? manager.removeItem(at: stage) }
        let independent = DesktopInstallation(directory: stage.appending(path: "原安裝"), bundle: bundle)
        let release = try independent.install(name: "更新目標")
        let target = DesktopInstallation(directory: root.appending(path: UUID().uuidString), bundle: bundle)
        try manager.moveItem(at: independent.directory, to: target.directory)
        defer { try? manager.removeItem(at: target.directory) }
        let executable = "opt/agenticos/agenticos"
        let peer = try blocks(first.guestRoot.appending(path: executable))
        let prior = try blocks(target.guestRoot.appending(path: executable))
        precondition(prior.clone != peer.clone)
        let archiveID = String(repeating: "a", count: 64)
        var fixture = try JSONSerialization.jsonObject(with: JSONEncoder().encode(release)) as! [String: Any]
        fixture.removeValue(forKey: "packages")
        fixture["rootfsSHA256"] = archiveID
        try JSONSerialization.data(withJSONObject: fixture).write(to: target.directory.appending(path: "manifest.json"), options: .atomic)
        let previous = try target.installed()!
        var bundled = release
        bundled.supersededOTAArchiveSHA256 = archiveID
        try JSONEncoder().encode(bundled).write(to: stage.appending(path: "linux-release.json"))
        for name in release.packages! + ["keys", "extractor", "installation-files.json"] {
            try manager.copyItem(at: resources.appending(path: name), to: stage.appending(path: name))
        }
        let identity = target.guestRoot.appending(path: "etc/machine-id")
        let data = Data("環境識別碼".utf8)
        try data.write(to: identity)
        let updated = try target.refreshBundledDesktop(previous, resources: stage)
        let after = try blocks(target.guestRoot.appending(path: executable))
        let restored = try Data(contentsOf: identity)
        precondition(updated.packages == release.packages && restored == data)
        precondition(after.clone == peer.clone && after.privateBytes == 0 && peer.inode != after.inode)
        print("同版更新後保留機器識別與另一套安裝的共享區塊")
    }

    static func sharing(_ first: DesktopInstallation, bundle: Bundle, root: URL) throws {
        let manager = FileManager.default
        let resources = DesktopInstallation.linuxResources(in: bundle)!
        let index = resources.appending(path: "installation-files.json")
        guard manager.fileExists(atPath: index.path),
              try root.resourceValues(forKeys: [.volumeSupportsFileCloningKey]).volumeSupportsFileCloning == true
        else { print("無共享清單或磁碟不支援複製，已核對一般安裝"); return }
        let catalog = try JSONSerialization.jsonObject(with: Data(contentsOf: index)) as! [String: Any]
        let files = catalog["files"] as! [String: [String: Any]]
        let links = catalog["links"] as! [String: String]
        let executable = "opt/agenticos/agenticos"
        let original = first.guestRoot.appending(path: executable)
        let privatePath = first.guestRoot.appending(path: "home/agenticos/測試資料")
        try manager.createDirectory(at: privatePath.deletingLastPathComponent(), withIntermediateDirectories: true)
        try Data("只屬於第一套".utf8).write(to: privatePath)
        func install() throws -> DesktopInstallation {
            let next = DesktopInstallation(directory: root.appending(path: UUID().uuidString), bundle: bundle)
            _ = try next.install(name: "另一套")
            return next
        }
        let other = try install()
        var shared: UInt64 = 0
        for (path, item) in files {
            let a = first.guestRoot.appending(path: path), b = other.guestRoot.appending(path: path)
            let left = try blocks(a), right = try blocks(b)
            precondition(left.inode != right.inode && left.clone == right.clone && right.privateBytes == 0, path)
            shared += UInt64(try allocation(b))
            try DesktopInstallation.verifyFile(b, hash: item["sha256"] as? String)
        }
        for (path, link) in links {
            let actual = try manager.destinationOfSymbolicLink(atPath: other.guestRoot.appending(path: path).path)
            precondition(actual == link)
        }
        precondition(!manager.fileExists(atPath: other.guestRoot.appending(path: "home/agenticos/測試資料").path))
        let firstVolume = try blocks(first.linuxVolume), secondVolume = try blocks(other.linuxVolume)
        precondition(firstVolume.clone != secondVolume.clone && firstVolume.inode != secondVolume.inode)
        let changed = other.guestRoot.appending(path: executable)
        let handle = try FileHandle(forUpdating: changed)
        let initial = try handle.read(upToCount: 1)!.first!
        try handle.seek(toOffset: 0)
        try handle.write(contentsOf: Data([initial ^ 1]))
        try handle.close()
        let after = try blocks(changed)
        precondition(after.privateBytes > 0)
        try DesktopInstallation.verifyFile(original, hash: files[executable]?["sha256"] as? String)
        rejects(changed, hash: files[executable]?["sha256"] as? String)
        print("已逐檔核對 \(files.count) 份獨立複本，共享 \(shared) 位元組。單一位元組改寫後獨占 \(after.privateBytes) 位元組。")
        try manager.removeItem(at: other.directory)
        try refresh(first, bundle: bundle, root: root, resources: resources)

        // 保留大小和時間戳記，驗證實際內容。最後一個小檔出錯也不能留下部分共享的目錄。
        func checkFallback() throws {
            let recovered = try install()
            defer { try? manager.removeItem(at: recovered.directory) }
            let a = try blocks(original), b = try blocks(recovered.guestRoot.appending(path: executable))
            precondition(a.clone != b.clone && b.privateBytes > 0)
            for (path, item) in files {
                try DesktopInstallation.verifyFile(recovered.guestRoot.appending(path: path), hash: item["sha256"] as? String)
            }
        }
        let small = first.guestRoot.appending(path: "etc/agenticos/version")
        let bytes = try Data(contentsOf: small)
        let mtime = try manager.attributesOfItem(atPath: small.path)[.modificationDate]!
        var broken = bytes
        broken[0] ^= 1
        try broken.write(to: small)
        try manager.setAttributes([.modificationDate: mtime], ofItemAtPath: small.path)
        try checkFallback()
        try bytes.write(to: small)
        try manager.setAttributes([.modificationDate: mtime], ofItemAtPath: small.path)
        let parent = small.deletingLastPathComponent()
        let moved = root.appending(path: "替代目錄")
        try manager.moveItem(at: parent, to: moved)
        try manager.createSymbolicLink(at: parent, withDestinationURL: moved)
        try checkFallback()
        try manager.removeItem(at: parent)
        try manager.moveItem(at: moved, to: parent)
        let ok = "私有".withCString { setxattr(small.path, "dev.agenticos.test", $0, strlen($0), 0, 0) }
        precondition(ok == 0)
        try checkFallback()
        let remaining = try manager.contentsOfDirectory(atPath: root.path)
        precondition(!remaining.contains(where: { $0.hasPrefix(".userland-") || $0.hasPrefix(".clone-") || $0.hasPrefix(".desktop-") }))
        print("獨立資料卷、寫入隔離、同長度竄改、父目錄連結、額外屬性及完整解包回退通過")
    }

    static func main() throws {
        let args = CommandLine.arguments
        guard args.count == 2, let bundle = Bundle(path: args[1]) else {
            preconditionFailure("請指定 Mac App 路徑")
        }
        let manager = FileManager.default
        let root = manager.temporaryDirectory.appending(path: "agenticos-install-test-" + UUID().uuidString)
        try manager.createDirectory(at: root, withIntermediateDirectories: false)
        defer { try? manager.removeItem(at: root) }

        let sample = root.appending(path: "sample")
        let boundary = 64 << 10
        for n in [0, 1, boundary - 1, boundary, boundary + 1, 4 * boundary + 97] {
            var data = Data((0..<n).map { UInt8(truncatingIfNeeded: $0) })
            let hash = SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
            try data.write(to: sample)
            try DesktopInstallation.verifyFile(sample, hash: hash)
            if n == 0 { data.append(0) } else { data[n - 1] ^= 1 }
            try data.write(to: sample)
            rejects(sample, hash: hash)
        }
        rejects(sample, hash: nil)
        rejects(root, hash: "")
        rejects(root.appending(path: "missing"), hash: "")
        print("空檔、分段邊界、末位變更、缺漏及非一般檔案通過")

        let installation = DesktopInstallation(directory: root.appending(path: UUID().uuidString), bundle: bundle)
        let manifest = try installation.install(name: "資料卷驗證")
        precondition(manifest.supportsLinuxDesktop)
        let volume = installation.linuxVolume
        var expected = Data("AgenticFS-v1\0".utf8)
        expected.count = 2 << 20
        let initial = try Data(contentsOf: volume)
        precondition(initial == expected)
        let reference = root.appending(path: "reference.img")
        try expected.write(to: reference, options: .atomic)
        let before = try allocation(reference)
        let after = try allocation(volume)
        print("資料卷長度 \(initial.count) 位元組，原寫法配置 \(before) 位元組，新建資料卷配置 \(after) 位元組")
        let fields = try root.resourceValues(forKeys: [.volumeSupportsSparseFilesKey])
        if fields.volumeSupportsSparseFiles == true && before > 65536 {
            precondition(after < before, "支援稀疏檔案的磁碟應減少初始配置")
        }
        let handle = try FileHandle(forWritingTo: volume)
        for index in [8192, expected.count / 2, expected.count - 1] {
            try handle.seek(toOffset: UInt64(index))
            try handle.write(contentsOf: Data([0xa5]))
            expected[index] = 0xa5
        }
        try handle.close()
        let reopened = DesktopInstallation(directory: installation.directory, bundle: bundle)
        let same = try reopened.install(name: "不應取代原環境")
        let restored = try Data(contentsOf: reopened.linuxVolume)
        precondition(same.version == manifest.version && restored == expected && reopened.name == "資料卷驗證")
        try sharing(installation, bundle: bundle, root: root)
        print("內附套件安裝、全卷逐位元組比對、分段寫入與重開保留通過")
    }
}
