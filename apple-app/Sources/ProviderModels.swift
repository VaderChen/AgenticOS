import Foundation
import SwiftUI
#if os(macOS)
import CryptoKit
#endif

// 清單只證明供應商提供該名稱，不能據此推斷支援 Responses 或工具呼叫。
struct ProviderModels: Sendable {
    enum Failure: LocalizedError {
        case settings, auth, unsupported, invalid, oversized, connection, partial, cursor, arguments
        case http(Int)

        var errorDescription: String? {
            switch self {
            case .settings: String(localized: "請核對 API 網址與金鑰。本機可使用 localhost 的 HTTP。")
            case .auth: String(localized: "沒有讀取清單的權限，請核對金鑰或手動輸入模型名稱。")
            case .unsupported: String(localized: "服務未提供模型清單，請核對基底網址或手動輸入模型名稱。")
            case .invalid: String(localized: "模型清單格式有誤，請手動輸入模型名稱。")
            case .partial: String(localized: "服務只傳回部分清單，請手動輸入模型名稱。")
            case .oversized: String(localized: "模型清單超過 2 MiB，請手動輸入模型名稱。")
            case .connection: String(localized: "無法連線至模型服務，請核對網址後重試。")
            case .http(let code): String(localized: "無法取得模型清單。") + " (HTTP \(code))"
            case .cursor: "清單或搜尋條件已變更，請從第一頁重新查詢。"
            case .arguments: "請檢查搜尋字串、翻頁位置與筆數（1 至 100）。"
            }
        }
    }

    private struct Response: Decodable {
        struct Entry: Decodable {
            let id: String?
            private enum Key: CodingKey { case id }

            init(from decoder: Decoder) throws {
                let fields = try? decoder.container(keyedBy: Key.self)
                id = try? fields?.decode(String.self, forKey: .id)
            }
        }
        let data: [Entry]
        let has_more: Bool?
    }

    let ids: [String]

    // 和 Linux 供應商設定共用識別碼範圍，其他名稱仍可透過設定表單手動輸入。
    private init(_ data: Data) throws {
        guard let response = try? JSONDecoder().decode(Response.self, from: data) else { throw Failure.invalid }
        guard response.has_more != true else { throw Failure.partial }
        var unique = Set<String>()
        for item in response.data {
            guard let id = item.id, (1...255).contains(id.utf8.count),
                  id.utf8.allSatisfy({ (33...126).contains($0) }) else { continue }
            unique.insert(id)
        }
        guard !unique.isEmpty || response.data.isEmpty else { throw Failure.invalid }
        ids = unique.sorted()
    }

    static func load(_ settings: ProviderSettings, configuration config: URLSessionConfiguration = .ephemeral) async throws -> Self {
        guard let base = try? settings.serviceURL() else { throw Failure.settings }
        config.urlCache = nil
        config.httpCookieStorage = nil
        config.urlCredentialStorage = nil
        config.timeoutIntervalForResource = 15
        let session = URLSession(configuration: config, delegate: RejectRedirect(), delegateQueue: nil)
        defer { session.invalidateAndCancel() }
        var request = URLRequest(url: base.appending(path: "models"), timeoutInterval: 10)
        request.setValue("application/json", forHTTPHeaderField: "Accept")
        if !settings.apiKey.isEmpty {
            request.setValue("Bearer \(settings.apiKey)", forHTTPHeaderField: "Authorization")
        }
        do {
            try Task.checkCancellation()
            let (bytes, response) = try await session.bytes(for: request)
            guard let http = response as? HTTPURLResponse else { throw Failure.invalid }
            switch http.statusCode {
            case 200: break
            case 401, 403: throw Failure.auth
            case 404, 405: throw Failure.unsupported
            default: throw Failure.http(http.statusCode)
            }
            let maximum = 2 << 20
            guard response.expectedContentLength <= maximum else { throw Failure.oversized }
            let task = bytes.task
            return try await withTaskCancellationHandler {
                var data = Data()
                for try await byte in bytes {
                    guard data.count < maximum else { throw Failure.oversized }
                    data.append(byte)
                }
                try Task.checkCancellation()
                return try Self(data)
            } onCancel: { task.cancel() }
        } catch let error as Failure {
            throw error
        } catch {
            try Task.checkCancellation()
            // 網路例外可能包含服務網址，不交給工具呼叫端。
            throw Failure.connection
        }
    }

    func matching(_ query: String) -> [String] {
        let term = query.trimmingCharacters(in: .whitespacesAndNewlines)
        return term.isEmpty ? ids : ids.filter { $0.range(of: term, options: [.caseInsensitive]) != nil }
    }
}

struct ProviderModelPicker: View {
    @Environment(\.dismiss) private var dismiss
    let settings: ProviderSettings
    let select: (String) -> Void
    @State private var models: ProviderModels?
    @State private var failure: String?
    @State private var query = ""
    @State private var reload = UUID()

