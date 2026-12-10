import CryptoKit
import Darwin
import Foundation
import Observation
#if (os(macOS) && arch(arm64)) || (os(iOS) && !targetEnvironment(simulator))
import CoreML
#endif

struct LocalModel: Decodable, Identifiable, Sendable {
    struct Weight: Decodable, Sendable {
        let path: String
        let bytes: Int64
        let sha256: String
    }

    let id: String
    let alias: String
    let runtime: String
    let repo: String
    let revision: String
    let ram_mib: UInt64
    let files: [Weight]

    var weight: Weight { files[0] }
    var usesNeuralEngine: Bool { runtime == "coreml-ane" }
    var installedFiles: [Weight] { usesNeuralEngine ? files + [Self.neuralVocabulary] : files }
    var downloadBytes: Int64 { files.reduce(0) { $0 + $1.bytes } + (usesNeuralEngine ? Self.vocabularyPrefix.bytes : 0) }

    func source(for file: Weight) -> URL {
        URL(string: "https://huggingface.co")!
            .appending(path: repo).appending(path: "resolve")
            .appending(path: revision).appending(path: file.path)
    }

    static func available() -> [Self] {
        let models = Bundle.main.url(forResource: "local-models", withExtension: "json")
            .flatMap { try? Data(contentsOf: $0) }
            .flatMap { try? JSONDecoder().decode([Self].self, from: $0) } ?? []
        let memory = ProcessInfo.processInfo.physicalMemory / 1_048_576
        var available = models.filter {
            $0.runtime == "alpine" && $0.files.count == 1 && $0.ram_mib < memory
                && URL(fileURLWithPath: $0.weight.path).lastPathComponent == $0.weight.path
        }
        #if (os(macOS) && arch(arm64)) || (os(iOS) && !targetEnvironment(simulator))
        if #available(macOS 15, iOS 18, *), neuralModel.ram_mib < memory,
           MLComputeDevice.allComputeDevices.contains(where: { if case .neuralEngine = $0 { true } else { false } }) {
            available.append(neuralModel)
        }
        #endif
        return available
    }

    static let neuralDirectory = "qwen25_monolithic_full_lut6.mlmodelc"
    static let neuralVocabulary = Weight(path: "qwen25-vocab.gguf", bytes: 5_931_200,
                                         sha256: "1410d102ea50334df4296783db556fdd36cb0253bfc663d34ff47ba6bb415767")
    fileprivate static let vocabularyPrefix = Weight(path: "qwen2.5-0.5b-instruct-q6_k.gguf", bytes: 5_931_189,
                                                     sha256: "5f8ceac5d5ee2190dedaee62def3eba16b40003c0beb990652e4a907f5d50fbe")
    fileprivate static let vocabularySource = URL(string: "https://huggingface.co/Qwen/Qwen2.5-0.5B-Instruct-GGUF")!
        .appending(path: "resolve/9217f5db79a29953eb74d5343926648285ec7e67")
        .appending(path: vocabularyPrefix.path)

    private static let neuralModel = Self(
        id: "qwen25-0.5b-ane", alias: "Qwen2.5-0.5B · Neural Engine", runtime: "coreml-ane",
        repo: "anemll/anemll-Qwen-Qwen2.5-0.5B-Instruct-ctx2048-monolithic_0.3.5",
        revision: "4a2af987aca06f20663be1ce550a85f72aa72f03", ram_mib: 4_096,
        files: [
            .init(path: "\(neuralDirectory)/coremldata.bin", bytes: 1_646,
                  sha256: "a1c2b5893a56fa84f9820cf1d1a775fbaf7486422ab01f93badf1c304a92c5f9"),
            .init(path: "\(neuralDirectory)/analytics/coremldata.bin", bytes: 243,
                  sha256: "a87dd5b252a197ec4368aeb0918000e49ac35c286ed82d789eb7034c37482ecc"),
            .init(path: "\(neuralDirectory)/metadata.json", bytes: 25_061,
                  sha256: "bec115771520dee8844c7ed3950c6602b4900f7c2a6ec2f517f8aca1dae1fb8e"),
            .init(path: "\(neuralDirectory)/model.mil", bytes: 1_790_371,
                  sha256: "0a49fdc919f03125f5e12062253e53e7f542b975627e7c7a7dae4d8b707b5b0f"),
            .init(path: "\(neuralDirectory)/weights/weight.bin", bytes: 902_373_696,
                  sha256: "71ec086518b07d6245c3ad1ce3d177ec4caddf2fd6072627ca4b9c283815de5c"),
        ]
    )
}

enum LocalModelError: LocalizedError {
    case disk, size, integrity, changed, load, context, inference, promptTooLong, neuralEngine

