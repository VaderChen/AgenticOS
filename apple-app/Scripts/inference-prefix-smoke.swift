// 以實際 GGUF 比對重用前綴與重新計算的回覆。參數為模型目錄 JSON 與該目錄列出的權重檔。
// 可另提供已安裝的 Neural Engine 模型目錄，驗證兩個推論後端在同一程序內切換。
// 在 apple-app 目錄下，將 LLAMA_FRAMEWORK_DIR 指向 llama.xcframework 內的 macOS 目錄。
// xcrun swiftc -swift-version 5 -F "$LLAMA_FRAMEWORK_DIR" -framework llama \
//   -Xlinker -rpath -Xlinker "$LLAMA_FRAMEWORK_DIR" \
//   Sources/{AppleDisplayTools,LinuxRuntime,Conversation,ResponsesClient,LocalInference,NeuralEngineInference,LocalModels}.swift \
//   Scripts/inference-prefix-smoke.swift -o .build/inference-prefix-smoke
// .build/inference-prefix-smoke /path/to/local-models.json /path/to/model.gguf [/path/to/neural-model-directory]
import Foundation

@main
struct InferencePrefixSmoke {
    @MainActor
    static func main() async {
        do {
            try await verify()
            await LocalInference.shared.unload()
            print("通過相同提問、輸入過長、取消、分支對話、切換對話與釋放快取測試。")
        } catch {
            await LocalInference.shared.unload()
            FileHandle.standardError.write(Data("測試失敗：\(error.localizedDescription)\n".utf8))
            exit(1)
        }
    }

    private static func verify() async throws {
        let arguments = CommandLine.arguments
        guard (3...4).contains(arguments.count) else {
            throw failure("請提供模型目錄 JSON、GGUF 權重檔路徑，以及選用的 Neural Engine 模型目錄。")
        }
        let catalog = try Data(contentsOf: URL(fileURLWithPath: arguments[1]))
        let weights = URL(fileURLWithPath: arguments[2])
        let models = try JSONDecoder().decode([LocalModel].self, from: catalog)
        guard let model = models.first(where: { $0.files.count == 1 && $0.weight.path == weights.lastPathComponent }) else {
            throw failure("模型目錄中找不到指定的權重檔。")
        }

        func neuralReply(in directory: URL) async throws -> String {
            guard let neural = LocalModel.available().first(where: { $0.usesNeuralEngine }) else {
                throw failure("此裝置無法執行 Neural Engine 測試。")
            }
            let result = try await LocalInference.shared.reply(to: "只回覆「收到」。", history: [], conversation: temporaryConversation(),
                                                               model: neural, file: directory)
            guard let round = result.usage?.first, let input = round.input, let output = round.output,
                  let cached = round.cached, input > 0, output > 0, cached == 0 else {
                throw failure("Neural Engine 新對話的用量不符。")
            }
            print("Neural Engine 輸入", input, "重用前綴", cached, "生成", output)
            return result.text
        }
        let neuralDirectory = arguments.count == 4 ? URL(fileURLWithPath: arguments[3], isDirectory: true) : nil
        let beforeSwitch: String?
        if let neuralDirectory { beforeSwitch = try await neuralReply(in: neuralDirectory) }
        else { beforeSwitch = nil }

        let question = "只用兩個字回答，色卡值是什麼？"
        func reply(_ history: [TranscriptEntry], _ session: URL, prompt: String = question) async throws -> String {
            let result = try await LocalInference.shared.reply(to: prompt, history: history, conversation: session,
                                                 model: model, file: weights)
            guard result.kind == .assistant, result.usage?.count == 1,
                  let round = result.usage?.first, let input = round.input, let output = round.output,
                  let cached = round.cached, input > cached, output > 0, round.reasoning == nil else {
                throw failure("缺少本機推論用量。")
            }
            print("本機推論輸入", input, "重用前綴", cached, "生成", output)
            return result.text
        }
        let blue = [TranscriptEntry(kind: .user, text: String(repeating: "色卡值是藍色。", count: 65)),
                    TranscriptEntry(kind: .assistant, text: "好的。")]
        let black = [TranscriptEntry(kind: .user, text: "色卡值是黑色。"),
                     TranscriptEntry(kind: .assistant, text: "好的。")]
        let session = temporaryConversation()
        let first = try await reply(blue, session)
        guard try await reply(blue, session) == first else { throw failure("重送相同提問後回覆不一致。") }
        do {
            _ = try await reply([], session, prompt: String(repeating: "a", count: 70_000))
            throw failure("超長提問未被拒絕。")
        } catch LocalModelError.promptTooLong {}
        // 位元組數仍可接受，但分詞後超過上下文。必須分辨可刪的歷史與不可刪的最新問題。
        let overTokenBudget = (0..<2_500).map(String.init).joined(separator: ",")
        do {
            _ = try await reply([], session, prompt: overTokenBudget)
            throw failure("分詞後超出上下文的單一提問未被拒絕。")
        } catch LocalModelError.promptTooLong {}
        do {
            _ = try await Task {
                withUnsafeCurrentTask { $0?.cancel() }
                return try await reply(black, session)
            }.value
            throw failure("已取消的提問仍傳回結果。")
        } catch is CancellationError {}

        guard try await reply(blue, session) == first else { throw failure("取消後未能還原對話。") }
        let branched = try await reply(black, session)
        let independent = try await reply(black, temporaryConversation())
        guard branched == independent, branched != first else { throw failure("改寫歷史或切換對話後的回覆有誤。") }
        let oldTurn = [TranscriptEntry(kind: .user, text: overTokenBudget),
                       TranscriptEntry(kind: .assistant, text: "好的。")]
        guard try await reply(oldTurn + black, temporaryConversation()) == independent else {
            throw failure("裁切超出 token 預算的歷史後，回覆未保留最新一輪的內容。")
        }
        await LocalInference.shared.releaseContext()
        guard try await reply(blue, session) == first else { throw failure("釋放快取後的回覆不一致。") }
        try await checkConversationTiming(model: model, file: weights)
        if let neuralDirectory, let beforeSwitch {
            guard try await neuralReply(in: neuralDirectory) == beforeSwitch else {
                throw failure("切回 Neural Engine 後，相同提問的回覆不一致。")
            }
            print("通過 Neural Engine、GGUF 及切回 Neural Engine 的推論測試。")
        }
    }

