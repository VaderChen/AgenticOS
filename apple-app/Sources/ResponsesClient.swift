import Foundation

struct ProviderSettings: Sendable {
    let baseURL: String
    let model: String
    let apiKey: String

    func endpoint() throws -> URL {
        guard !model.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
              !apiKey.contains(where: \.isNewline),
              let components = URLComponents(string: baseURL.trimmingCharacters(in: .whitespacesAndNewlines)),
              let host = components.host?.lowercased(), !host.isEmpty,
              components.user == nil, components.password == nil,
              components.query == nil, components.fragment == nil,
              let base = components.url else { throw ProviderError.settings }
        let loopback = ["localhost", "127.0.0.1", "::1", "[::1]"].contains(host)
        guard components.scheme == "https" || (components.scheme == "http" && loopback) else {
            throw ProviderError.settings
        }
        return base.appending(path: "responses")
    }
}

enum ProviderError: LocalizedError {
    case settings
    case http(Int)
    case invalidResponse
    case unfinishedResponse
    case emptyResponse
    case toolLimit

    var errorDescription: String? {
        switch self {
        case .settings: "請設定模型名稱與 HTTPS API 網址。本機模型可使用 localhost 的 HTTP。"
        case let .http(status): "模型服務回傳 HTTP \(status)。請檢查 API 網址、模型或金鑰。"
        case .invalidResponse: "模型服務回傳的格式有誤。"
        case .unfinishedResponse: "模型服務未完成這次回覆。"
        case .emptyResponse: "模型服務沒有回傳可顯示的文字。"
        case .toolLimit: "已達到單輪工具呼叫上限。"
        }
    }
}

private final class RejectRedirect: NSObject, URLSessionTaskDelegate {
    func urlSession(_ session: URLSession, task: URLSessionTask,
                    willPerformHTTPRedirection response: HTTPURLResponse, newRequest request: URLRequest,
                    completionHandler: @escaping (URLRequest?) -> Void) {
        completionHandler(nil)
    }
}

/// 與 AgenticOS 使用相同的 Responses API 工具往返格式。
struct ResponsesClient {
    private let session = URLSession(configuration: .ephemeral, delegate: RejectRedirect(), delegateQueue: nil)

    func answer(prompt: String, history: [TranscriptEntry], settings: ProviderSettings,
                linuxTool: URL? = nil) async throws -> [TranscriptEntry] {
        let endpoint = try settings.endpoint()
        var input: [[String: Any]] = history.compactMap { entry in
            guard entry.kind != .tool else { return nil }
            return ["role": entry.kind.rawValue, "content": entry.text]
        }
        input.append(["role": "user", "content": prompt])
        var entries = [TranscriptEntry(kind: .user, text: prompt)]
        for round in 0...4 {
            try Task.checkCancellation()
            let output = try await request(endpoint, settings: settings, input: input)
            let calls = output.filter { $0["type"] as? String == "function_call" }
            if calls.isEmpty {
                let reply = output.compactMap { $0["content"] as? [[String: Any]] }.flatMap { $0 }
                    .filter { $0["type"] as? String == "output_text" }
                    .compactMap { $0["text"] as? String }.joined(separator: "\n")
                    .trimmingCharacters(in: .whitespacesAndNewlines)
                guard !reply.isEmpty else { throw ProviderError.emptyResponse }
                entries.append(TranscriptEntry(kind: .assistant, text: reply))
                return entries
            }
            guard round < 4, calls.count <= 4 else { throw ProviderError.toolLimit }
            // 保留這輪的模型項目與 call_id，再追加同一批工具的輸出。
            input.append(contentsOf: output)
            var ids = Set<String>()
            for call in calls {
                guard let id = call["call_id"] as? String, !id.isEmpty, ids.insert(id).inserted,
                      let name = call["name"] as? String, let arguments = call["arguments"] as? String else {
                    throw ProviderError.invalidResponse
                }
                let result = try LinuxTools.invoke(name: name, arguments: arguments, executable: linuxTool)
                entries.append(TranscriptEntry(kind: .tool, text: result, tool: name))
                input.append(["type": "function_call_output", "call_id": id, "output": result])
            }
        }
        throw ProviderError.toolLimit
    }

    private func request(_ endpoint: URL, settings: ProviderSettings,
                         input: [[String: Any]]) async throws -> [[String: Any]] {
        var request = URLRequest(url: endpoint, timeoutInterval: 120)
        request.httpMethod = "POST"
        request.setValue("application/json", forHTTPHeaderField: "Content-Type")
        if !settings.apiKey.isEmpty { request.setValue("Bearer \(settings.apiKey)", forHTTPHeaderField: "Authorization") }
        request.httpBody = try JSONSerialization.data(withJSONObject: [
            "model": settings.model.trimmingCharacters(in: .whitespacesAndNewlines),
            "instructions": "你是 AgenticOS，請以繁體中文簡潔回答。使用者若詢問 Linux 客體系統或 CPU 架構，先使用 linux_uname 工具。用工具結果回答，避免重複查詢。",
            "input": input,
            "tools": [[
                "type": "function",
                "name": LinuxTools.systemName,
                "description": "在 AgenticOS 的 ARM64 Linux 使用者空間執行 uname 工具，讀取客體系統名稱和 CPU 架構。",
                "strict": true,
                "parameters": ["type": "object", "properties": [String: String](), "required": [String](),
                               "additionalProperties": false]
            ]],
            "tool_choice": "auto",
            "max_output_tokens": 512,
            "include": ["reasoning.encrypted_content"],
            "stream": false,
            "store": false
        ])
        let (data, response) = try await session.data(for: request)
        guard let http = response as? HTTPURLResponse else { throw ProviderError.invalidResponse }
        guard (200..<300).contains(http.statusCode) else { throw ProviderError.http(http.statusCode) }
        guard let body = try JSONSerialization.jsonObject(with: data) as? [String: Any],
              let output = body["output"] as? [[String: Any]] else { throw ProviderError.invalidResponse }
        guard (body["status"] as? String ?? "completed") == "completed" else { throw ProviderError.unfinishedResponse }
        return output
    }
}