    var body: some View {
        ProviderModelPanel(settings: settings, models: models, failure: failure, query: $query,
                           refresh: { reload = UUID() }, cancel: { dismiss() }, select: select)
            .task(id: reload) {
                models = nil
                failure = nil
                do {
                    let list = try await ProviderModels.load(settings)
                    if !Task.isCancelled { models = list }
                } catch {
                    if !Task.isCancelled { failure = error.localizedDescription }
                }
            }
    }
}

struct ProviderModelPanel: View {
    let settings: ProviderSettings
    let models: ProviderModels?
    let failure: String?
    @Binding var query: String
    let refresh, cancel: () -> Void
    let select: (String) -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack {
                VStack(alignment: .leading, spacing: 3) {
                    Text("選擇模型").font(.title2.bold())
                    if let url = try? settings.serviceURL(), let host = url.host {
                        Text(verbatim: host + (url.port.map { ":" + String($0) } ?? ""))
                            .font(.callout).foregroundStyle(.secondary).lineLimit(1).truncationMode(.middle)
                    }
                }
                Spacer()
                Button(action: refresh) {
                    Label("重新整理", systemImage: "arrow.clockwise")
                }
                .disabled(models == nil && failure == nil)
                .accessibilityIdentifier("provider-refresh")
                Button("取消", action: cancel).keyboardShortcut(.cancelAction)
            }
            if let models {
                ProviderModelResults(models: models, current: settings.model, query: $query, select: select)
            } else if let failure {
                ContentUnavailableView {
                    Label("無法取得模型清單。", systemImage: "exclamationmark.triangle")
                } description: {
                    Text(verbatim: failure)
                }
                .accessibilityIdentifier("provider-list-error")
            } else {
                ProgressView("正在取得模型清單…").frame(maxWidth: .infinity, maxHeight: .infinity)
            }
            Text("清單可能包含不支援對話的模型。選取後請回設定頁儲存。")
                .font(.footnote).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
        }
        .padding(20)
        #if os(macOS)
        .frame(minWidth: 460, idealWidth: 520, minHeight: 420, idealHeight: 510)
        #endif
    }
}

private struct ProviderModelResults: View {
    let models: ProviderModels
    let current: String
    @Binding var query: String
    let select: (String) -> Void

    var body: some View {
        let matches = models.matching(query)
        VStack(spacing: 12) {
            HStack {
                Image(systemName: "magnifyingglass").foregroundStyle(.secondary)
                TextField("搜尋模型名稱", text: $query)
                    .textFieldStyle(.plain)
                    .autocorrectionDisabled()
                    #if os(iOS)
                    .textInputAutocapitalization(.never)
                    #endif
                    .accessibilityIdentifier("provider-search")
                if !query.isEmpty {
                    Button { query = "" } label: {
                        Label("清除搜尋", systemImage: "xmark.circle.fill").labelStyle(.iconOnly)
                    }.buttonStyle(.plain).foregroundStyle(.secondary)
                }
                Text(verbatim: "\(matches.count) / \(models.ids.count)")
                    .monospacedDigit().font(.caption).foregroundStyle(.secondary)
            }
            .padding(10)
            .background(.quaternary, in: RoundedRectangle(cornerRadius: 9))
            if models.ids.isEmpty {
                ContentUnavailableView("服務尚未列出模型", systemImage: "tray")
            } else if matches.isEmpty {
                ContentUnavailableView.search(text: query)
            } else {
                ScrollView {
                    LazyVStack(spacing: 2) {
                        ForEach(matches, id: \.self) { id in
                            let selected = current == id
                            Button { select(id) } label: {
                                HStack(spacing: 10) {
                                    Image(systemName: selected ? "checkmark.circle.fill" : "circle")
                                        .foregroundStyle(selected ? Color.accentColor : Color.secondary)
                                    Text(verbatim: id)
                                        .font(.body.monospaced()).multilineTextAlignment(.leading)
                                        .fixedSize(horizontal: false, vertical: true)
                                    Spacer(minLength: 0)
                                }
                                .padding(.horizontal, 12)
                                .frame(minHeight: 44)
                                .background(Color.accentColor.opacity(selected ? 0.12 : 0), in: RoundedRectangle(cornerRadius: 9))
                                .contentShape(Rectangle())
                            }
                            .buttonStyle(.plain)
                            .accessibilityAddTraits(selected ? .isSelected : [])
                            .accessibilityIdentifier("provider-choice-" + id)
                        }
                    }
                }.id(query)
            }
        }
    }
}

