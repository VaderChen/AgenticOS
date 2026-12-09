import Foundation
import llama

// 單一推論執行器共用權重，對話上下文由各環境個別傳入。
actor LocalInference {
    static let shared = LocalInference()

    private var model: OpaquePointer?
    private var loadedFile: URL?
    private var backendReady = false
    private let contextSize = 2_048
    private let outputTokens = 256

    func unload() {
        if let model { llama_model_free(model) }
        model = nil
        loadedFile = nil
    }

    func reply(to prompt: String, history: [TranscriptEntry], model option: LocalModel, file: URL) async throws -> String {
        if loadedFile != file {
            try await LocalModels.verify(file, option.weight)
            try Task.checkCancellation()
            if loadedFile != file {
                unload()
                if !backendReady {
                    llama_backend_init()
                    backendReady = true
                }
                var parameters = llama_model_default_params()
                parameters.n_gpu_layers = llama_supports_gpu_offload() ? -1 : 0
                guard let loaded = llama_model_load_from_file(file.path, parameters) else { throw LocalModelError.load }
                model = loaded
                loadedFile = file
            }
        }
        guard let model, let vocabulary = llama_model_get_vocab(model) else { throw LocalModelError.load }
        var parameters = llama_context_default_params()
        parameters.n_ctx = UInt32(contextSize)
        parameters.n_batch = 256
        parameters.n_ubatch = 128
        parameters.n_threads = Int32(min(4, ProcessInfo.processInfo.activeProcessorCount))
        parameters.n_threads_batch = parameters.n_threads
        guard let context = llama_init_from_model(model, parameters) else { throw LocalModelError.context }
        defer { llama_free(context) }
        guard let sampler = llama_sampler_init_greedy() else { throw LocalModelError.context }
        defer { llama_sampler_free(sampler) }

        let system = ("system", "你是 AgenticOS，請以繁體中文簡潔回答。")
        var messages = history.filter { $0.kind != .tool }.suffix(8).map { ($0.kind.rawValue, $0.text) }
        messages.append(("user", prompt))
        var tokens = try tokenize(chat([system] + messages, model: model, option: option), vocabulary: vocabulary)
        while tokens.count > contextSize - outputTokens && messages.count > 1 {
            // 對話歷史成對移除，保留最新的問題。
            messages.removeFirst(min(2, messages.count - 1))
            tokens = try tokenize(chat([system] + messages, model: model, option: option), vocabulary: vocabulary)
        }
        guard !tokens.isEmpty, tokens.count <= contextSize - outputTokens else { throw LocalModelError.promptTooLong }

        for start in stride(from: 0, to: tokens.count, by: 256) {
            try Task.checkCancellation()
            let code = tokens.withUnsafeMutableBufferPointer {
                llama_decode(context, llama_batch_get_one($0.baseAddress! + start, Int32(min(256, $0.count - start))))
            }
            guard code == 0 else { throw LocalModelError.inference }
        }

        var bytes = [UInt8]()
        var piece = [CChar](repeating: 0, count: 256)
        for _ in 0..<outputTokens {
            try Task.checkCancellation()
            var token = llama_sampler_sample(sampler, context, -1)
            if llama_vocab_is_eog(vocabulary, token) { break }
            let length = llama_token_to_piece(vocabulary, token, &piece, Int32(piece.count), 0, false)
            guard length >= 0 else { throw LocalModelError.inference }
            bytes.append(contentsOf: piece.prefix(Int(length)).map(UInt8.init(bitPattern:)))
            let code = withUnsafeMutablePointer(to: &token) { llama_decode(context, llama_batch_get_one($0, 1)) }
            guard code == 0 else { throw LocalModelError.inference }
        }

        let generated = String(decoding: bytes, as: UTF8.self)
        let text = generated.components(separatedBy: "</think>").last?
            .trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        guard !text.isEmpty else { throw ProviderError.emptyResponse }
        return text
    }

    private func tokenize(_ text: String, vocabulary: OpaquePointer) throws -> [llama_token] {
        guard let count = Int32(exactly: text.utf8.count), count <= 65_536 else {
            throw LocalModelError.promptTooLong
        }
        let needed = llama_tokenize(vocabulary, text, count, nil, 0, false, true)
        guard needed < 0, needed >= -65_536 else { throw LocalModelError.inference }
        var tokens = [llama_token](repeating: 0, count: Int(-needed))
        let length = llama_tokenize(vocabulary, text, count, &tokens, -needed, false, true)
        guard length == tokens.count else { throw LocalModelError.inference }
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
