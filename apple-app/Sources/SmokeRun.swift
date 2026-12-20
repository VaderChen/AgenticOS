#if DEBUG && os(macOS)
import Foundation

@MainActor
final class SmokeRun {
    private let phase: String
    private let environment = ProcessInfo.processInfo.environment
    let directory: URL
    private var started = false
    private var previewCount = 0
    private var tools = [String]()

    private struct Report: Encodable {
        let phase: String
        let success: Bool
        let error: String?
        let entries: [TranscriptEntry]
        let previews: Int
        let tools: [String]
        let cleared: Bool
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
                                            apiKey: environment["AGENTICOS_SMOKE_KEY"] ?? "",
                                            stream: environment["AGENTICOS_SMOKE_STREAM"] == "1")
            let prompt = "請呼叫 linux_uname 工具，告訴我 AgenticOS 的 Linux 客體系統和 CPU 架構。"
            let request = Task {
                await conversation.send(prompt, settings: settings, onPreview: { [self] text in
                    guard !text.isEmpty, conversation.pendingReply == text else { return }
                    previewCount += 1
                    if previewCount == 1 {
                        try? FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
                        try? Data(text.utf8).write(to: directory.appending(path: "first-preview.txt"), options: .atomic)
                    }
                }, onTool: { [self] in tools.append($0) })
            }
            if environment["AGENTICOS_SMOKE_CANCEL"] == "1" {
                for _ in 0..<250 where previewCount == 0 {
                    try? await Task.sleep(for: .milliseconds(20))
                }
                request.cancel()
            }
            success = await request.value
        case "restore":
            success = conversation.storageAvailable && conversation.entries.contains { $0.kind == .assistant }
        default:
            return
        }
        let report = Report(phase: phase, success: success, error: conversation.error, entries: conversation.entries,
                            previews: previewCount, tools: tools,
                            cleared: conversation.pendingReply.isEmpty && conversation.pendingPrompt == nil && !conversation.sending)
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