#if os(macOS)
enum ProviderModelCommand {
    private static let help = """
    --provider-models --base-url API基底網址 [--query 關鍵字] [--limit 1..100] [--cursor 上頁的next_cursor]
    --provider-mcp --base-url API基底網址
    需要金鑰時，請在啟動程序的環境變數 AGENTICOS_PROVIDER_API_KEY 指定。
    """
    private static let tool: [String: Any] = [
        "name": "apple_provider_models",
        "description": "向啟動時指定的供應商取得模型名稱。query 在本機做不分大小寫的片段搜尋。預設回傳 20 筆，使用相同 query 和 next_cursor 續查至 null。清單無法保證模型支援對話或工具，不會送出推論或變更設定。",
        "inputSchema": ["type": "object", "additionalProperties": false, "properties": [
            "query": ["type": "string", "maxLength": 256] as [String: Any],
            "cursor": ["type": "string", "minLength": 1, "maxLength": 64] as [String: Any],
            "limit": ["type": "integer", "minimum": 1, "maximum": 100] as [String: Any]
        ]] as [String: Any],
        "annotations": ["readOnlyHint": true, "destructiveHint": false, "idempotentHint": true, "openWorldHint": true]
    ]

    private struct Query {
        let search: String
        let limit: Int
        let offset: Int
        let cursor: String?

        init(_ args: [String: Any]) throws {
            guard args.keys.allSatisfy({ ["query", "limit", "cursor"].contains($0) }),
                  let text = (args["query"] ?? "") as? String, text.unicodeScalars.count <= 256,
                  let number = (args["limit"] ?? 20) as? NSNumber,
                  CFGetTypeID(number) != CFBooleanGetTypeID(), let count = number as? Int, (1...100).contains(count)
            else { throw ProviderModels.Failure.arguments }
            search = text
            limit = count
            if let value = args["cursor"] {
                guard let marker = value as? String, marker.utf8.count <= 64,
                      let stop = marker.firstIndex(of: "."), let start = Int(marker[..<stop]), start > 0,
                      String(start) == marker[..<stop], marker[stop...].utf8.count == 33,
                      marker[stop...].dropFirst().utf8.allSatisfy({ (48...57).contains($0) || (97...102).contains($0) })
                else { throw ProviderModels.Failure.arguments }
                offset = start
                cursor = marker
            } else {
                offset = 0
                cursor = nil
            }
        }

        func page(_ models: ProviderModels) throws -> [String: Any] {
            let matches = models.matching(search)
            // 每次重新讀取。把搜尋條件與完整命中清單綁定，避免跨頁時重複或漏掉模型。
            var next: Any = NSNull()
            if cursor != nil || matches.count > limit {
                guard offset < matches.count else { throw ProviderModels.Failure.cursor }
                let bytes = Data(([search] + matches).joined(separator: "\u{0}").utf8)
                let stamp = SHA256.hash(data: bytes).prefix(16).map { String(format: "%02x", $0) }.joined()
                if let cursor, cursor != "\(offset).\(stamp)" { throw ProviderModels.Failure.cursor }
                if offset + limit < matches.count { next = "\(offset + limit).\(stamp)" }
            }
            return ["total": models.ids.count, "matched": matches.count,
                    "data": matches.dropFirst(offset).prefix(limit).map { ["id": $0] }, "next_cursor": next]
        }
    }

    static func run(_ args: [String]) -> Never {
        if args.dropFirst().elementsEqual(["--help"]) { print(help); exit(EXIT_SUCCESS) }
        let mcp = args[0] == "--provider-mcp"
        var options: [String: Any] = [:]
        var pairs = args.dropFirst().makeIterator()
        while let flag = pairs.next() {
            let field = String(flag.dropFirst(2))
            guard flag == "--base-url" || (!mcp && ["--query", "--cursor", "--limit"].contains(flag)),
                  options[field] == nil, let value = pairs.next() else {
                print(AppleDisplayTools.encode(["error": help]))
                exit(EXIT_FAILURE)
            }
            if field == "limit" { options[field] = Int(value) ?? 0 }
            else { options[field] = value }
        }
        guard let base = options.removeValue(forKey: "base-url") as? String else {
            print(AppleDisplayTools.encode(["error": help]))
            exit(EXIT_FAILURE)
        }
        let key = ProcessInfo.processInfo.environment["AGENTICOS_PROVIDER_API_KEY"] ?? ""
        let settings = ProviderSettings(baseURL: base, model: "", apiKey: key)
        guard (try? settings.serviceURL()) != nil else {
            print(AppleDisplayTools.encode(["error": ProviderModels.Failure.settings.localizedDescription]))
            exit(EXIT_FAILURE)
        }
        Task {
            if mcp {
                var ready = false
                while let call = AppleDisplayTools.nextCall(server: "agenticos-apple-provider", catalog: [tool], ready: &ready) {
                    call.reply(await invoke(settings, arguments: call.arguments))
                }
                exit(EXIT_SUCCESS)
            }
            let result = await invoke(settings, arguments: options)
            print(AppleDisplayTools.encode(result))
            exit(result["error"] == nil ? EXIT_SUCCESS : EXIT_FAILURE)
        }
        dispatchMain()
    }

    private static func invoke(_ settings: ProviderSettings, arguments: [String: Any]) async -> [String: Any] {
        do {
            let request = try Query(arguments)
            let models = try await ProviderModels.load(settings)
            return try request.page(models)
        } catch { return ["error": error.localizedDescription] }
    }
}
#endif
