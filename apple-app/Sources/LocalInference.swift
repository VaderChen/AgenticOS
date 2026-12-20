import Darwin
import Foundation
import llama
#if os(iOS)
import os
#endif

// 推論迴圈可能長時間佔用 actor。讓事件佇列先更新訊號，下一批即可降載。
final class InferencePressure: @unchecked Sendable {
    enum Level: Sendable { case normal, warning, critical }
    static let shared = InferencePressure()
    private let lock = NSLock()
    private var level = Level.normal
    private let source = DispatchSource.makeMemoryPressureSource(
        eventMask: [.normal, .warning, .critical], queue: DispatchQueue(label: "AgenticOS.inference.pressure"))

    var current: Level { lock.withLock { level } }

    static func classify(_ event: DispatchSource.MemoryPressureEvent) -> Level {
        if event.contains(.critical) { return .critical }
        return event.contains(.warning) ? .warning : .normal
    }

    private init() {
        #if os(macOS)
        // App 可能在系統已發出警告之後才啟動，初次讀取失敗仍可接收後續通知。
        var raw: UInt32 = 0
        var size = MemoryLayout.size(ofValue: raw)
        if sysctlbyname("kern.memorystatus_vm_pressure_level", &raw, &size, nil, 0) == 0 {
            level = Self.classify(.init(rawValue: UInt(raw)))
        }
        #endif
        source.setEventHandler { [weak self] in
            guard let self else { return }
            let next = Self.classify(self.source.data)
            self.lock.withLock { self.level = next }
            if next != .normal {
                Task { await LocalInference.shared.reclaimWhenIdle() }
            }
        }
        source.activate()
    }
}

// 桌面預載、模型驗證和回答可能交錯。等最後一位使用者結束再釋放共用權重。
struct InferenceUsage {
    private(set) var count = 0
    private var reclaim = false

    mutating func begin(pressure: InferencePressure.Level) {
        count += 1
        // 在壓力期間建立的縮小配置，只保留至本輪工作完成。
        if pressure != .normal { reclaim = true }
    }

    mutating func requestReclaim() -> Bool {
        reclaim = count > 0
        return !reclaim
    }

    mutating func end(pressure: InferencePressure.Level) -> Bool {
        precondition(count > 0)
        count -= 1
        guard count == 0 else { return false }
        defer { reclaim = false }
        return reclaim || pressure != .normal
    }
}

// 每次評估沿用既有模型與 KV 快取，只調整下一批送入的工作量。
struct InferenceBudget: Equatable {
    let threads: Int32
    let batch: Int
    let idleSeconds: Int

    init(cores: Int, maximum: Int, thermal: ProcessInfo.ThermalState, lowPower: Bool,
         pressure: InferencePressure.Level = .normal) {
        let limits: (Int, Int, Int)
        switch thermal {
        case .critical: limits = (1, 32, 5)
        case .serious: limits = (2, 64, 30)
        default: limits = lowPower ? (2, 128, 60) : (4, 512, 300)
        }
        let memory = Self.memoryLimits(pressure)
        threads = Int32(max(1, min(cores, limits.0, memory.threads)))
        batch = max(1, min(maximum, limits.1, memory.batch))
        idleSeconds = pressure == .normal ? limits.2 : 0
    }

    private static func memoryLimits(_ pressure: InferencePressure.Level) -> (threads: Int, batch: Int) {
        switch pressure {
        case .normal: return (4, 512)
        case .warning: return (2, 128)
        case .critical: return (1, 32)
        }
    }

    static func allocation(gpu: Bool, pressure: InferencePressure.Level) -> (batch: UInt32, microbatch: UInt32) {
        let batch = min(gpu ? 512 : 256, memoryLimits(pressure).batch)
        return (UInt32(batch), UInt32(min(batch, gpu ? 512 : 128)))
    }

    static func current(maximum: Int) -> Self {
        let system = ProcessInfo.processInfo
        return Self(cores: system.activeProcessorCount, maximum: maximum,
                    thermal: system.thermalState, lowPower: system.isLowPowerModeEnabled,
                    pressure: InferencePressure.shared.current)
    }
}

