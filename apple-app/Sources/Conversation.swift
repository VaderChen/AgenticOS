import Foundation
import Observation

struct TranscriptEntry: Identifiable, Codable, Equatable, Sendable {
    enum Kind: String, Codable, Sendable { case user, tool, assistant }

    var id = UUID()
    let kind: Kind
    let text: String
    var tool: String? = nil

    // 工具紀錄保留在磁碟，桌面和本機模型只計入使用者與助理的訊息。
    static func visibleSuffix(_ entries: [Self], limit: Int) -> [Self] {
        var visible = [Self]()
        for entry in entries.reversed() where entry.kind != .tool {
            if visible.count >= limit { break }
            visible.append(entry)
        }
        return visible.reversed()
    }
}

@MainActor @Observable
final class Conversation {
    private(set) var entries = [TranscriptEntry]()
    private(set) var sending = false
    private(set) var pendingPrompt: String?
    private(set) var pendingReply = ""
    private(set) var storageAvailable = false
    var error: String?

    private let directory: URL
    private let client = ResponsesClient()

    init(directory: URL) {
        self.directory = directory
        reload()
    }

    private var file: URL { directory.appending(path: "conversation.json") }

    private func reload() {
        do {
            entries = try JSONDecoder().decode([TranscriptEntry].self, from: Data(contentsOf: file))
            storageAvailable = true
        } catch let error as CocoaError where error.code == .fileReadNoSuchFile {
            storageAvailable = true
        } catch {
            storageAvailable = false
            self.error = "無法讀取對話紀錄。\(error.localizedDescription)"
        }
    }

    @discardableResult
    func send(_ draft: String, settings: ProviderSettings, linuxTool: URL? = nil, guest: GuestAgentTools? = nil,
              onTool: (@MainActor @Sendable (String) -> Void)? = nil) async -> Bool {
        await send(draft) { prompt in
            try await client.answer(prompt: prompt, history: entries, settings: settings, linuxTool: linuxTool, guest: guest, onTool: onTool)
        }
    }

    @discardableResult
    func send(_ draft: String, model: LocalModel, file: URL,
              onPreview: ((String) -> Void)? = nil) async -> Bool {
        await send(draft) { prompt in
            let (previews, producer) = AsyncStream<String>.makeStream(bufferingPolicy: .bufferingNewest(1))
            let display = Task { @MainActor in
                for await preview in previews {
                    guard !Task.isCancelled else { return }
                    pendingReply = preview
                    onPreview?(preview)
                }
            }
            defer {
                display.cancel()
                producer.finish()
            }
            let reply = try await LocalInference.shared.reply(to: prompt, history: entries, conversation: directory,
                                                              model: model, file: file) { producer.yield($0) }
            return [TranscriptEntry(kind: .user, text: prompt), TranscriptEntry(kind: .assistant, text: reply)]
        }
    }

    private func send(_ draft: String, answer: (String) async throws -> [TranscriptEntry]) async -> Bool {
        let prompt = draft.trimmingCharacters(in: .whitespacesAndNewlines)
        guard storageAvailable, !sending, !prompt.isEmpty else { return false }
        sending = true
        pendingPrompt = prompt
        error = nil
        defer {
            pendingPrompt = nil
            pendingReply = ""
            sending = false
        }
        do {
            let turn = try await answer(prompt)
            try Task.checkCancellation()
            let updated = entries + turn
            try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
            try JSONEncoder().encode(updated).write(to: file, options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
            entries = updated
            return true
        } catch {
            self.error = error.localizedDescription
            return false
        }
    }
}
