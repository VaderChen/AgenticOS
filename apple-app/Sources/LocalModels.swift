import CryptoKit
import Foundation
import Observation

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
    var source: URL {
        URL(string: "https://huggingface.co")!
            .appending(path: repo).appending(path: "resolve")
            .appending(path: revision).appending(path: weight.path)
    }

    static func available() -> [Self] {
        guard let catalog = Bundle.main.url(forResource: "local-models", withExtension: "json"),
              let data = try? Data(contentsOf: catalog),
              let models = try? JSONDecoder().decode([Self].self, from: data) else { return [] }
        let memory = ProcessInfo.processInfo.physicalMemory / 1_048_576
        return models.filter {
            $0.runtime == "alpine" && $0.files.count == 1 && $0.ram_mib < memory
                && URL(fileURLWithPath: $0.weight.path).lastPathComponent == $0.weight.path
        }
    }
}

enum LocalModelError: LocalizedError {
    case disk, size, integrity, load, context, inference, promptTooLong

    var errorDescription: String? {
        switch self {
        case .disk: "儲存空間不足，請釋放空間後再下載模型。"
        case .size: "下載的模型大小與目錄不符，請重新下載。"
        case .integrity: "模型的 SHA-256 驗證失敗，請重新下載。"
        case .load: "無法載入本地 AI 模型，請重新下載。"
        case .context: "可用記憶體不足，無法啟動模型。"
        case .inference: "本地模型未能完成這次推論。"
        case .promptTooLong: "訊息超過本地模型的長度限制，請縮短後重試。"
        }
    }
}

@MainActor @Observable
final class LocalModels {
    let catalog = LocalModel.available()
    private let directory = URL.applicationSupportDirectory
        .appending(path: "AgenticOS/LocalModels", directoryHint: .isDirectory)
    private(set) var installed = Set<String>()
    private(set) var downloading: String?
    private(set) var progress: Progress?
    private(set) var checking = false
    var error: String?
    private var transfer: Task<Void, Never>?

    init() {
        installed = Set(catalog.filter { matchesSize(file(for: $0), $0.weight.bytes) }.map(\.id))
    }

    func file(for model: LocalModel) -> URL {
        directory.appending(path: model.revision, directoryHint: .isDirectory).appending(path: model.weight.path)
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
                    .volumeAvailableCapacityForImportantUsage, free < model.weight.bytes {
                    throw LocalModelError.disk
                }
                let temporary = target.deletingLastPathComponent().appending(path: "\(UUID().uuidString).partial")
                defer { try? FileManager.default.removeItem(at: temporary) }
                let download = ModelTransfer(destination: temporary, bytes: model.weight.bytes)
                progress = download.progress
                try await download.start(from: model.source)
                try Task.checkCancellation()
                checking = true
                try await Self.verify(temporary, model.weight)
                try Task.checkCancellation()
                if FileManager.default.fileExists(atPath: target.path) {
                    _ = try FileManager.default.replaceItemAt(target, withItemAt: temporary)
                } else {
                    try FileManager.default.moveItem(at: temporary, to: target)
                }
                installed.insert(model.id)
                completion()
            } catch {
                if !Task.isCancelled { self.error = error.localizedDescription }
            }
        }
    }

    func cancelDownload() { transfer?.cancel() }

    func remove(_ model: LocalModel) throws {
        if FileManager.default.fileExists(atPath: file(for: model).path) {
            try FileManager.default.removeItem(at: file(for: model))
        }
        installed.remove(model.id)
    }

    nonisolated static func verify(_ url: URL, _ weight: LocalModel.Weight) async throws {
        let handle = try FileHandle(forReadingFrom: url)
        defer { try? handle.close() }
        var digest = SHA256()
        var bytes: Int64 = 0
        while let block = try handle.read(upToCount: 1_048_576), !block.isEmpty {
            try Task.checkCancellation()
            bytes += Int64(block.count)
            guard bytes <= weight.bytes else { throw LocalModelError.size }
            digest.update(data: block)
        }
        guard bytes == weight.bytes else { throw LocalModelError.size }
        let hex = digest.finalize().map { String(format: "%02x", $0) }.joined()
        guard hex == weight.sha256 else { throw LocalModelError.integrity }
    }

    private func matchesSize(_ url: URL, _ bytes: Int64) -> Bool {
        guard let size = try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize else { return false }
        return Int64(size) == bytes
    }
}

private final class ModelTransfer: NSObject, URLSessionDownloadDelegate, @unchecked Sendable {
    let progress: Progress
    private let destination: URL
    private let lock = NSLock()
    private var task: URLSessionDownloadTask?
    private var cancelled = false
    private var continuation: CheckedContinuation<Void, Error>?
    // 這個結果只由 URLSession 的序列代理佇列讀寫。
    private var result: Result<Void, Error>?

    init(destination: URL, bytes: Int64) {
        self.destination = destination
        progress = Progress(totalUnitCount: bytes)
    }

    func start(from url: URL) async throws {
        let session = URLSession(configuration: .ephemeral, delegate: self, delegateQueue: nil)
        defer { session.finishTasksAndInvalidate() }
        try await withTaskCancellationHandler {
            try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<Void, Error>) in
                lock.withLock {
                    if cancelled {
                        continuation.resume(throwing: CancellationError())
                        return
                    }
                    let download = session.downloadTask(with: url)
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
            guard let http = downloadTask.response as? HTTPURLResponse, http.statusCode == 200,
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
        completionHandler(request.url?.scheme == "https" ? request : nil)
    }
}
