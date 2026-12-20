#if (os(macOS) && arch(arm64)) || (os(iOS) && !targetEnvironment(simulator))
import CoreML
import CoreVideo
import os
import llama

@available(macOS 15, iOS 18, *)
final class NeuralEngineInference {
    private static let context = 2048
    private static let batchSize = 64
    private static let banks = 16
    private static let bankSize = 9496

    private final class Input {
        let ids: MLMultiArray
        let positions: MLMultiArray
        let current: MLMultiArray
        let mask: MLMultiArray
        let provider: MLDictionaryFeatureProvider
        let capacity: Int
        private var maskStart: Int?

        init(capacity: Int) throws {
            let count = NSNumber(value: capacity)
            self.capacity = capacity
            ids = try MLMultiArray(shape: [1, count], dataType: .int32)
            positions = try MLMultiArray(shape: [count], dataType: .int32)
            current = try MLMultiArray(shape: [1], dataType: .int32)
            mask = try MLMultiArray(shape: [1, 1, count, NSNumber(value: NeuralEngineInference.context)],
                                    dataType: .float16)
            provider = try MLDictionaryFeatureProvider(dictionary: [
                "input_ids": ids, "position_ids": positions, "current_pos": current, "causal_mask": mask,
            ])
        }

        func fill(tokens: ArraySlice<Int32>, start: Int, padding: Int32) {
            ids.withUnsafeMutableBufferPointer(ofType: Int32.self) { values, strides in
                for column in 0..<capacity {
                    values[column * strides[1]] = column < tokens.count ? tokens[tokens.startIndex + column] : padding
                }
            }
            positions.withUnsafeMutableBufferPointer(ofType: Int32.self) { values, strides in
                for row in 0..<capacity { values[row * strides[0]] = Int32(start + row) }
            }
            current.withUnsafeMutableBufferPointer(ofType: Int32.self) { values, _ in values[0] = Int32(start) }
            guard maskStart != start else { return }
            mask.withUnsafeMutableBufferPointer(ofType: Float16.self) { values, strides in
                func fill(_ range: Range<Int>, row: Int, value: Float16) {
                    guard !range.isEmpty else { return }
                    let offset = row * strides[2]
                    if strides[3] == 1, let address = values.baseAddress {
                        address.advanced(by: offset + range.lowerBound).update(repeating: value, count: range.count)
                    } else {
                        for column in range { values[offset + column * strides[3]] = value }
                    }
                }
                for row in 0..<capacity {
                    let visible = start + row + 1
                    // 同一份遮罩會沿用到下一次預測。前進或回溯時只改變兩個邊界之間的欄位。
                    if let maskStart {
                        let previous = maskStart + row + 1
                        if previous < visible { fill(previous..<visible, row: row, value: 0) }
                        else { fill(visible..<previous, row: row, value: -.infinity) }
                    } else {
                        fill(0..<visible, row: row, value: 0)
                        fill(visible..<NeuralEngineInference.context, row: row, value: -.infinity)
                    }
                }
            }
            maskStart = start
        }
    }

    private struct Prefill {
        let model: MLModel
        let input: Input
        let output: MLPredictionOptions
    }
    private struct InactiveContext {
        let conversation: String
        let state: MLState
        let evaluated: [Int32]
    }

    private let single: MLModel
    private let singleInput: Input
    private let singleOutput: MLPredictionOptions
    private let stateBytes: Int
    let pendingPrefill = OSAllocatedUnfairLock<MLModel?>(uncheckedState: nil)
    private var batch: Prefill?
    private let names = (1...NeuralEngineInference.banks).map { "logits\($0)" }
    private var state: MLState?
    private var evaluated = [Int32]()
    private var conversationPath: String?
    private var inactive: InactiveContext?

    init(model: MLModel) throws {
        single = model
        singleInput = try Input(capacity: 1)
        singleOutput = try Self.backings(model: single)
        let descriptions = model.modelDescription.stateDescriptionsByName.values
        let constraints = descriptions.compactMap(\.stateConstraint)
        stateBytes = constraints.count == descriptions.count && constraints.allSatisfy({ $0.dataType == .float16 })
            ? constraints.reduce(0) { total, buffer in
                total + buffer.bufferShape.reduce(MemoryLayout<Float16>.stride, *)
            } : 0
    }

    private static func configuration(function: String) -> MLModelConfiguration {
        let configuration = MLModelConfiguration()
        configuration.computeUnits = .cpuAndNeuralEngine
        configuration.functionName = function
        return configuration
    }

    static func loadInference(file: URL) async throws -> MLModel {
        try await MLModel.load(contentsOf: file, configuration: configuration(function: "infer"))
    }

    static func loadPrefill(file: URL) async throws -> MLModel {
        // 在推論 actor 之外準備批次函式，讓已就緒的逐 token 模型可以先回答。
        try await withCheckedThrowingContinuation { continuation in
            DispatchQueue.global(qos: .userInitiated).async {
                continuation.resume(with: Result {
                    try MLModel(contentsOf: file, configuration: configuration(function: "prefill"))
                })
            }
        }
    }

