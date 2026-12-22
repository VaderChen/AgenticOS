#if DEBUG && os(macOS)
import Foundation
import SwiftUI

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

    private func chooseModel(_ settings: ProviderSettings, search: String) async throws -> ProviderSettings {
        let models = try await ProviderModels.load(settings)
        let matches = models.matching(search)
        guard matches.count == 1, let id = matches.first else { throw ProviderModels.Failure.invalid }
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        for (name, query, width) in [("models", "", 520), ("filtered", search, 460)] {
            let panel = ProviderModelPanel(settings: settings, models: models, failure: nil, query: .constant(query),
                                           refresh: {}, cancel: {}, select: { _ in })
                .frame(width: CGFloat(width), height: 500)
                .environment(\.locale, Locale(identifier: "zh-Hant"))
                .background(Color(nsColor: .windowBackgroundColor))
            let view = NSHostingView(rootView: panel)
            view.appearance = NSAppearance(named: .aqua)
            view.setFrameSize(view.fittingSize)
            let host = NSWindow(contentRect: view.bounds, styleMask: [.borderless], backing: .buffered, defer: false)
            host.contentView = view
            view.layoutSubtreeIfNeeded()
            host.displayIfNeeded()
            guard let bitmap = view.bitmapImageRepForCachingDisplay(in: view.bounds) else { throw ProviderModels.Failure.invalid }
            view.cacheDisplay(in: view.bounds, to: bitmap)
            guard let png = bitmap.representation(using: .png, properties: [:]) else { throw ProviderModels.Failure.invalid }
            try png.write(to: directory.appending(path: name + ".png"), options: .atomic)
        }
        return ProviderSettings(baseURL: settings.baseURL, model: id, apiKey: settings.apiKey, stream: settings.stream)
    }

    func run(_ conversation: Conversation) async {
        guard !started else { return }
        started = true
        let success: Bool
        switch phase {
        case "send":
            var settings = ProviderSettings(baseURL: environment["AGENTICOS_SMOKE_API"] ?? "",
                                            model: environment["AGENTICOS_SMOKE_MODEL"] ?? "",
                                            apiKey: environment["AGENTICOS_SMOKE_KEY"] ?? "",
                                            stream: environment["AGENTICOS_SMOKE_STREAM"] == "1")
            if let query = environment["AGENTICOS_SMOKE_MODEL_SEARCH"] {
                do { settings = try await chooseModel(settings, search: query) }
                catch {
                    NSLog("無法完成選模測試，%@", error.localizedDescription)
                    return
                }
            }
            let prompt = "請呼叫 linux_uname 工具，告訴我 AgenticOS 的 Linux 客體系統和 CPU 架構。"
            let request = Task { [settings] in
                await conversation.send(prompt, settings: settings, onPreview: { [self] text in
                    guard !text.isEmpty, conversation.pendingReply == text else { return }
                    previewCount += 1
                    if previewCount == 1 {
                        try? FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
                        try? Data(text.utf8).write(to: directory.appending(path: "first-preview.txt"), options: .atomic)
                    }
                }, onTool: { [self] in tools.append($0) })
            }
            if environment["AGENTICOS_SMOKE_CANCEL"] == "retry" {
                for _ in 0..<250 where conversation.usage.retry == nil {
                    try? await Task.sleep(for: .milliseconds(20))
                }
                if let retry = conversation.usage.retry {
                    try? FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
                    try? JSONEncoder().encode(retry.fields).write(to: directory.appending(path: "retry.json"), options: .atomic)
                }
                request.cancel()
            } else if environment["AGENTICOS_SMOKE_CANCEL"] == "1" {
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
                            cleared: conversation.usage.retry == nil && conversation.pendingReply.isEmpty && conversation.pendingPrompt == nil && !conversation.sending)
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