// 單一推論執行器共用權重，對話上下文由各環境個別傳入。
actor LocalInference {
    static let shared = LocalInference()

    private var model: OpaquePointer?
    private var loadedFile: URL?
    #if (os(macOS) && arch(arm64)) || (os(iOS) && !targetEnvironment(simulator))
    // Core ML 的狀態式推論使用 Apple 晶片 Mac 或 iPad 的 Neural Engine。
    private struct NeuralPreparation {
        let id: UUID
        let directory: URL
        let task: Task<Void, Never>
        var callers: [UUID: CheckedContinuation<Void, Error>]
    }

    private var neuralPreparation: NeuralPreparation?
    private var neuralEngine: AnyObject?
    private var neuralPrefillTask: Task<Void, Never>?
    // 首次準備批次圖時，切換後可暫存已清除對話狀態的逐 token 引擎。系統可隨時回收。
    private let suspendedNeuralEngine = NSCache<NSURL, AnyObject>()
    #endif
    // 即使釋放權重，也可在同一程序重用原始檔的 SHA-256 驗證結果。
    private var verifiedWeights = [URL: LocalModels.VerifiedWeight]()
    private var cachedContext: OpaquePointer?
    private var cpuSampler: UnsafeMutablePointer<llama_sampler>?
    private var backendSampler: GreedyBackend?
    private var backendSamplingAvailable = true
    private var conversationPath: String?
    private var evaluatedTokens = [llama_token]()
    private var backendReady = false
    private let contextSize = 2_048
    private let outputTokens = 256

    private var usage = InferenceUsage()
    private var idleRelease: Task<Void, Never>?

    private func beginUse() {
        usage.begin(pressure: InferencePressure.shared.current)
        idleRelease?.cancel()
        idleRelease = nil
    }

    private func endUse() {
        if usage.end(pressure: InferencePressure.shared.current) {
            unload()
            return
        }
        guard usage.count == 0, model != nil else { return }
        let delay = InferenceBudget.current(maximum: 512).idleSeconds
        idleRelease = Task { [weak self] in
            try? await Task.sleep(for: .seconds(delay))
            guard !Task.isCancelled, let self else { return }
            await self.releaseIfIdle()
        }
    }

    func reclaimWhenIdle() {
        if usage.requestReclaim() { unload() }
    }

    private func releaseIfIdle() {
        guard !Task.isCancelled, usage.count == 0 else { return }
        unload()
    }

    func releaseContext() {
        #if (os(macOS) && arch(arm64)) || (os(iOS) && !targetEnvironment(simulator))
        if #available(macOS 15, iOS 18, *) { (neuralEngine as? NeuralEngineInference)?.clear() }
        #endif
        if let cachedContext { llama_free(cachedContext) }
        cachedContext = nil
        if let cpuSampler { llama_sampler_free(cpuSampler) }
        backendSampler = nil
        cpuSampler = nil
        conversationPath = nil
        evaluatedTokens.removeAll(keepingCapacity: false)
    }

    private static func conversationPath(for directory: URL) -> String {
        // 環境可能已刪除，先解析仍存在的上層目錄，例如 iPad 的 /var 別名。
        let parent = directory.deletingLastPathComponent().resolvingSymlinksInPath().path
        return (parent as NSString).appendingPathComponent(directory.lastPathComponent)
    }

    func discardContext(for directory: URL) {
        let path = Self.conversationPath(for: directory)
        if conversationPath == path {
            releaseContext()
        }
        #if (os(macOS) && arch(arm64)) || (os(iOS) && !targetEnvironment(simulator))
        if #available(macOS 15, iOS 18, *) {
            (neuralEngine as? NeuralEngineInference)?.discardContext(for: path)
        }
        #endif
    }

    func unload() {
        idleRelease?.cancel()
        idleRelease = nil
        #if (os(macOS) && arch(arm64)) || (os(iOS) && !targetEnvironment(simulator))
        cancelNeuralPreparation()
        #endif
        unloadModel()
    }

    private func switchToGGUF(_ option: LocalModel) {
        #if (os(macOS) && arch(arm64)) || (os(iOS) && !targetEnvironment(simulator))
        cancelNeuralPreparation()
        if neuralPrefillTask != nil, let neuralEngine, let loadedFile {
            #if os(iOS)
            // 先留足新模型要求的記憶體；收到系統警告時，unload() 也會釋放暫存。
            let hasHeadroom = UInt64(os_proc_available_memory()) / 1_048_576 >= option.ram_mib
            #else
            let hasHeadroom = true
            #endif
            if hasHeadroom && InferencePressure.shared.current == .normal {
                suspendedNeuralEngine.setObject(neuralEngine, forKey: loadedFile as NSURL)
                unloadModel(keepingPrefill: true)
                return
            }
        }
        #endif
        unloadModel()
    }

    private func unloadModel(keepingPrefill: Bool = false) {
        releaseContext()
        #if (os(macOS) && arch(arm64)) || (os(iOS) && !targetEnvironment(simulator))
        if !keepingPrefill {
            neuralPrefillTask?.cancel()
            neuralPrefillTask = nil
            suspendedNeuralEngine.removeAllObjects()
        }
        neuralEngine = nil
        #endif
        if let model { llama_model_free(model) }
        model = nil
        loadedFile = nil
        backendSamplingAvailable = true
    }

    func reply(to prompt: String, history: [TranscriptEntry], conversation directory: URL, model option: LocalModel, file: URL,
               preview: (@Sendable (String) -> Void)? = nil) async throws -> TranscriptEntry {
        beginUse()
        defer { endUse() }
        if option.usesNeuralEngine {
            try await prepareNeuralModel(option, directory: file)
            guard loadedFile == file else { throw CancellationError() }
        } else if loadedFile != file || verifiedWeights[file]?.matches(file, weight: option.weight) != true {
            let verified = try await LocalModels.verify(file, option.weight, reusing: verifiedWeights[file])
            try Task.checkCancellation()
            guard verified.receipt.matches(file, weight: option.weight) else { throw LocalModelError.integrity }
            if loadedFile != file || verifiedWeights[file] != verified.receipt {
                switchToGGUF(option)
                let loaded = try loadModel(from: verified.file)
                guard verified.receipt.matches(file, weight: option.weight) else {
                    llama_model_free(loaded)
                    throw LocalModelError.integrity
                }
                model = loaded
                loadedFile = file
                verifiedWeights[file] = verified.receipt
            }
        }
        guard let model, let vocabulary = llama_model_get_vocab(model) else { throw LocalModelError.load }
        let system = ("system", "你是 AgenticOS，請以繁體中文簡潔回答。")
        var messages = TranscriptEntry.visibleSuffix(history, limit: 8).map { ($0.kind.rawValue, $0.text) }
        messages.append(("user", prompt))
        var formatted = try chat([system] + messages, model: model, option: option)
        var tokens = try tokenizePrompt(formatted, vocabulary: vocabulary)
        while tokens == nil && messages.count > 1 {
            // 對話歷史成對移除，保留最新的問題。
            messages.removeFirst(min(2, messages.count - 1))
            formatted = try chat([system] + messages, model: model, option: option)
            tokens = try tokenizePrompt(formatted, vocabulary: vocabulary)
        }
        guard let tokens else { throw LocalModelError.promptTooLong }
        let conversation = Self.conversationPath(for: directory)

        if option.usesNeuralEngine {
            #if (os(macOS) && arch(arm64)) || (os(iOS) && !targetEnvironment(simulator))
            if #available(macOS 15, iOS 18, *), let engine = neuralEngine as? NeuralEngineInference {
                return try engine.generate(tokens, vocabulary: vocabulary, conversation: conversation,
                                           limit: outputTokens, preview: preview)
            }
            #endif
            throw LocalModelError.neuralEngine
        }
        let visible = formatted.hasSuffix("</think>\n\n")
        do {
            return try generate(tokens, model: model, vocabulary: vocabulary, conversation: conversation,
                                plainPreview: visible, preview: preview)
        } catch SamplingError.backendTokenUnavailable {
            // 後端可能已省略詞彙分數。以 CPU 取樣重新計算原始輸入。
            backendSamplingAvailable = false
            preview?("")
            return try generate(tokens, model: model, vocabulary: vocabulary, conversation: conversation,
                                plainPreview: visible, preview: preview)
        }
    }

    func prepareNeuralModel(_ option: LocalModel, directory: URL,
                            verifiedFiles: [String: LocalModels.VerifiedWeight] = [:]) async throws {
        beginUse()
        defer { endUse() }
        #if (os(macOS) && arch(arm64)) || (os(iOS) && !targetEnvironment(simulator))
        if #available(macOS 15, iOS 18, *), option.usesNeuralEngine {
            try Task.checkCancellation()
            let assets = option.installedFiles
            if loadedFile == directory, neuralEngine != nil, assets.allSatisfy({ weight in
                let url = directory.appending(path: weight.path)
                return verifiedWeights[url]?.matches(url, weight: weight) == true
            }) { return }

            let caller = UUID()
            // 桌面預載與實際送出訊息共用驗證及 Core ML 載入。
            try await withTaskCancellationHandler {
                try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<Void, Error>) in
                    if Task.isCancelled {
                        continuation.resume(throwing: CancellationError())
                    } else if neuralPreparation?.directory == directory {
                        neuralPreparation?.callers[caller] = continuation
                    } else {
                        cancelNeuralPreparation()
                        let id = UUID()
                        let task = Task(priority: .userInitiated) { [weak self] in
                            guard let self else { return }
                            await self.prepareNeuralEngine(id, directory: directory, assets: assets, verifiedFiles: verifiedFiles)
                        }
                        neuralPreparation = NeuralPreparation(id: id, directory: directory, task: task,
                                                              callers: [caller: continuation])
                    }
                }
            } onCancel: {
                Task { [weak self] in await self?.cancelNeuralCaller(caller) }
            }
            try Task.checkCancellation()
            guard loadedFile == directory, neuralEngine != nil else { throw CancellationError() }
            return
        }
        #endif
        throw LocalModelError.neuralEngine
    }

    #if (os(macOS) && arch(arm64)) || (os(iOS) && !targetEnvironment(simulator))
    private func cancelNeuralCaller(_ caller: UUID) {
        guard let waiter = neuralPreparation?.callers.removeValue(forKey: caller) else { return }
        waiter.resume(throwing: CancellationError())
        if neuralPreparation?.callers.isEmpty == true { cancelNeuralPreparation() }
    }

    private func cancelNeuralPreparation() {
        guard let preparation = neuralPreparation else { return }
        preparation.task.cancel()
        finishNeuralPreparation(preparation.id, with: .failure(CancellationError()))
    }

    private func finishNeuralPreparation(_ id: UUID, with result: Result<Void, Error>) {
        guard let preparation = neuralPreparation, preparation.id == id else { return }
        neuralPreparation = nil
        for waiter in preparation.callers.values { waiter.resume(with: result) }
    }

    @available(macOS 15, iOS 18, *)
    private func prepareNeuralEngine(_ id: UUID, directory: URL, assets: [LocalModel.Weight],
                                     verifiedFiles: [String: LocalModels.VerifiedWeight]) async {
        do {
            try await loadNeuralModel(directory: directory, assets: assets, verifiedFiles: verifiedFiles)
            finishNeuralPreparation(id, with: .success(()))
        } catch {
            finishNeuralPreparation(id, with: .failure(error))
        }
    }

    @available(macOS 15, iOS 18, *)
    private func loadNeuralModel(directory: URL, assets: [LocalModel.Weight],
                                 verifiedFiles: [String: LocalModels.VerifiedWeight]) async throws {
        let vocabulary = directory.appending(path: LocalModel.neuralVocabulary.path)
        var verifiedVocabulary: FileHandle?
        var receipts: [URL: LocalModels.VerifiedWeight] = [:]
        for weight in assets {
            let url = directory.appending(path: weight.path)
            // 暫存目錄移到安裝位置後，仍須用已開啟的檔案比對身分與狀態時間。
            let receipt = verifiedFiles[weight.path] ?? verifiedWeights[url]
            let verified = try await LocalModels.verify(url, weight, reusing: receipt)
            receipts[url] = verified.receipt
            if url == vocabulary { verifiedVocabulary = verified.file }
        }
        try Task.checkCancellation()
        guard let verifiedVocabulary else { throw LocalModelError.load }
        guard let beforeLoad = Self.refreshedNeuralReceipts(assets, at: directory, matching: receipts) else {
            throw LocalModelError.changed
        }
        // 比對這次驗證與載入時的檔案身分。同路徑重新安裝的模型也必須重新建立引擎。
        var resumed = suspendedNeuralEngine.object(forKey: directory as NSURL) as? NeuralEngineInference
        if resumed != nil && !beforeLoad.allSatisfy({ verifiedWeights[$0.key]?.sameData(as: $0.value) == true }) {
            resumed = nil
        }
        let reuse = resumed != nil
        unloadModel(keepingPrefill: reuse)
        let graphURL = directory.appending(path: LocalModel.neuralDirectory)
        // 兩者都已通過檔案驗證，可在 Core ML 準備推論圖的同時載入詞彙表。
        async let graph = reuse ? nil : NeuralEngineInference.loadInference(file: graphURL)
        var tokenizer: OpaquePointer? = try loadModel(from: verifiedVocabulary, vocabularyOnly: true)
        defer { if let tokenizer { llama_model_free(tokenizer) } }
        let engine: NeuralEngineInference
        do {
            let single = try await graph
            try Task.checkCancellation()
            if let resumed { engine = resumed }
            else if let single { engine = try NeuralEngineInference(model: single) }
            else { throw LocalModelError.load }
        } catch is CancellationError {
            throw CancellationError()
        } catch {
            throw LocalModelError.neuralEngine
        }
        guard let afterLoad = Self.refreshedNeuralReceipts(assets, at: directory, matching: beforeLoad) else {
            throw LocalModelError.changed
        }
        model = tokenizer
        tokenizer = nil
        verifiedWeights.merge(afterLoad) { _, current in current }
        neuralEngine = engine
        loadedFile = directory
        if reuse {
            suspendedNeuralEngine.removeAllObjects()
            return
        }
        guard InferencePressure.shared.current == .normal else { return }
        let pending = engine.pendingPrefill
        neuralPrefillTask = Task.detached(priority: .userInitiated) { [weak self] in
            var refreshed: [URL: LocalModels.VerifiedWeight]?
            if !Task.isCancelled, let model = try? await NeuralEngineInference.loadPrefill(file: graphURL),
               !Task.isCancelled, let current = Self.refreshedNeuralReceipts(assets, at: directory, matching: afterLoad) {
                // 專屬於這次載入的推論圖。背景只交付已驗證的模型，輸入、輸出與對話狀態仍由推論端操作。
                pending.withLockUnchecked { $0 = model }
                refreshed = current
            }
            await self?.finishPrefill(receipts: refreshed)
        }
    }

    private func finishPrefill(receipts: [URL: LocalModels.VerifiedWeight]?) {
        guard !Task.isCancelled else { return }
        neuralPrefillTask = nil
        suspendedNeuralEngine.removeAllObjects()
        if let receipts { verifiedWeights.merge(receipts) { _, current in current } }
    }

    private nonisolated static func refreshedNeuralReceipts(_ assets: [LocalModel.Weight], at directory: URL,
                                         matching receipts: [URL: LocalModels.VerifiedWeight])
        -> [URL: LocalModels.VerifiedWeight]? {
        // 逐檔 SHA-256 驗證後允許檔案屬性更新，仍核對實際檔案與資料修改時間。
        var updated: [URL: LocalModels.VerifiedWeight] = [:]
        for weight in assets {
            let url = directory.appending(path: weight.path)
            guard let current = receipts[url]?.refreshedIfSameData(at: url, weight: weight) else { return nil }
            updated[url] = current
        }
        return updated
    }
    #endif

    // llama 的空裝置清單以 NULL 結尾。模型保留載入參數，因此清單需與模型同壽。
    private static let vocabularyDevices: UnsafeMutablePointer<OpaquePointer?> = {
        let devices = UnsafeMutablePointer<OpaquePointer?>.allocate(capacity: 1)
        devices.initialize(to: nil)
        return devices
    }()

    private func loadModel(from file: FileHandle, vocabularyOnly: Bool = false) throws -> OpaquePointer {
        // 以驗證時開啟的同一檔案載入詞彙表或建立 Metal 權重映射。
        let descriptor = fcntl(file.fileDescriptor, F_DUPFD_CLOEXEC, 0)
        guard descriptor >= 0 else { throw LocalModelError.load }
        guard let stream = fdopen(descriptor, "rb") else {
            close(descriptor)
            throw LocalModelError.load
        }
        defer { fclose(stream) }
        var parameters = llama_model_default_params()
        parameters.vocab_only = vocabularyOnly
        if vocabularyOnly {
            // Core ML 負責推論，llama 只讀 GGUF 詞彙與對話模板。
            parameters.devices = Self.vocabularyDevices
            parameters.load_mode = LLAMA_LOAD_MODE_NONE
            parameters.n_gpu_layers = 0
        } else {
            if !backendReady {
                llama_backend_init()
                backendReady = true
            }
            parameters.n_gpu_layers = llama_supports_gpu_offload() ? -1 : 0
        }
        guard let loaded = llama_model_load_from_file_ptr(stream, parameters) else { throw LocalModelError.load }
        return loaded
    }

    private func generate(_ tokens: [llama_token], model: OpaquePointer, vocabulary: OpaquePointer,
                          conversation: String, plainPreview: Bool,
                          preview: (@Sendable (String) -> Void)?) throws -> TranscriptEntry {
        let supportsPrefixReuse = llama_model_n_swa(model) == 0
            && !llama_model_is_recurrent(model) && !llama_model_is_hybrid(model)
        let context = try context(for: model, conversation: conversation,
                                  requiredTokens: tokens.count + outputTokens, supportsPrefixReuse: supportsPrefixReuse)
        let memory = llama_get_memory(context)
        let reusable = memory != nil && supportsPrefixReuse
        var completed = false
        defer { if !completed || !reusable { releaseContext() } }
        guard let batch = llama_batch_ext_init(context) else { throw LocalModelError.inference }
        defer { llama_batch_ext_free(batch) }

        let prefix = memory.map { reusablePrefix(tokens, memory: $0) } ?? 0
        let maximum = Int(llama_n_batch(context))
        var threads: Int32 = 0
        func tune() -> Int {
            let budget = InferenceBudget.current(maximum: maximum)
            if threads != budget.threads {
                threads = budget.threads
                llama_set_n_threads(context, threads, threads)
            }
            return budget.batch
        }
        var start = prefix
        while start < tokens.count {
            try Task.checkCancellation()
            let end = min(start + tune(), tokens.count)
            llama_batch_ext_clear(batch)
            for position in start..<end {
                try append(tokens[position], at: position, to: batch, requestingLogits: position == tokens.count - 1)
            }
            guard llama_process(context, LLAMA_PROCESS_TYPE_DECODE, batch) == 0 else { throw LocalModelError.inference }
            start = end
        }

        evaluatedTokens = tokens
        var bytes = [UInt8]()
        var piece = [CChar](repeating: 0, count: 256)
        var lastPreview = ""
        var previewDue = ContinuousClock.now
        for step in 0..<outputTokens {
            if step % 32 == 0 { _ = tune() }
            try Task.checkCancellation()
            let token = try sampleToken(context: context)
            if llama_vocab_is_eog(vocabulary, token) { break }
            let length = llama_token_to_piece(vocabulary, token, &piece, Int32(piece.count), 0, false)
            guard length >= 0 else { throw LocalModelError.inference }
            bytes.append(contentsOf: piece.prefix(Int(length)).map(UInt8.init(bitPattern:)))
            if let preview, ContinuousClock.now >= previewDue,
               let text = Self.visiblePreview(bytes, plain: plainPreview), text != lastPreview {
                lastPreview = text
                previewDue = .now.advanced(by: .milliseconds(80))
                preview(text)
            }
            llama_batch_ext_clear(batch)
            try append(token, at: evaluatedTokens.count, to: batch, requestingLogits: true)
            guard llama_process(context, LLAMA_PROCESS_TYPE_DECODE, batch) == 0 else { throw LocalModelError.inference }
            evaluatedTokens.append(token)
        }

        let generated = String(decoding: bytes, as: UTF8.self)
        let text = generated.components(separatedBy: "</think>").last?
            .trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        guard !text.isEmpty else { throw ProviderError.emptyResponse }
        completed = true
        let usage = ModelRound(input: tokens.count, prefix: prefix, output: evaluatedTokens.count - tokens.count)
        return TranscriptEntry(kind: .assistant, text: text, usage: [usage])
    }

    static func visiblePreview(_ bytes: [UInt8], plain: Bool) -> String? {
        guard var text = String(bytes: bytes, encoding: .utf8) else { return nil }
        // 缺少「<」時，完整標記與分散在相鄰 token 的半截標記都不可能出現。
        let hasTagStart = bytes.withUnsafeBytes { buffer in
            guard let base = buffer.baseAddress else { return false }
            return memchr(base, 0x3c, buffer.count) != nil
        }
        if !hasTagStart {
            return plain ? text.trimmingCharacters(in: .whitespacesAndNewlines) : nil
        }
        if let end = text.range(of: "</think>", options: .backwards) {
            text.removeSubrange(..<end.upperBound)
        } else if !plain {
            return nil
        }
        if let start = text.range(of: "<think>") { text.removeSubrange(start.lowerBound...) }
        // 標記和 UTF-8 字元都可能分散在相鄰 token，等收到完整內容再顯示。
        for marker in ["<think>", "</think>"] {
            if let size = (1..<marker.count).reversed().first(where: { text.hasSuffix(marker.prefix($0)) }) {
                text.removeLast(size)
            }
        }
        return text.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    private func append(_ token: llama_token, at position: Int, to batch: OpaquePointer,
                        requestingLogits: Bool) throws {
        let index = llama_batch_ext_add_token(batch, 0, token)
        var absolutePosition = llama_pos(position)
        guard index >= 0, llama_batch_ext_set_pos(batch, index, &absolutePosition),
              llama_batch_ext_set_output_logits(batch, index, requestingLogits) else {
            throw LocalModelError.inference
        }
    }

    private func context(for model: OpaquePointer, conversation: String, requiredTokens: Int,
                         supportsPrefixReuse: Bool) throws -> OpaquePointer {
        if let cachedContext, conversationPath == conversation, Int(llama_n_ctx_seq(cachedContext)) >= requiredTokens {
            return cachedContext
        }
        releaseContext()
        var parameters = llama_context_default_params()
        let gpuOffload = llama_supports_gpu_offload()
        parameters.n_ctx = UInt32(contextSize)
        #if (os(macOS) && arch(arm64)) || (os(iOS) && !targetEnvironment(simulator))
        if gpuOffload && supportsPrefixReuse {
            // 保留輸出空間，在較短的對話只配置所需的 Metal KV 快取。
            // 對話變長時擴充容量並重新計算前綴，維持原本的上下文上限。
            if requiredTokens <= 512 {
                parameters.n_ctx = 512
            } else if requiredTokens <= 1_024 {
                parameters.n_ctx = 1_024
            }
        }
        #endif
        let allocation = InferenceBudget.allocation(gpu: gpuOffload, pressure: InferencePressure.shared.current)
        parameters.n_batch = allocation.batch
        parameters.n_ubatch = allocation.microbatch
        // 每批最多讀取一個位置的分數，依此限制 Metal 圖形的預留空間。
        parameters.n_outputs_max = 1
        parameters.n_threads = InferenceBudget.current(maximum: Int(allocation.batch)).threads
        parameters.n_threads_batch = parameters.n_threads
        if backendSamplingAvailable, gpuOffload,
           let chain = makeGreedySampler(), let sampler = GreedyBackend(chain: chain) {
            var config = llama_sampler_seq_config(seq_id: 0, sampler: sampler.chain)
            let acceleratedContext = withUnsafeMutablePointer(to: &config) { pointer in
                var accelerated = parameters
                accelerated.samplers = pointer
                accelerated.n_samplers = 1
                return llama_init_from_model(model, accelerated)
            }
            if let acceleratedContext {
                backendSampler = sampler
                cachedContext = acceleratedContext
                conversationPath = conversation
                return acceleratedContext
            }
            backendSamplingAvailable = false
        }
        guard let sampler = makeGreedySampler() else { throw LocalModelError.context }
        guard let context = llama_init_from_model(model, parameters) else {
            llama_sampler_free(sampler)
            throw LocalModelError.context
        }
        cpuSampler = sampler
        cachedContext = context
        conversationPath = conversation
        return context
    }

    private func makeGreedySampler() -> UnsafeMutablePointer<llama_sampler>? {
        guard let chain = llama_sampler_chain_init(llama_sampler_chain_default_params()) else { return nil }
        guard let greedy = llama_sampler_init_greedy() else {
            llama_sampler_free(chain)
            return nil
        }
        llama_sampler_chain_add(chain, greedy)
        return chain
    }

    private func sampleToken(context: OpaquePointer) throws -> llama_token {
        if let backendSampler {
            let token = llama_get_sampled_token_ith(context, -1)
            guard token >= 0 else { throw SamplingError.backendTokenUnavailable }
            llama_sampler_accept(backendSampler.chain, token)
            return token
        }
        guard let cpuSampler else { throw LocalModelError.context }
        return llama_sampler_sample(cpuSampler, context, -1)
    }

    private enum SamplingError: Error {
        case backendTokenUnavailable
    }

    private final class GreedyBackend {
        let chain: UnsafeMutablePointer<llama_sampler>
        private let outputInterface: UnsafeMutablePointer<llama_sampler_i>

        init?(chain: UnsafeMutablePointer<llama_sampler>) {
            var callbacks = llama_sampler_i()
            callbacks.apply = { _, _ in }
            callbacks.backend_init = { _, _, _ in true }
            callbacks.backend_apply = { _, _, _, data in
                guard let data, data.pointee.sampled != nil else { return }
                // 最後一個 sampler 只留下 token，避免 llama.cpp 另行讀回整組 logits。
                data.pointee.logits = nil
            }
            let interface = UnsafeMutablePointer<llama_sampler_i>.allocate(capacity: 1)
            interface.initialize(to: callbacks)
            guard let output = llama_sampler_init(interface, nil) else {
                interface.deinitialize(count: 1)
                interface.deallocate()
                llama_sampler_free(chain)
                return nil
            }
            llama_sampler_chain_add(chain, output)
            self.chain = chain
            outputInterface = interface
        }

        deinit {
            llama_sampler_free(chain)
            outputInterface.deinitialize(count: 1)
            outputInterface.deallocate()
        }
    }

    private func reusablePrefix(_ tokens: [llama_token], memory: llama_memory_t) -> Int {
        guard !evaluatedTokens.isEmpty else { return 0 }
        var prefix = 0
        // 最後一個輸入 token 必須重新計算，以取得這次回覆的 logits。
        let limit = min(tokens.count - 1, evaluatedTokens.count)
        while prefix < limit && evaluatedTokens[prefix] == tokens[prefix] { prefix += 1 }
        if prefix > 0, llama_memory_seq_pos_min(memory, 0) == 0,
           llama_memory_seq_pos_max(memory, 0) == Int32(evaluatedTokens.count - 1),
           llama_memory_seq_rm(memory, 0, Int32(prefix), -1) {
            return prefix
        }
        llama_memory_clear(memory, true)
        return 0
    }

    private func tokenizePrompt(_ text: String, vocabulary: OpaquePointer) throws -> [llama_token]? {
        guard let count = Int32(exactly: text.utf8.count), count <= 65_536 else {
            throw LocalModelError.promptTooLong
        }
        // 直接將提示寫入可用的上下文。llama_tokenize 以負值回報超出容量時所需的 token 數。
        let capacity = Int32(contextSize - outputTokens)
        var tokens = [llama_token](repeating: 0, count: Int(capacity))
        let length = llama_tokenize(vocabulary, text, count, &tokens, capacity, false, true)
        if length < -capacity && length >= -65_536 { return nil }
        guard length > 0 && length <= capacity else { throw LocalModelError.inference }
        tokens.removeLast(Int(capacity - length))
        return tokens
    }

    private func chat(_ messages: [(String, String)], model: OpaquePointer, option: LocalModel) throws -> String {
        let strings = messages.flatMap { [strdup($0.0), strdup($0.1)] }
        defer { for item in strings { free(item) } }
        guard !strings.contains(where: { $0 == nil }), let template = llama_model_chat_template(model, nil) else {
            throw LocalModelError.inference
        }
        let input = messages.indices.map {
            llama_chat_message(role: UnsafePointer(strings[$0 * 2]), content: UnsafePointer(strings[$0 * 2 + 1]))
        }
        let length = llama_chat_apply_template(template, input, input.count, true, nil, 0)
        guard length > 0 else { throw LocalModelError.inference }
        var buffer = [CChar](repeating: 0, count: Int(length) + 1)
        guard llama_chat_apply_template(template, input, input.count, true, &buffer, length + 1) == length else {
            throw LocalModelError.inference
        }
        var formatted = String(cString: buffer)
        if option.id.hasPrefix("qwen3-") {
            if formatted.hasSuffix("<think>\n") { formatted.removeLast("<think>\n".count) }
            formatted += "<think>\n\n</think>\n\n"
        }
        return formatted
    }
}