    func installPrefill(_ model: MLModel) throws {
        batch = try Prefill(model: model, input: Input(capacity: Self.batchSize), output: Self.backings(model: model))
    }

    func clear() {
        clearCurrentContext()
        inactive = nil
    }

    func discardContext(for conversation: String) {
        if conversationPath == conversation { clearCurrentContext() }
        if inactive?.conversation == conversation { inactive = nil }
    }

    private func clearCurrentContext() {
        state = nil
        evaluated.removeAll()
        conversationPath = nil
    }

    private var canKeepInactiveContext: Bool {
        #if os(iOS)
        // 為新狀態和推論暫存各保留一份模型狀態大小。系統記憶體警告會清除所有狀態。
        return stateBytes > 0 && os_proc_available_memory() >= stateBytes*2
        #else
        return stateBytes > 0
        #endif
    }

    private func selectContext(for conversation: String) {
        guard conversationPath != conversation else { return }
        let restored = inactive?.conversation == conversation ? inactive : nil
        if let conversationPath, let state, !evaluated.isEmpty, canKeepInactiveContext {
            inactive = InactiveContext(conversation: conversationPath, state: state, evaluated: evaluated)
        } else {
            inactive = nil
        }
        conversationPath = conversation
        state = restored?.state
        evaluated = restored?.evaluated ?? []
    }

    private func prefill(_ tokens: [Int32], conversation: String) throws -> (Int32, Int) {
        selectContext(for: conversation)
        // 同一個對話仍須核對 token。歷史編輯或長度截斷時，從第一個不同的 token 重算。
        let prefix = zip(tokens.dropLast(), evaluated).prefix { $0 == $1 }.count
        if prefix == 0 { state = single.makeState() }
        evaluated.removeLast(evaluated.count - prefix)

        var result: Int32?
        var next = prefix
        while next < tokens.count {
            // 較慢的批次圖可在處理提示期間就緒。在兩次預測之間切換，沿用同一個狀態和有效前綴。
            if batch == nil, let prepared = pendingPrefill.withLockUnchecked({ stored in
                defer { stored = nil }
                return stored
            }) {
                try? installPrefill(prepared)
                // 批次與逐 token 的半精度中間值可能不同。從已確認的對話前綴重新寫入本次提示，
                // 讓之後的追問也沿用同一次批次推論的 KV 值。
                if batch != nil && next > prefix && tokens.count - prefix >= 2 &&
                    prefix + Self.batchSize <= Self.context {
                    evaluated.removeLast(next - prefix)
                    next = prefix
                }
            }
            // 單一 token 直接推論。從兩個起合併送入 Neural Engine，可省下逐次呼叫的延遲。
            let batched = batch != nil && tokens.count - next >= 2 && next + Self.batchSize <= Self.context
            let end = min(next + (batched ? Self.batchSize : 1), tokens.count)
            // 固定形狀的最後一批可補齊。只讀最後一個真實 token 的分數，
            // 下一次寫入從真實結尾開始，因此補齊的槽位不會進入有效上下文。
            result = try predict(tokens[next..<end], batched: batched, padding: 151_643,
                                 sample: end == tokens.count)
            next = end
        }
        guard let result else { throw LocalModelError.inference }
        return (result, prefix)
    }

    private func decode(_ token: Int32, skipping forbidden: Set<Int32>) throws -> Int32 {
        guard let result = try predict([token][...], batched: false, padding: 0, sample: true, skipping: forbidden) else {
            throw LocalModelError.inference
        }
        return result
    }

    private func predict(_ tokens: ArraySlice<Int32>, batched: Bool, padding: Int32, sample: Bool, skipping forbidden: Set<Int32> = []) throws -> Int32? {
        try Task.checkCancellation()
        guard let state else { throw LocalModelError.inference }
        return try autoreleasepool {
            let prefill = batched ? batch : nil
            let input = prefill?.input ?? singleInput
            let model = prefill?.model ?? single
            let options = prefill?.output ?? singleOutput
            guard evaluated.count + input.capacity <= Self.context else { throw LocalModelError.promptTooLong }
            input.fill(tokens: tokens, start: evaluated.count, padding: padding)
            let output = try model.prediction(from: input.provider, using: state, options: options)
            evaluated += tokens
            return sample ? try argmax(output, row: tokens.count - 1, skipping: forbidden) : nil
        }
    }