    var errorDescription: String? {
        switch self {
        case .disk: "儲存空間不足，請釋放空間後再下載模型。"
        case .size: "下載的模型大小與目錄不符，請重新下載。"
        case .integrity: "模型的 SHA-256 驗證失敗，請重新下載。"
        case .changed: "模型檔案狀態正在更新，請稍後重試。"
        case .load: "無法載入本地 AI 模型，請重新下載。"
        case .context: "可用記憶體不足，無法啟動模型。"
        case .inference: "本地模型未能完成這次推論。"
        case .promptTooLong: "訊息超過本地模型的長度限制，請縮短後重試。"
        case .neuralEngine: "無法準備 Neural Engine 模型，請重試或選用其他本地模型。"
        }
    }
}

@MainActor @Observable
final class LocalModels {
    struct VerifiedWeight: Equatable, Sendable {
        private let device: dev_t
        private let inode: ino_t
        private let size: off_t
        private let modifiedSeconds: Int
        private let modifiedNanoseconds: Int
        private let changedSeconds: Int
        private let changedNanoseconds: Int
        private let digest: String

        fileprivate init?(_ info: stat, weight: LocalModel.Weight) {
            guard info.st_mode & S_IFMT == S_IFREG, info.st_size == weight.bytes else { return nil }
            device = info.st_dev
            inode = info.st_ino
            size = info.st_size
            modifiedSeconds = info.st_mtimespec.tv_sec
            modifiedNanoseconds = info.st_mtimespec.tv_nsec
            changedSeconds = info.st_ctimespec.tv_sec
            changedNanoseconds = info.st_ctimespec.tv_nsec
            digest = weight.sha256
        }

        nonisolated func sameData(as other: Self) -> Bool {
            device == other.device && inode == other.inode && size == other.size
                && modifiedSeconds == other.modifiedSeconds && modifiedNanoseconds == other.modifiedNanoseconds
                && digest == other.digest
        }

        nonisolated func matches(_ file: URL, weight: LocalModel.Weight) -> Bool {
            Self.read(file, weight: weight) == self
        }

        nonisolated func refreshedIfSameData(at file: URL, weight: LocalModel.Weight) -> Self? {
            guard let current = Self.read(file, weight: weight), current.sameData(as: self) else { return nil }
            return current
        }

        private nonisolated static func read(_ file: URL, weight: LocalModel.Weight) -> Self? {
            var info = stat()
            let result = file.withUnsafeFileSystemRepresentation { path -> Int32 in
                guard let path else { return -1 }
                return fstatat(AT_FDCWD, path, &info, AT_SYMLINK_NOFOLLOW)
            }
            return result == 0 ? Self(info, weight: weight) : nil
        }
    }

    let catalog = LocalModel.available()
    private let directory = URL.applicationSupportDirectory
        .appending(path: "AgenticOS/LocalModels", directoryHint: .isDirectory)
    private(set) var installed = Set<String>()
    private(set) var downloading: String?
    private(set) var progress: Progress?
    private(set) var checking = false
    private(set) var preparing = false
    var error: String?
    private var transfer: Task<Void, Never>?

    init() {
        installed = Set(catalog.filter { model in
            let target = file(for: model)
            if model.usesNeuralEngine {
                return model.installedFiles.allSatisfy { matchesSize(target.appending(path: $0.path), $0.bytes) }
            }
            return matchesSize(target, model.weight.bytes)
        }.map(\.id))
    }

    func file(for model: LocalModel) -> URL {
        let revision = directory.appending(path: model.revision, directoryHint: .isDirectory)
        return model.usesNeuralEngine ? revision : revision.appending(path: model.weight.path)
    }