    @MainActor
    private static func checkConversationTiming(model: LocalModel, file: URL) async throws {
        let directory = temporaryConversation()
        defer { try? FileManager.default.removeItem(at: directory) }
        let conversation = Conversation(directory: directory)
        var previewed = false
        let sent = await conversation.send("請用繁體中文列出四季的名稱。", model: model, file: file) { text in
            previewed = text.contains(where: { !$0.isWhitespace })
        }
        guard sent, let timing = conversation.usage.latestTiming, timing.toolWaitMS == 0,
              timing.retryWaitMS == 0, timing.summaryMS == 0, timing.durationMS > 0,
              (timing.firstPreviewMS != nil) == previewed,
              (timing.firstPreviewMS ?? 0) <= timing.durationMS else {
            throw failure("離線推論預覽和回覆耗時不符。")
        }
        let reopened = Conversation(directory: directory)
        guard reopened.usage.latestTiming == timing, reopened.usage.timingTotal?.replies == 1,
              reopened.turnPage(filter: nil, cursor: nil, limit: 1,
                                minimumMS: timing.durationMS)?.items.first?.timing == timing else {
            throw failure("離線推論重開後無法依耗時找到同一筆回覆。")
        }
        print("本機推論與重開後的回覆計時通過", timing.fields)
    }

    private static func temporaryConversation() -> URL {
        FileManager.default.temporaryDirectory.appending(path: UUID().uuidString)
    }

    private static func failure(_ message: String) -> NSError {
        NSError(domain: "AgenticOS.InferencePrefixSmoke", code: 1, userInfo: [NSLocalizedDescriptionKey: message])
    }
}