    private func argmax(_ output: any MLFeatureProvider, row: Int, skipping forbidden: Set<Int32>) throws -> Int32 {
        var best = Candidate()
        for (bank, name) in names.enumerated() {
            guard let bankScores = output.featureValue(for: name)?.multiArrayValue,
                  bankScores.dataType == .float16, bankScores.shape.count == 3,
                  row < bankScores.shape[1].intValue,
                  bankScores.shape[2].intValue == Self.bankSize else { throw LocalModelError.inference }
            try bankScores.withUnsafeBufferPointer(ofType: Float16.self) { scores in
                let strides = bankScores.strides
                let start = row * strides[1].intValue
                let step = strides[2].intValue
                guard scores.indices.contains(start + (Self.bankSize - 1) * step) else {
                    throw LocalModelError.inference
                }
                best.consider(UnsafeBufferPointer(rebasing: scores[start...]), step: step,
                              count: Self.bankSize, firstToken: Int32(bank * Self.bankSize), skipping: forbidden)
            }
        }
        guard best.token >= 0, best.score.isFinite else { throw LocalModelError.inference }
        return best.token
    }

    private struct Candidate {
        var score = -Float16.infinity
        var token: Int32 = -1

        mutating func consider(_ scores: UnsafeBufferPointer<Float16>, step: Int, count: Int,
                               firstToken: Int32, skipping forbidden: Set<Int32>) {
            let lanes = SIMD16<Float16>.scalarCount
            var column = 0
            while column < count {
                // 整組都未超過目前最高分時才跳過，以保留同分順序與禁用詞規則。
                if step == 1, count - column >= lanes, let address = scores.baseAddress {
                    let group = UnsafeRawPointer(address + column).loadUnaligned(as: SIMD16<Float16>.self)
                    if !any(group .> SIMD16(repeating: score)) {
                        column += lanes
                        continue
                    }
                }
                let value = scores[column * step]
                if value > score {
                    let candidate = firstToken + Int32(column)
                    if !forbidden.contains(candidate) {
                        score = value
                        token = candidate
                    }
                }
                column += 1
            }
        }
    }

    func generate(_ tokens: [Int32], vocabulary: OpaquePointer, conversation: String, limit: Int,
                  preview: (@Sendable (String) -> Void)?) throws -> TranscriptEntry {
        var complete = false
        defer { if !complete { clearCurrentContext() } }
        let (first, prefix) = try prefill(tokens, conversation: conversation)
        var token = first
        var bytes = [UInt8]()
        var piece = [CChar](repeating: 0, count: 256)
        var generated = [Int32]()
        var lastPreview = ""
        var previewDue = ContinuousClock.now
        for index in 0..<limit {
            try Task.checkCancellation()
            if llama_vocab_is_eog(vocabulary, token) { break }
            let length = llama_token_to_piece(vocabulary, token, &piece, Int32(piece.count), 0, false)
            guard length >= 0, length <= piece.count else { throw LocalModelError.inference }
            bytes.append(contentsOf: piece.prefix(Int(length)).map(UInt8.init(bitPattern:)))
            generated.append(token)
            if let preview, ContinuousClock.now >= previewDue,
               let text = LocalInference.visiblePreview(bytes, plain: true), text != lastPreview {
                lastPreview = text
                previewDue = .now.advanced(by: .milliseconds(80))
                preview(text)
            }
            if index + 1 < limit { token = try decode(token, skipping: Self.repeatedSuccessors(in: generated)) }
        }
        let reply = String(decoding: bytes, as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines)
        guard !reply.isEmpty else { throw ProviderError.emptyResponse }
        complete = true
        let usage = ModelRound(input: tokens.count, prefix: prefix, output: generated.count)
        return TranscriptEntry(kind: .assistant, text: reply, usage: [usage])
    }

    private static func repeatedSuccessors(in tokens: [Int32]) -> Set<Int32> {
        // 只在最近的回覆已出現相同八個 token 時，避開曾接續它的 token。
        let depth = 8
        let end = tokens.count - depth
        guard end > 0 else { return [] }
        let suffix = tokens[end...]
        var blocked = Set<Int32>()
        for start in max(0, tokens.count - 128)..<end
            where tokens[start..<(start + depth)].elementsEqual(suffix) {
            blocked.insert(tokens[start + depth])
        }
        return blocked
    }

    private static func backings(model: MLModel) throws -> MLPredictionOptions {
        let options = MLPredictionOptions()
        var arrays: [String: MLMultiArray] = [:]
        for (key, description) in model.modelDescription.outputDescriptionsByName {
            guard let shape = description.multiArrayConstraint?.shape,
                  let width = shape.last?.intValue else { throw LocalModelError.inference }
            let height = shape.dropLast().reduce(1) { $0 * $1.intValue }
            var pixel: CVPixelBuffer?
            let status = CVPixelBufferCreate(kCFAllocatorDefault, width, height, kCVPixelFormatType_OneComponent16Half,
                                             [kCVPixelBufferIOSurfacePropertiesKey as String: [:]] as CFDictionary, &pixel)
            guard status == kCVReturnSuccess, let pixel else { throw LocalModelError.inference }
            arrays[key] = MLMultiArray(pixelBuffer: pixel, shape: shape)
        }
        options.outputBackings = arrays
        return options
    }
}

#endif