    func download(_ model: LocalModel, completion: @escaping () -> Void) {
        guard downloading == nil else { return }
        downloading = model.id
        progress = nil
        error = nil
        let target = file(for: model)
        transfer = Task { [weak self] in
            guard let self else { return }
            defer {
                downloading = nil
                transfer = nil
                checking = false
                preparing = false
                progress = nil
            }
            do {
                try FileManager.default.createDirectory(at: target.deletingLastPathComponent(),
                                                        withIntermediateDirectories: true)
                var folder = directory
                var properties = URLResourceValues()
                properties.isExcludedFromBackup = true
                try folder.setResourceValues(properties)
                if let free = try folder.resourceValues(forKeys: [.volumeAvailableCapacityForImportantUsageKey])
                    .volumeAvailableCapacityForImportantUsage, free < model.downloadBytes {
                    throw LocalModelError.disk
                }
                let temporary = target.deletingLastPathComponent().appending(path: "\(UUID().uuidString).partial")
                defer { try? FileManager.default.removeItem(at: temporary) }
                let total = Progress(totalUnitCount: model.downloadBytes)
                progress = total
                var verifiedFiles = [String: VerifiedWeight]()
                if model.usesNeuralEngine {
                    verifiedFiles = try await downloadNeuralFiles(model, to: temporary, progress: total)
                } else {
                    try await downloadFile(URLRequest(url: model.source(for: model.weight)), weight: model.weight,
                                           to: temporary, progress: total)
                }
                try Task.checkCancellation()
                if FileManager.default.fileExists(atPath: target.path) {
                    _ = try FileManager.default.replaceItemAt(target, withItemAt: temporary)
                } else {
                    try FileManager.default.moveItem(at: temporary, to: target)
                }
                installed.insert(model.id)
                if model.usesNeuralEngine {
                    preparing = true
                    try await LocalInference.shared.prepareNeuralModel(model, directory: target, verifiedFiles: verifiedFiles)
                }
                completion()
            } catch {
                if !Task.isCancelled { self.error = error.localizedDescription }
            }
        }
    }

    private func downloadNeuralFiles(_ model: LocalModel, to directory: URL, progress: Progress) async throws -> [String: VerifiedWeight] {
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: false)
        let prefix = LocalModel.vocabularyPrefix
        let vocabulary = directory.appending(path: LocalModel.neuralVocabulary.path)
        var request = URLRequest(url: LocalModel.vocabularySource)
        request.setValue("bytes=0-\(prefix.bytes - 1)", forHTTPHeaderField: "Range")
        try await downloadFile(request, weight: prefix, to: vocabulary, progress: progress)
        // GGUF v3 的前 8 bytes 是格式和版本，其後的 UInt64 為張量數量。
        // 只取已校驗的中繼資料，將張量數量歸零，再補齊 32-byte 對齊。
        let source = try Data(contentsOf: vocabulary)
        var tokens = source
        tokens.replaceSubrange(8..<16, with: repeatElement(UInt8(0), count: 8))
        tokens.append(Data(count: Int(LocalModel.neuralVocabulary.bytes) - tokens.count))
        try tokens.write(to: vocabulary, options: .atomic)
        let verifiedVocabulary = try await Self.verify(vocabulary, LocalModel.neuralVocabulary).receipt
        var receipts = [LocalModel.neuralVocabulary.path: verifiedVocabulary]
        for weight in model.files {
            let file = directory.appending(path: weight.path)
            try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
            receipts[weight.path] = try await downloadFile(URLRequest(url: model.source(for: weight)),
                                                         weight: weight, to: file, progress: progress)
        }
        return receipts
    }

    @discardableResult
    private func downloadFile(_ request: URLRequest, weight: LocalModel.Weight, to file: URL,
                              progress: Progress) async throws -> VerifiedWeight {
        checking = false
        let transfer = ModelTransfer(destination: file, bytes: weight.bytes, range: request.value(forHTTPHeaderField: "Range"))
        progress.addChild(transfer.progress, withPendingUnitCount: weight.bytes)
        try await transfer.start(request)
        transfer.progress.completedUnitCount = weight.bytes
        try Task.checkCancellation()
        checking = true
        return try await Self.verify(file, weight).receipt
    }

    func cancelDownload() { if !preparing { transfer?.cancel() } }

    func remove(_ model: LocalModel) throws {
        if FileManager.default.fileExists(atPath: file(for: model).path) {
            try FileManager.default.removeItem(at: file(for: model))
        }
        installed.remove(model.id)
    }

    @discardableResult
    nonisolated static func verify(_ url: URL, _ weight: LocalModel.Weight, reusing previous: VerifiedWeight? = nil)
        async throws -> (file: FileHandle, receipt: VerifiedWeight) {
        if let verified = try verifyStableWeight(url, weight, reusing: previous) { return verified }
        // iPad 上剛發佈的大型權重可能在第一次讀取期間更新檔案狀態時間。
        // 重新開檔並完整校驗，仍要求同一檔案的大小與資料修改時間保持一致。
        try await Task.sleep(for: .milliseconds(100))
        guard let verified = try verifyStableWeight(url, weight, reusing: nil, allowMetadataChanges: true) else {
            throw LocalModelError.changed
        }
        return verified
    }

    private nonisolated static func verifyStableWeight(_ url: URL, _ weight: LocalModel.Weight,
                                                       reusing previous: VerifiedWeight?, allowMetadataChanges: Bool = false)
        throws -> (file: FileHandle, receipt: VerifiedWeight)? {
        try Task.checkCancellation()
        let descriptor = url.withUnsafeFileSystemRepresentation { path -> Int32 in
            guard let path else { return -1 }
            return open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW)
        }
        guard descriptor >= 0 else { throw LocalModelError.load }
        let file = FileHandle(fileDescriptor: descriptor, closeOnDealloc: true)
        var info = stat()
        guard fstat(descriptor, &info) == 0, let receipt = VerifiedWeight(info, weight: weight) else {
            throw LocalModelError.size
        }
        if receipt == previous {
            return receipt.matches(url, weight: weight) ? (file, receipt) : nil
        }

        var digest = SHA256()
        var bytes: Int64 = 0
        let capacity = 1_048_576
        let buffer = UnsafeMutableRawPointer.allocate(byteCount: capacity, alignment: 64)
        defer { buffer.deallocate() }
        while bytes < weight.bytes {
            try Task.checkCancellation()
            let capacity = Int(min(Int64(capacity), weight.bytes - bytes))
            let count = pread(descriptor, buffer, capacity, bytes)
            if count < 0 && errno == EINTR { continue }
            guard count > 0 else { throw LocalModelError.size }
            digest.update(bufferPointer: UnsafeRawBufferPointer(start: buffer, count: count))
            bytes += Int64(count)
        }
        try Task.checkCancellation()
        let hex = digest.finalize().map { String(format: "%02x", $0) }.joined()
        guard hex == weight.sha256 else { throw LocalModelError.integrity }
        guard fstat(descriptor, &info) == 0, let current = VerifiedWeight(info, weight: weight) else { return nil }
        if current == receipt, current.matches(url, weight: weight) { return (file, current) }
        guard allowMetadataChanges, current.sameData(as: receipt),
              let refreshed = current.refreshedIfSameData(at: url, weight: weight) else { return nil }
        return (file, refreshed)
    }

    private func matchesSize(_ url: URL, _ bytes: Int64) -> Bool {
        guard let size = try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize else { return false }
        return Int64(size) == bytes
    }
}

