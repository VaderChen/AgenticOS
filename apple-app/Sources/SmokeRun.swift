#if DEBUG && os(macOS)
import Foundation

@MainActor
final class SmokeRun {
    private let phase: String
    private let environment = ProcessInfo.processInfo.environment
    let directory: URL
    private var started = false

    private struct Report: Encodable {
        let phase: String
        let success: Bool
        let error: String?
        let entries: [TranscriptEntry]
    }

    init?() {
        guard let phase = environment["AGENTICOS_SMOKE_PHASE"],
              let token = environment["AGENTICOS_SMOKE_ID"], let id = UUID(uuidString: token) else { return nil }
        self.phase = phase
        let base = URL.applicationSupportDirectory.appending(path: "AgenticOS/Smoke", directoryHint: .isDirectory)
        let root = environment["AGENTICOS_SMOKE_ROOT"].map { URL(filePath: $0, directoryHint: .isDirectory) } ?? base
        directory = root.appending(path: id.uuidString, directoryHint: .isDirectory)
    }

    func run(_ conversation: Conversation) async {
        guard !started else { return }
        started = true
        let success: Bool
        switch phase {
        case "send":
            let settings = ProviderSettings(baseURL: environment["AGENTICOS_SMOKE_API"] ?? "",
                                            model: environment["AGENTICOS_SMOKE_MODEL"] ?? "",
                                            apiKey: environment["AGENTICOS_SMOKE_KEY"] ?? "")
            let prompt = "請呼叫 linux_uname 工具，告訴我 AgenticOS 的 Linux 客體系統和 CPU 架構。"
            success = await conversation.send(prompt, settings: settings)
        case "restore":
            success = conversation.storageAvailable && conversation.entries.contains { $0.kind == .assistant }
        default:
            return
        }
        let report = Report(phase: phase, success: success, error: conversation.error, entries: conversation.entries)
        do {
            try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
            let data = try JSONEncoder().encode(report)
            try data.write(to: directory.appending(path: "\(phase).json"), options: .atomic)
        } catch {
            NSLog("AgenticOS smoke report: %@", error.localizedDescription)
        }
    }
}
#endif
