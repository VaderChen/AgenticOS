import CryptoKit
import Foundation

// 每個程序只送出一次請求，耗時不包含建立測試資料、計算摘要或啟動程序。
@main
struct ResponsesProfile {
    @MainActor static func main() async throws {
        let args = CommandLine.arguments
        guard args.count == 3 else { throw ProviderError.settings }
        let mode = args[2]
        let settings = ProviderSettings(baseURL: args[1], model: mode, apiKey: "", stream: mode != "json")
        let client = ResponsesClient()
        let text: String
        let start = ContinuousClock.now
        let elapsed: Duration
        if mode == "models" {
            let models = try await ProviderModels.load(settings)
            elapsed = start.duration(to: .now)
            text = models.ids.joined(separator: ",")
        } else {
            let entries = try await client.answer(prompt: "本機串流測試", history: [], settings: settings, onPreview: { _ in })
            elapsed = start.duration(to: .now)
            guard entries.count == 2, let reply = entries.last, reply.kind == .assistant else {
                throw ProviderError.invalidResponse
            }
            text = reply.text
        }
        print(SHA256.hash(data: Data(text.utf8)).map { String(format: "%02x", $0) }.joined())
        print(Double(elapsed.components.seconds) * 1000 + Double(elapsed.components.attoseconds) / 1e15)
    }
}