private final class ModelTransfer: NSObject, URLSessionDownloadDelegate, @unchecked Sendable {
    let progress: Progress
    private let destination: URL
    private let range: String?
    private let lock = NSLock()
    private var task: URLSessionDownloadTask?
    private var cancelled = false
    private var continuation: CheckedContinuation<Void, Error>?
    // 這個結果只由 URLSession 的序列代理佇列讀寫。
    private var result: Result<Void, Error>?

    init(destination: URL, bytes: Int64, range: String?) {
        self.destination = destination
        self.range = range
        progress = Progress(totalUnitCount: bytes)
    }

    func start(_ request: URLRequest) async throws {
        let session = URLSession(configuration: .ephemeral, delegate: self, delegateQueue: nil)
        defer { session.finishTasksAndInvalidate() }
        try await withTaskCancellationHandler {
            try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<Void, Error>) in
                lock.withLock {
                    if cancelled {
                        continuation.resume(throwing: CancellationError())
                        return
                    }
                    let download = session.downloadTask(with: request)
                    task = download
                    self.continuation = continuation
                    download.resume()
                }
            }
        } onCancel: {
            lock.withLock {
                cancelled = true
                task?.cancel()
            }
        }
    }

    func urlSession(_ session: URLSession, downloadTask: URLSessionDownloadTask, didWriteData bytesWritten: Int64,
                    totalBytesWritten: Int64, totalBytesExpectedToWrite: Int64) {
        if totalBytesWritten > progress.totalUnitCount {
            result = .failure(LocalModelError.size)
            downloadTask.cancel()
        } else {
            progress.completedUnitCount = totalBytesWritten
        }
    }

    func urlSession(_ session: URLSession, downloadTask: URLSessionDownloadTask, didFinishDownloadingTo location: URL) {
        result = Result {
            guard let http = downloadTask.response as? HTTPURLResponse, http.statusCode == (range == nil ? 200 : 206),
                  http.url?.scheme == "https" else {
                throw ProviderError.http((downloadTask.response as? HTTPURLResponse)?.statusCode ?? 0)
            }
            try FileManager.default.moveItem(at: location, to: destination)
        }
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) {
        let completion = lock.withLock {
            defer { continuation = nil }
            return continuation
        }
        completion?.resume(with: result ?? .failure(error ?? LocalModelError.size))
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
                    newRequest request: URLRequest, completionHandler: @escaping (URLRequest?) -> Void) {
        guard request.url?.scheme == "https" else { completionHandler(nil); return }
        var redirect = request
        if let range { redirect.setValue(range, forHTTPHeaderField: "Range") }
        completionHandler(redirect)
    }
}
