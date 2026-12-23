import Foundation
import os

@main
struct InferenceBudgetSmoke {
    @MainActor static func main() async throws {
        #if os(macOS)
        if CommandLine.arguments.contains("--test-display-mcp") {
            let suite = "agenticos.test.display." + UUID().uuidString
            let defaults = UserDefaults(suiteName: suite)!
            defer { defaults.removePersistentDomain(forName: suite) }
            AppleDisplayTools(defaults: defaults).serve(writable: CommandLine.arguments.contains("--allow-write"))
            return
        }
        #endif
        if CommandLine.arguments.contains("--mixed-only") {
            try await checkMixedDispatch()
            return
        }
        if CommandLine.arguments.contains("--dispatch-only") {
            try await checkCPUDispatch()
            try await checkToolBatch()
            try await checkToolDelivery()
            try await checkMixedDispatch()
            return
        }
        if CommandLine.arguments.contains("--workspace-only") {
            try await checkWorkspaceTools()
            return
        }
        try await checkDisplayTools()
        if CommandLine.arguments.contains("--display-only") { return }
        try await checkCPUDispatch()
        try await checkWorkspaceTools()
        checkRetryDelay()
        try await checkModelListCancellation()
        try await checkStreamBoundaries()
        try checkConversationUsage()
        try checkReplyTiming()
        try checkConversationTurns()
        try await checkConversationStorage()
        try checkReviewHistory()
        try await checkToolRounds()
        try await checkToolBatch()
        try await checkToolDelivery()
        try await checkMixedDispatch()
        func budget(_ state: ProcessInfo.ThermalState, _ low: Bool = false) -> InferenceBudget {
            InferenceBudget(cores: 8, maximum: 512, thermal: state, lowPower: low)
        }
        let normal = budget(.nominal)
        let low = budget(.nominal, true)
        let hot = budget(.serious)
        let critical = budget(.critical, true)
        precondition([normal, low, hot, critical].map(\.threads) == [4, 2, 2, 1])
        precondition([normal, low, hot, critical].map(\.batch) == [512, 128, 64, 32])
        precondition([normal, low, hot, critical].map(\.idleSeconds) == [300, 60, 30, 5])
        let small = InferenceBudget(cores: 1, maximum: 16, thermal: .nominal, lowPower: false)
        precondition(small.batch == 16 && small.threads == 1)
        precondition(InferencePressure.classify(.normal) == .normal)
        precondition(InferencePressure.classify(.warning) == .warning)
        precondition(InferencePressure.classify([.critical, .warning]) == .critical)
        for level: InferencePressure.Level in [.warning, .critical] {
            let expected = level == .warning ? 128 : 32
            let budget = InferenceBudget(cores: 8, maximum: 512, thermal: .nominal, lowPower: false, pressure: level)
            precondition(budget.batch == expected && budget.idleSeconds == 0)
            precondition(budget.threads == (level == .warning ? 2 : 1))
            let hot = InferenceBudget(cores: 8, maximum: 512, thermal: .critical, lowPower: false, pressure: level)
            precondition(hot.batch == 32 && hot.threads == 1)
            for gpu in [false, true] {
                let allocation = InferenceBudget.allocation(gpu: gpu, pressure: level)
                precondition(allocation.batch == expected && allocation.microbatch == expected)
            }
        }
        precondition(InferenceBudget.allocation(gpu: true, pressure: .normal) == (512, 512))
        precondition(InferenceBudget.allocation(gpu: false, pressure: .normal) == (256, 128))
        var usage = InferenceUsage()
        precondition(usage.requestReclaim())
        usage.begin(pressure: .normal)
        usage.begin(pressure: .normal)
        precondition(!usage.requestReclaim())
        precondition(!usage.end(pressure: .critical))
        precondition(usage.count == 1)
        precondition(usage.end(pressure: .normal))
        usage.begin(pressure: .warning)
        precondition(usage.end(pressure: .normal))
        usage.begin(pressure: .normal)
        precondition(usage.end(pressure: .critical))
        usage.begin(pressure: .normal)
        precondition(!usage.end(pressure: .normal))
        // 縮小批次時仍須等到完整的 UTF-8 字元及輸出標記，保留已顯示的答覆。
        let prefix = Array("計算完成".utf8)
        for end in 1...prefix.count {
            let preview = LocalInference.visiblePreview(Array(prefix.prefix(end)), plain: true)
            precondition(preview == String(bytes: prefix.prefix(end), encoding: .utf8))
        }
        for marker in ["<think>", "</think>"] {
            for length in 1..<marker.count {
                let partial = prefix + marker.utf8.prefix(length)
                precondition(LocalInference.visiblePreview(Array(partial), plain: true) == "計算完成")
            }
        }
        let output = Array("<think>…</think> 計算完成".utf8)
        precondition(LocalInference.visiblePreview(output, plain: false) == "計算完成")
        precondition(LocalInference.visiblePreview(prefix, plain: false) == nil)
        let live = InferenceBudget.current(maximum: 512)
        precondition((1...4).contains(live.threads) && (1...512).contains(live.batch))
        print("本機推論執行緒、批次、記憶體警告、巢狀使用、閒置回收與串流預覽通過。")
    }
}

private final class ModelFixture: URLProtocol, @unchecked Sendable {
    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func stopLoading() {}
    override func startLoading() {
        var body = request.httpBody ?? Data()
        if body.isEmpty, let stream = request.httpBodyStream {
            stream.open()
            defer { stream.close() }
            var bytes = [UInt8](repeating: 0, count: 4096)
            while true {
                let n = stream.read(&bytes, maxLength: bytes.count)
                precondition(n >= 0)
                if n == 0 { break }
                body.append(contentsOf: bytes.prefix(n))
            }
        }
        let data = try! JSONSerialization.jsonObject(with: body) as! [String: Any]
        let names = (data["tools"] as! [[String: Any]]).compactMap { $0["name"] as? String }
        let input = data["input"] as! [[String: Any]]
        let reply: String
        if data["model"] as? String == "delivery" {
            if input.count == 1 {
                let call = ["type":"function_call", "name":"desktop_open_background", "call_id":"w",
                            "arguments": #"{"id":"calculator","target":"new"}"#]
                reply = AppleDisplayTools.encode(["output":[call]])
            } else {
                precondition(input.count == 3)
                reply = #"{"output":[{"type":"message","content":[{"type":"output_text","text":"完成"}]}]}"#
            }
        } else if let model = data["model"] as? String, model.hasPrefix("mixed-") {
            let read = "desktop_workspaces", write = "desktop_open_background"
            let order: [String], expected: [String]
            switch model {
            case "mixed-repeat":
                order = [write, write, read, read]
                expected = ["1","2","2","2"]
            case "mixed-after":
                order = [read, write, read, "text_stats"]
                expected = ["0","1","1","3"]
            default:
                order = [read, "text_stats", write, read]
                expected = ["0","3","1","1"]
            }
            precondition(order.allSatisfy { names.contains($0) })
            if input.count == 1 {
                let calls = order.enumerated().map { i, name in
                    ["type":"function_call", "name":name, "call_id":"m\(i)",
                     "arguments":name == write ? #"{"id":"calculator","target":"new"}"# :
                         name == read ? "{}" : #"{"text":"abc"}"#]
                }
                reply = AppleDisplayTools.encode(["output":calls])
            } else {
                precondition(input.count == 9)
                for i in order.indices {
                    precondition(input[5+i]["call_id"] as? String == "m\(i)")
                    precondition(input[5+i]["output"] as? String == expected[i])
                }
                reply = #"{"output":[{"type":"message","content":[{"type":"output_text","text":"完成"}]}]}"#
            }
        } else if data["model"] as? String == "workspace" {
            let read = "desktop_workspaces", open = "desktop_open_background"
            let group = names.contains("desktop_open_group")
            precondition(names == ["linux_uname", AppleDisplayTools.read, read, open] + (group ? ["desktop_open_group"] : []))
            let args = group ? #"{"ids":"calculator,clock","target":"new"}"# : #"{"id":"calculator","target":"new"}"#
            if input.count == 1 {
                let calls = [read, group ? "desktop_open_group" : open, read].enumerated().map { i, name in
                    ["type":"function_call", "name":name, "call_id":"w\(i)",
                     "arguments": i == 1 ? args : "{}"]
                }
                reply = AppleDisplayTools.encode(["output":calls])
            } else {
                precondition(input.count == 7)
                for i in 0..<3 {
                    precondition(input[4+i]["call_id"] as? String == "w\(i)")
                    precondition(input[4+i]["output"] as? String == (i == 0 ? "1" : "2"))
                }
                reply = #"{"output":[{"type":"message","content":[{"type":"output_text","text":"完成"}]}]}"#
            }
        } else if data["model"] as? String == "display" {
            precondition(names == ["linux_uname", AppleDisplayTools.read, AppleDisplayTools.write])
            if input.count == 1 {
                let calls = [AppleDisplayTools.read, AppleDisplayTools.write, AppleDisplayTools.read].enumerated().map { i, name in
                    ["type":"function_call", "name":name, "call_id":"d\(i)",
                     "arguments": i == 1 ? #"{"refresh":"limit30","scaling":"pixel"}"# : "{}"]
                }
                reply = AppleDisplayTools.encode(["output":calls])
            } else {
                precondition(input.count == 7)
                for i in 0..<3 {
                    let item = input[4+i]
                    precondition(item["call_id"] as? String == "d\(i)")
                    let result = try! JSONSerialization.jsonObject(with: Data((item["output"] as! String).utf8)) as! [String: Any]
                    precondition(result["refresh"] as? String == (i == 0 ? "automatic" : "limit30"))
                    precondition(result["scaling"] as? String == (i == 0 ? "smooth" : "pixel"))
                }
                reply = #"{"output":[{"type":"message","content":[{"type":"output_text","text":"完成"}]}]}"#
            }
        } else if let model = data["model"] as? String, model.hasPrefix("batch") {
            let values = ["é", "e\u{301}", "é", "abcde"]
            if input.count == 1 {
                let calls = values.enumerated().map { i, value in
                    ["type":"function_call", "name":"text_stats",
                     "call_id":model == "batch-invalid" && i == 3 ? "c0" : "c\(i)",
                     "arguments":"{\"text\":\"\(value)\"}"]
                }
                reply = String(decoding: try! JSONSerialization.data(withJSONObject: ["output":calls]), as: UTF8.self)
            } else {
                precondition(input.count == 9)
                for (i, value) in values.enumerated() {
                    let item = input[5+i]
                    precondition(item["type"] as? String == "function_call_output")
                    precondition(item["call_id"] as? String == "c\(i)")
                    precondition(item["output"] as? String == String(value.utf8.count))
                }
                reply = #"{"output":[{"type":"message","content":[{"type":"output_text","text":"完成"}]}]}"#
            }
        } else if data["model"] as? String == "legacy" {
            precondition(names == ["linux_uname"])
            reply = #"{"output":[{"type":"message","content":[{"type":"output_text","text":"舊版"}]}]}"#
        } else if input.count == 1 {
            precondition(names == ["linux_uname", "text_stats", "calculate"])
            reply = #"{"output":[{"type":"function_call","call_id":"c1","name":"calculate","arguments":"{\"expression\":\"6*7\"}"}]}"#
        } else {
            precondition(input.count == 3 && input[1]["call_id"] as? String == "c1")
            precondition(input[2]["type"] as? String == "function_call_output")
            precondition(input[2]["call_id"] as? String == "c1" && input[2]["output"] as? String == "42")
            reply = #"{"output":[{"type":"message","content":[{"type":"output_text","text":"答案是 42"}]}]}"#
        }
        client!.urlProtocol(self, didReceive: HTTPURLResponse(url: request.url!, statusCode: 200,
                            httpVersion: nil, headerFields: nil)!, cacheStoragePolicy: .notAllowed)
        client!.urlProtocol(self, didLoad: Data(reply.utf8))
        client!.urlProtocolDidFinishLoading(self)
    }
}

// 回傳一段尚未結束的清單，確認關閉選單會中止網路讀取。
// 同一個用戶端交錯接收資料，覆蓋前綴、換行、UTF-8 及回覆容量邊界。
private final class StreamFixture: URLProtocol, @unchecked Sendable {
    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func stopLoading() {}
    override func startLoading() {
        let url = request.url!
        let mode = url.deletingLastPathComponent().lastPathComponent
        let plain = mode.hasPrefix("json")
        let headers = ["Content-Type": plain ? "application/json" : "text/event-stream"]
        let response = HTTPURLResponse(url: url, statusCode: 200, httpVersion: nil, headerFields: headers)!
        client!.urlProtocol(self, didReceive: response, cacheStoragePolicy: .notAllowed)
        let text = "蘋果🍎與橘子-\(mode)"
        let body = #"{"status":"completed","output":[{"type":"message","content":[{"type":"output_text","text":"\#(text)"}]}]}"#
        let final = "data:" + #"{"type":"response.completed","response":\#(body)}"# + "\r\r"
        if let step = Int(mode) {
            let delta = "data: " + #"{"type":"response.output_text.delta","# + "\r\ndata: " + #""delta":"\#(text)"}"#
            let packet = Data(("\u{feff}" + delta + "\r\n\r\n:心跳\r忽略\n\nid: 2\n\n" + final).utf8)
            for start in stride(from: 0, to: packet.count, by: step) {
                client!.urlProtocol(self, didLoad: packet.subdata(in: start..<min(start + step, packet.count)))
            }
        } else {
            let tail = Data((plain ? body : final).utf8)
            let size = (8 << 20) + (mode.hasSuffix("over") ? 1 : 0) - tail.count
            var padding = Data(repeating: 32, count: size)
            if !plain { padding[0] = 58; padding[size - 1] = 10 }
            client!.urlProtocol(self, didLoad: padding)
            client!.urlProtocol(self, didLoad: tail + (mode == "early" ? Data(":尾端心跳\n".utf8) : Data()))
        }
        client!.urlProtocolDidFinishLoading(self)
    }
}

private func checkStreamBoundaries() async throws {
    let config = URLSessionConfiguration.ephemeral
    config.protocolClasses = [StreamFixture.self]
    let client = ResponsesClient(configuration: config)
    try await withThrowingTaskGroup(of: Void.self) { group in
        for mode in ["1", "2", "3", "4", "5", "6", "7", "8", "9", "13", "63", "4096",
                     "early", "sse-over", "json", "json-over"] {
            group.addTask {
                let settings = ProviderSettings(baseURL: "http://localhost/\(mode)", model: mode, apiKey: "", stream: true)
                let preview = OSAllocatedUnfairLock(initialState: [String]())
                do {
                    let entries = try await client.answer(prompt: mode, history: [], settings: settings,
                        onPreview: { value in preview.withLock { $0.append(value) } })
                    let expected = "蘋果🍎與橘子-\(mode)"
                    precondition(!mode.hasSuffix("over") && entries.last?.text == expected)
                    precondition(preview.withLock { $0 } == (Int(mode) == nil ? [] : [expected]))
                } catch ProviderError.invalidResponse where mode.hasSuffix("over") {}
            }
        }
        try await group.waitForAll()
    }
    print("交錯接收、分段 BOM、多行事件、跨段 UTF-8、三種換行與 JSON、串流 8 MiB 邊界通過。")
}

private final class PendingModelList: URLProtocol, @unchecked Sendable {
    static let started = OSAllocatedUnfairLock(initialState: false)
    static let stopped = OSAllocatedUnfairLock(initialState: false)

    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func startLoading() {
        precondition(request.httpMethod == "GET" && request.url?.path == "/v1/models")
        client!.urlProtocol(self, didReceive: HTTPURLResponse(url: request.url!, statusCode: 200,
                            httpVersion: nil, headerFields: nil)!, cacheStoragePolicy: .notAllowed)
        client!.urlProtocol(self, didLoad: Data(#"{"data":["#.utf8))
        Self.started.withLock { $0 = true }
    }
    override func stopLoading() { Self.stopped.withLock { $0 = true } }
}

private func checkModelListCancellation() async throws {
    let configuration = URLSessionConfiguration.ephemeral
    configuration.protocolClasses = [PendingModelList.self]
    let settings = ProviderSettings(baseURL: "http://localhost/v1", model: "", apiKey: "")
    let task = Task { try await ProviderModels.load(settings, configuration: configuration) }
    func waitForSignal(_ signal: OSAllocatedUnfairLock<Bool>) async throws {
        for _ in 0..<200 {
            if signal.withLock({ $0 }) { return }
            try await Task.sleep(for: .milliseconds(10))
        }
        preconditionFailure("未在期限內收到網路狀態變更")
    }
    try await waitForSignal(PendingModelList.started)
    task.cancel()
    do {
        _ = try await task.value
        preconditionFailure("取消清單讀取後不可回傳結果")
    } catch is CancellationError {}
    try await waitForSignal(PendingModelList.stopped)
    print("未選模型前讀取清單及中途取消通過。")
}

private func checkRetryDelay() {
    let now = Date(timeIntervalSince1970: 0.25)
    func delay(_ value: String?) -> Int? { ModelRetry.delay(value, minimum: 350, now: now) }
    precondition(delay(nil) == 350 && delay("0") == 350 && delay(" 5 ") == 5000)
    precondition(delay("Thu, 01 Jan 1970 00:00:02 GMT") == 1750)
    precondition(delay("Wed, 31 Dec 1969 23:59:59 GMT") == 350)
    for invalid in ["", "-1", "6", "+1", "0.1", "2, 3", "18446744073709551616",
                    "Thu, 01 Jan 1970 00:00:06 GMT", "Fri, 01 Jan 1970 00:00:01 GMT"] {
        precondition(delay(invalid) == nil)
    }
    print("模型重試的秒數、日期、過期、過長、格式與溢位檢查通過。")
}

@MainActor
private func checkReplyTiming() throws {
    let start = ContinuousClock.now
    func at(_ ms: Int) -> ContinuousClock.Instant { start.advanced(by: .milliseconds(ms)) }
    let clock = ReplyClock(start: start)
    clock.enter(.summary, at: at(10))
    clock.enter(.retry, at: at(120))
    clock.enter(.summary, at: at(470))
    clock.enter(.response, at: at(510))
    clock.preview("工具輪文字", at: at(530))
    clock.enter(.tools, at: at(600))
    clock.enter(.tools, at: at(620))
    clock.enter(.response, at: at(770))
    clock.enter(.response, at: at(800))
    clock.enter(.tools, at: at(830))
    clock.enter(.response, at: at(960))
    clock.preview(" \n", at: at(970))
    precondition(clock.finish(at: at(980)).firstPreviewMS == nil)
    clock.preview("回退前", at: at(985))
    clock.preview("", at: at(988))
    clock.preview("回", at: at(990))
    clock.preview("回覆", at: at(1100))
    let timing = clock.finish(at: at(1250))
    precondition(timing == ReplyTiming(durationMS: 1250, firstPreviewMS: 990, summaryMS: 150, toolWaitMS: 300, retryWaitMS: 350))
    let direct = ReplyClock(start: start).finish(at: at(1000))
    precondition(direct.fields["first_preview_ms"] is NSNull)
    let old = TranscriptEntry(kind: .assistant, text: "舊資料")
    let one = TranscriptEntry(kind: .assistant, text: "回覆", timing: timing)
    let two = TranscriptEntry(kind: .assistant, text: "另一筆", timing: direct)
    var history = [old, one, old, two]
    var index = ConversationTurns(), usage = ConversationUsage()
    index.append(history, updating: &usage)
    let saved = try JSONEncoder().encode(usage)
    let decoded = try JSONDecoder().decode(ConversationUsage.self, from: saved)
    let totals = decoded.timingTotal!
    precondition(decoded.latestTiming == direct && totals.replies == 2 && totals.previews == 1)
    precondition(totals.duration == 2250 && totals.longest == 1250 && totals.summary == 150 && totals.toolWait == 300 && totals.retryWait == 350)
    precondition(totals.fields["average_ms"] as? UInt64 == 1125 && totals.fields["average_first_preview_ms"] as? UInt64 == 990)
    let first = index.page(in: history, filter: .incomplete, cursor: nil, limit: 1, minimumMS: 1000)!
    precondition(first.items.map(\.id) == [4] && first.next != nil)
    let plain = index.page(in: history, filter: nil, cursor: nil, limit: 2)!
    precondition(index.page(in: history, filter: nil, cursor: plain.next, limit: 1, minimumMS: 1000) == nil)
    precondition(index.page(in: history, filter: nil, cursor: first.next, limit: 1, minimumMS: 999) == nil)
    index.append([two, old], updating: &usage)
    history += [two, old]
    let next = index.page(in: history, filter: nil, cursor: first.next, limit: 1)!
    precondition(next.items.map(\.id) == [2] && next.minimumMS == 1000 && next.filter == .incomplete && next.next == nil)
    precondition(usage.latestTiming == nil && usage.timingTotal?.replies == 3)
    precondition(index.page(in: history, filter: nil, cursor: nil, limit: 2, minimumMS: 1251)!.items.isEmpty)
    for bad: Any in [true, 0, -1, 4_294_967_296, 1.5, "3", NSNull()] as [Any] {
        precondition(ConversationTurns.Query(arguments: ["min_duration_ms": bad]) == nil)
    }
    precondition(ConversationTurns.Query(arguments: ["min_duration_ms": UInt32.max])?.minimumMS == UInt32.max)
    print("回覆計時、跨批次等待、首段預覽、缺值分母、篩選門檻、跨新增續頁和儲存還原通過。")
}

private func checkConversationStorage() async throws {
    let root = FileManager.default.temporaryDirectory.appending(path: UUID().uuidString)
    try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
    defer { try? FileManager.default.removeItem(at: root) }
    let file = root.appending(path: "conversation.json")
    let raw = String(repeating: "私密/工具/原文\n🧾\u{0}e\u{301}中\\\"⟩", count: 4800)
    let turn = [TranscriptEntry(kind: .user, text: "文件清單"),
                TranscriptEntry(kind: .tool, text: raw, tool: "清單", run: .reused),
                TranscriptEntry(kind: .assistant, text: "收到")]
    let small = [TranscriptEntry(kind: .user, text: "請再試"),
                 TranscriptEntry(kind: .assistant, text: "完成")]
    var archive = ConversationArchive()
    let initial = try archive.load(file)
    precondition(initial.isEmpty && archive.storage.entries == 0)
    // 短文字和不適合壓縮的輸出原樣保留，長篇使用者訊息也不進工具統計。
    let plainFile = root.appending(path: "一般.json")
    var seed: UInt64 = 37
    let noise = String(decoding: (0..<16384).map { _ -> UInt8 in
        seed = seed &* 6364136223846793005 &+ 1
        return UInt8((seed >> 32) % 95 + 32)
    }, as: UTF8.self)
    let mixed = [TranscriptEntry(kind: .tool, text: String(repeating: "x", count: 4095)),
                 TranscriptEntry(kind: .tool, text: noise), TranscriptEntry(kind: .user, text: raw)]
    var plain = ConversationArchive()
    try plain.append(mixed, after: [], to: plainFile)
    precondition(plain.storage.compressedTools == 0 && plain.storage.toolBytes == 4095 + noise.utf8.count)
    let exact = try plain.load(plainFile)
    precondition(exact == mixed && plain.storage.entries == 3 && plain.storage.storedToolBytes == plain.storage.toolBytes)
    try FileManager.default.removeItem(at: plainFile)
    try archive.append(turn, after: initial, to: file)
    let before = try Data(contentsOf: file)
    precondition(archive.storage.entries == 3 && archive.storage.compressedTools == 1)
    precondition(archive.storage.toolBytes == raw.utf8.count && archive.storage.storedToolBytes < raw.utf8.count / 2)
    precondition(!archive.storage.incremental && archive.storage.lastWriteBytes == before.count)
    precondition(before.range(of: Data("私密/工具/原文".utf8)) != nil)
    var loaded = ConversationArchive()
    var history = try loaded.load(file)
    precondition(history == turn && history[1].text.utf8.elementsEqual(raw.utf8))
    for _ in 0..<5 {
        try loaded.append(small, after: history, to: file)
        history += small
        let bytes = try Data(contentsOf: file)
        if loaded.storage.incremental {
            precondition(bytes.starts(with: before.dropLast()))
            precondition(loaded.storage.lastWriteBytes! < 512)
        }
        let entries = try JSONDecoder().decode([TranscriptEntry].self, from: bytes)
        precondition(entries == history && entries[1].text.utf8.elementsEqual(raw.utf8))
    }
    let saved = try Data(contentsOf: file)
    // 舊對話實例、取消儲存、連結替換及截斷都不得覆蓋已提交內容。
    do { try archive.append(small, after: turn, to: file); preconditionFailure() }
    catch let error as CocoaError { precondition(error.code == .fileWriteFileExists) }
    let writing = Task {
        withUnsafeCurrentTask { $0?.cancel() }
        try loaded.append(small, after: history, to: file)
    }
    do { try await writing.value; preconditionFailure() } catch is CancellationError {}
    let same = try Data(contentsOf: file)
    let files = try FileManager.default.contentsOfDirectory(atPath: root.path)
    precondition(same == saved && files == ["conversation.json"])
    let original = root.appending(path: "原始.json")
    try FileManager.default.moveItem(at: file, to: original)
    try FileManager.default.createSymbolicLink(at: file, withDestinationURL: original)
    var rejected = ConversationArchive()
    precondition((try? rejected.load(file)) == nil)
    try FileManager.default.removeItem(at: file)
    try Data(saved.dropLast()).write(to: file)
    precondition((try? rejected.load(file)) == nil)
    let invalid = try Data(contentsOf: file)
    precondition(invalid == saved.dropLast())
    for body in [Data("[]".utf8), Data("[ \n ]\n".utf8), before + Data("\n".utf8)] {
        try body.write(to: file)
        var plain = ConversationArchive()
        let legacy = try plain.load(file)
        try plain.append(small, after: legacy, to: file)
        let reloaded = try JSONDecoder().decode([TranscriptEntry].self, from: Data(contentsOf: file))
        precondition(reloaded == legacy + small && !plain.storage.incremental)
    }
    print("對話儲存、舊格式、原始 UTF-8、重複追加、取消、外部替換、連結與截斷保護通過")
}


private func checkConversationTurns() throws {
    var index = ConversationTurns()
    var usage = ConversationUsage()
    var entries = [TranscriptEntry]()
    let full = ModelRound(input: 10, prefix: 2, output: 5)
    var retried = full
    retried.retries = 2
    retried.retryDelayMS = 1350
    let inputOnly = ModelRound(usage: ["input_tokens": 20])
    let missing = ModelRound(usage: nil)
    for i in 1...513 {
        entries.append(TranscriptEntry(kind: .user, text: "私密文字"))
        if i.isMultiple(of: 3) {
            entries.append(TranscriptEntry(kind: .tool, text: "私密輸出", tool: "私密工具",
                                           run: .executed(milliseconds: UInt32(i), failed: i.isMultiple(of: 5))))
        }
        if i.isMultiple(of: 4) { entries.append(TranscriptEntry(kind: .tool, text: "", run: .reused)) }
        let first = i.isMultiple(of: 8) ? retried : full
        let rounds = i == 1 ? nil : i.isMultiple(of: 7) ? [first, inputOnly, missing] : [first]
        entries.append(TranscriptEntry(kind: .assistant, text: "私密回覆", usage: rounds))
    }
    index.append(entries, updating: &usage)
    let stored = entries
    let report = index.page(in: entries, filter: .all, cursor: nil, limit: 20)!
    precondition(report.items.map(\.id) == Array((494...513).reversed()))
    let json = AppleDisplayTools.encode(report.fields)
    precondition(!json.contains("私密") && json.utf8.count <= 32768)
    let cursor = report.next!
    let newest = [TranscriptEntry(kind: .user, text: ""), TranscriptEntry(kind: .assistant, text: "", usage: [full])]
    index.append(newest, updating: &usage)
    entries += newest
    let next = index.page(in: entries, filter: nil, cursor: cursor, limit: 3)!
    precondition(next.items.map(\.id) == [493,492,491])
    precondition(index.page(in: entries, filter: .failed, cursor: cursor, limit: 3) == nil)
    precondition(index.page(in: entries, filter: nil, cursor: cursor + "x", limit: 3) == nil)
    precondition(index.page(in: entries, filter: nil, cursor: nil, limit: 21) == nil)
    var other = ConversationTurns(), otherUsage = ConversationUsage()
    other.append(stored, updating: &otherUsage)
    precondition(other.page(in: stored, filter: nil, cursor: cursor, limit: 12) == nil)
    for filter in ConversationTurns.Filter.allCases {
        let expected = (1...514).reversed().filter { i in
            switch filter {
            case .all: true
            case .tools: i.isMultiple(of: 3) || i.isMultiple(of: 4)
            case .failed: i.isMultiple(of: 15)
            case .reused: i.isMultiple(of: 4)
            case .incomplete: i == 1 || i.isMultiple(of: 7)
            case .retried: i.isMultiple(of: 8)
            }
        }
        var found = [Int]()
        var position: String?
        repeat {
            let page = index.page(in: entries, filter: position == nil ? filter : nil, cursor: position, limit: 7)!
            precondition(page.filter == filter && page.items.count <= 7 && !page.items.isEmpty)
            for row in page.items {
                found.append(row.id)
                precondition(row.toolCalls == (row.id.isMultiple(of: 3) ? 1 : 0) + (row.id.isMultiple(of: 4) ? 1 : 0))
                if row.id == 1 { precondition(row.usage == nil) }
                if row.id.isMultiple(of: 7) {
                    precondition(row.usage?.rounds == 3 && row.usage?.input.reported == 2)
                    precondition(row.usage?.input.tokens == 30 && row.usage?.output.reported == 1)
                }
            }
            position = page.next
        } while position != nil && found.count <= 514
        precondition(found == expected)
    }
    for bad: [String: Any] in [["limit": true], ["limit": 0], ["limit": 21], ["limit": "2"],
                                ["limit": 1.5], ["filter": "other"], ["cursor": ""], ["text": true]] {
        precondition(ConversationTurns.Query(arguments: bad) == nil)
    }
    precondition(usage.replies == 514 && usage.tools == 299)
    precondition(usage.total.retries == 128 && usage.total.retryDelayMS == 64 * 1350)
    print("514 輪用量索引、六種篩選、續頁、交錯新增、過期游標、部分回報與隱私檢查通過。")
}

private func checkConversationUsage() throws {
    func decode(_ text: String) throws -> ModelRound {
        ModelRound(usage: try JSONSerialization.jsonObject(with: Data(text.utf8)))
    }
    let missing = ModelRound(usage: nil)
    for value in ["true", "null", "-1", "3.5", "1.0", "4294967296", #""123""#] {
        let invalid = try decode(#"{"input_tokens":\#(value),"completion_tokens":23,"prompt_tokens":12,"cached_input_tokens":1}"#)
        precondition(invalid == missing)
    }
    let partial = try decode(#"{"prompt_tokens":20,"cached_input_tokens":0}"#)
    let full = try decode(#"{"input_tokens":5,"output_tokens":7,"input_tokens_details":{"cached_tokens":6},"reasoning_output_tokens":2}"#)
    let onlyOutput = try decode(#"{"output_tokens":3,"reasoning_output_tokens":4}"#)
    precondition(full.cached == nil && partial.cached == 0 && onlyOutput.reasoning == nil)
    var summary = ConversationUsage()
    summary.append([TranscriptEntry(kind: .assistant, text: "舊回覆"),
                    TranscriptEntry(kind: .user, text: "提問"), TranscriptEntry(kind: .tool, text: "機密"),
                    TranscriptEntry(kind: .assistant, text: "第一次", usage: [partial, full, missing])])
    summary.append([TranscriptEntry(kind: .assistant, text: "第二次", usage: [onlyOutput])])
    precondition(summary.replies == 3 && summary.trackedReplies == 2 && summary.tools == 1)
    let frames = summary.frames(for: "v1\t42\t不要回傳的草稿")
    precondition(frames.map(\.0) == [103,11,11,11,11])
    precondition(frames.map(\.1) == [
        "1\t3\t1", "v1\t42\t1\t0\t0\t0\t0\t0", "output-v1\t42\t1\t1\t3\t0\t0\t0",
        "total-v1\t42\t4\t2\t25\t1\t20\t0", "total-output-v1\t42\t4\t2\t10\t1\t7\t2"
    ])
    for bad in ["", "v1\t0\t", "v1\t42", "v2\t42\t", "v1\t4294967296\t"] {
        precondition(summary.frames(for: bad).count == 1)
    }
    let first = summary.fields
    let latest = first["latest"] as! [String: Any]
    precondition(latest["input_tokens"] is NSNull && latest["reasoning_output_tokens"] is NSNull)
    let restored = try JSONDecoder().decode(ConversationUsage.self, from: JSONEncoder().encode(summary))
    precondition(AppleDisplayTools.encode(restored.fields) == AppleDisplayTools.encode(first))
    summary.append([TranscriptEntry(kind: .assistant, text: "舊回覆")])
    precondition(summary.fields["latest"] is NSNull && summary.frames(for: "v1\t1\t").count == 3)
    print("對話用量、舊紀錄、未回報、部分回報、快取分母、工具回合與桌面封包通過。")
}

@MainActor private func checkReviewHistory() throws {
    let root = FileManager.default.temporaryDirectory.appending(path: UUID().uuidString)
    let file = root.appending(path: "tool-reviews.json")
    defer { try? FileManager.default.removeItem(at: root) }
    func sample(_ state: String, count: Int, replied: Int = 0, writes: Int = 1) throws -> ToolAttempt {
        let fields: [String: Any] = ["status": state, "planned": count, "sent": 1, "coalesced": 0,
            "writes": writes, "writesReplied": writes == 0 ? 0 : replied, "replied": replied, "failed": 0]
        return try JSONDecoder().decode(ToolAttempt.self, from: JSONSerialization.data(withJSONObject: fields))
    }
    func openLog() -> ToolReviewLog {
        var log = ToolReviewLog()
        log.restore(from: file)
        return log
    }
    var log = openLog()
    precondition(log.saved && log.records.isEmpty)
    for number in 1...12 {
        log.store(try sample("cancelled", count: number), at: file)
    }
    let recent = Array((5...12).reversed())
    precondition(log.records.map { $0.attempt.planned } == recent)
    precondition(log.saved && openLog().records == log.records)
    // 尚在執行時不擠掉前一筆。若這次完整結束，磁碟上也要恢復八筆。
    log.store(try sample("running", count: 13), at: file)
    precondition(log.records.count == 8 && log.records.first?.attempt.planned == 12)
    let stopped = Conversation(directory: root)
    precondition(stopped.storageAvailable && stopped.entries.isEmpty && stopped.showToolReview)
    precondition(stopped.usage.attempt == nil && stopped.reviewAttempt?.status == .interrupted)
    precondition(stopped.reviewAttempt?.unconfirmedWrites == 1)
    precondition(stopped.usage.reviews.records.map { $0.attempt.planned } == Array((6...13).reversed()))
    let before = stopped.usage.reviews.records
    precondition(stopped.usage.reviews.pendingCount == 8)
    try stopped.editReviews(.setReviewed(index: 0, value: true), matching: before)
    let marked = stopped.usage.reviews.records
    precondition(marked[0].isReviewed && marked[0].attempt == before[0].attempt && !stopped.showToolReview)
    precondition(stopped.usage.fields["tool_reviews_pending"] as? Int == 7)
    let reopened = Conversation(directory: root)
    precondition(reopened.usage.reviews.records == marked && !reopened.showToolReview)
    precondition(reopened.usage.reviews.visibleIndices(writesOnly: true, pendingOnly: true) == Array(1...7))
    do {
        try reopened.clearReviews(matching: before)
        preconditionFailure("不應清除已變更的紀錄")
    } catch { precondition(openLog().records == marked) }
    try reopened.editReviews(.setReviewed(index: 0, value: false), matching: marked)
    precondition(openLog().records == before && Conversation(directory: root).showToolReview)
    do {
        try stopped.editReviews(.removeReviewed, matching: marked)
        preconditionFailure("不應覆蓋另一份清單的修改")
    } catch { precondition(stopped.usage.reviews.records == marked && openLog().records == before) }
    // 模擬同一份原始會話繼續執行，寫入完成後舊有八筆仍須完整。
    log.store(try sample("running", count: 13, replied: 1), at: file)
    precondition(openLog().records.first?.attempt.unconfirmedWrites == 0)
    log.store(try sample("completed", count: 13, replied: 1), at: file)
    precondition(openLog().records.map { $0.attempt.planned } == recent)
    log.store(try sample("completed", count: 14), at: file)
    log.store(try sample("failed", count: 15, writes: 0), at: file)
    let closed = Conversation(directory: root)
    precondition(!closed.showToolReview && closed.usage.reviews.records.first?.attempt.writes == 0)
    precondition(closed.usage.reviews.records[1].attempt.status == .completed)
    let encoded = try JSONEncoder().encode(closed.usage)
    precondition(encoded.count <= 8192)
    let decoded = try JSONDecoder().decode(ConversationUsage.self, from: encoded)
    precondition(decoded.reviews.records == closed.usage.reviews.records)
    precondition(Conversation(directory: root.appending(path: "other")).usage.reviews.records.isEmpty)
    let snapshot = closed.usage.reviews.records
    try closed.editReviews(.setReviewed(index: 1, value: true), matching: snapshot)
    do {
        try closed.editReviews(.setReviewed(index: 0, value: true), matching: snapshot)
        preconditionFailure("過時的列索引不得套用到新清單")
    } catch { precondition(closed.usage.reviews.records == openLog().records) }
    let edited = closed.usage.reviews
    precondition(edited.visibleIndices(writesOnly: false, pendingOnly: true) == [0, 2, 3, 4, 5, 6, 7])
    precondition(edited.visibleIndices(writesOnly: true, pendingOnly: false) == Array(1...7))
    precondition(edited.visibleIndices(writesOnly: true, pendingOnly: true) == Array(2...7))
    var full = openLog()
    try full.apply(.setReviewed(index: 4, value: true), matching: full.records, at: file)
    full.store(try sample("cancelled", count: 16), at: file)
    precondition(full.pendingCount == 7 && full.records[2].isReviewed)
    precondition(full.records.map { $0.attempt.planned } == [16, 15, 14, 12, 11, 9, 8, 7])
    try full.apply(.removeReviewed, matching: full.records, at: file)
    precondition(openLog().records == full.records && full.records.count == 7 && full.pendingCount == 7)
    // 舊版沒有核對欄位，時間和統計完全相同的兩筆也要能分開標記。
    let same = ToolReviewLog.Record(milliseconds: 42, attempt: try sample("cancelled", count: 2))
    let legacy = try JSONEncoder().encode(["records": [same, same]])
    precondition(!String(decoding: legacy, as: UTF8.self).contains("reviewed"))
    try legacy.write(to: file)
    var duplicate = openLog()
    try duplicate.apply(.setReviewed(index: 1, value: true), matching: duplicate.records, at: file)
    precondition(openLog().records.map(\.isReviewed) == [false, true])
    try duplicate.apply(.setReviewed(index: 0, value: true), matching: duplicate.records, at: file)
    try duplicate.apply(.removeReviewed, matching: duplicate.records, at: file)
    precondition(openLog().saved && openLog().records.isEmpty && duplicate.pendingCount == 0)
    let invalid = try sample("failed", count: -1)
    let corrupt = try JSONEncoder().encode(["records": [ToolReviewLog.Record(milliseconds: 1, attempt: invalid)]])
    for bytes in [corrupt, Data("{".utf8), Data(repeating: 0, count: 8193)] {
        try bytes.write(to: file)
        var damaged = openLog()
        precondition(!damaged.saved && damaged.records.isEmpty)
        damaged.store(try sample("cancelled", count: 16), at: file)
        do {
            try damaged.apply(.setReviewed(index: 0, value: true), matching: damaged.records, at: file)
            preconditionFailure("不應以新標記覆蓋損毀檔案")
        } catch { precondition(damaged.pendingCount == 1) }
        let original = try Data(contentsOf: file)
        precondition(damaged.records.count == 1 && original == bytes && !damaged.saved)
        try damaged.clear(at: file)
        precondition(damaged.saved && damaged.records.isEmpty)
    }
    try FileManager.default.createDirectory(at: file, withIntermediateDirectories: false)
    let child = file.appending(path: "keep")
    try Data().write(to: child)
    var directory = openLog()
    precondition(!directory.saved)
    do {
        try directory.clear(at: file)
        preconditionFailure("誤刪同名目錄")
    } catch { precondition(FileManager.default.fileExists(atPath: child.path)) }
    print("派送紀錄上限、待核對優先、合併篩選、標記與還原、同時刻舊紀錄、過時清單、修改檢查點、正常結束、環境隔離、損毀與同名目錄保護通過。")
}

@MainActor private func checkToolRounds() async throws {
    let configuration = URLSessionConfiguration.ephemeral
    configuration.protocolClasses = [ModelFixture.self]
    let client = ResponsesClient(configuration: configuration)
    var bridge: GuestAgentTools!
    var sent = 0
    bridge = GuestAgentTools { message in
        sent += 1
        let parts = message.components(separatedBy: "\t")
        bridge.receive("unknown\t錯誤")
        if parts[1] == "list" && parts.count == 2 {
            bridge.receive(parts[0] + "\t" + #"{"tools":[{"type":"function","name":"text_stats"}],"next_offset":1}"#)
        } else if parts[1] == "list" {
            precondition(parts[2] == "1")
            bridge.receive(parts[0] + "\t" + #"{"tools":[{"type":"function","name":"calculate"}]}"#)
        } else {
            precondition(parts[1] == "calculate" && parts[2] == #"{"expression":"6*7"}"#)
            bridge.receive(parts[0] + "\t42")
        }
        return true
    }
    defer { bridge = nil }
    func settings(_ name: String) -> ProviderSettings {
        ProviderSettings(baseURL: "http://localhost/v1", model: name, apiKey: "")
    }
    var progress: [String] = []
    let entries = try await client.answer(prompt: "計算", history: [], settings: settings("fixture"), guest: bridge,
                                          onTool: { progress.append($0) })
    precondition(progress == ["calculate"])
    let history = Array(repeating: entries, count: 20).flatMap { $0 }
    for limit in [0, 8, 24, 100] {
        let expected = history.filter { $0.kind != .tool }.suffix(limit)
        precondition(TranscriptEntry.visibleSuffix(history, limit: limit).elementsEqual(expected))
    }
    precondition(entries.count == 3 && entries[1].tool == "calculate" && entries.last?.text == "答案是 42")
    _ = await bridge.definitions()
    let oversized = await bridge.call("calculate", arguments: String(repeating: "字", count: 6000))
    precondition(oversized == nil && sent == 3)
    bridge.close()
    let legacy = try await client.answer(prompt: "測試", history: [], settings: settings("legacy"), guest: bridge)
    precondition(legacy.last?.text == "舊版" && sent == 3)
    // 舊版單頁以及跨頁重複、無效游標和第二頁中斷。
    func fixture(_ pages: [String]) async -> String? {
        var guest: GuestAgentTools!
        var index = 0
        guest = GuestAgentTools { message in
            guard index < pages.count else { return false }
            let id = message.prefix { $0 != "\t" }
            guest.receive(String(id) + "\t" + pages[index])
            index += 1
            return true
        }
        defer { guest = nil }
        let first = await guest.definitions()
        let count = index
        let cached = await guest.definitions()
        precondition(cached == first && index == count)
        return first
    }
    let single = #"{"tools":[{"type":"function","name":"calculate"}]}"#
    let initial = #"{"tools":[{"type":"function","name":"calculate"}],"next_offset":1}"#
    let distinct = #"{"tools":[{"type":"function","name":"text_stats"}]}"#
    let old = await fixture([single])
    precondition(old == single)
    for pages in [[initial], [initial,single], [initial,"{}"],
                  [initial.replacingOccurrences(of: ":1", with: ":true"),distinct],
                  [initial.replacingOccurrences(of: ":1", with: ":2"),distinct]] {
        let rejected = await fixture(pages)
        precondition(rejected == nil)
    }
    var attempts = 0
    let offline = GuestAgentTools { _ in attempts += 1; return false }
    _ = await offline.definitions()
    _ = await offline.definitions()
    precondition(attempts == 1)
    let silent = GuestAgentTools { _ in true }
    let pending = Task { await silent.definitions() }
    await Task.yield()
    pending.cancel()
    let cancelled = await pending.value
    precondition(cancelled == nil)
    print("Responses 工具清單分頁、快取、呼叫識別碼、結果回傳、長度限制及舊版回退通過。")
}


private final class TestCapacity: @unchecked Sendable {
    private let lock = NSLock()
    private var value = 1
    func get() -> Int { lock.withLock { value } }
    func set(_ n: Int) { lock.withLock { value = n } }
}

@MainActor private func checkCPUDispatch() async throws {
    let start = ToolCPUSample(user: 0, system: 0, idle: 0, nice: 0)
    let busy = ToolCPUSample(user: 10000, system: 0, idle: 0, nice: 0)
    let free = ToolCPUSample(user: 10000, system: 0, idle: 10000, nice: 0)
    precondition(start.idleCores(since: start, cores: 8) == nil)
    precondition(busy.idleCores(since: start, cores: 8) == 1)
    precondition(free.idleCores(since: busy, cores: 8) == 8)
    let wrapped = ToolCPUSample(user: UInt32.max - 29, system: 0, idle: UInt32.max - 9, nice: 0)
    precondition(start.idleCores(since: wrapped, cores: 8) == 2)
    #if os(macOS)
    precondition(ToolCPUSample.read() != nil)
    #endif
    guard ProcessInfo.processInfo.activeProcessorCount > 1 else { return }
    let config = URLSessionConfiguration.ephemeral
    config.protocolClasses = [ModelFixture.self]
    let phase = TestCapacity()
    let client = ResponsesClient(configuration: config, cpuSample: {
        switch phase.get() {
        case 1: phase.set(2); return start
        case 2: return busy
        default: return free
        }
    }, toolCapacity: { 2 })
    var bridge: GuestAgentTools!
    var pending = [String]()
    bridge = GuestAgentTools { message in
        let parts = message.components(separatedBy: "\t")
        if parts[1] == "list" {
            bridge.receive(parts[0] + "\t" + #"{"tools":[{"type":"function","name":"text_stats"}]}"#)
        } else {
            let args = try! JSONSerialization.jsonObject(with: Data(parts[2].utf8)) as! [String:String]
            pending.append(parts[0] + "\t" + String(args["text"]!.utf8.count))
        }
        return true
    }
    defer { bridge.close(); bridge = nil }
    let task = Task { [bridge] in
        try await client.answer(prompt: "調度", history: [],
            settings: ProviderSettings(baseURL: "http://localhost/v1", model: "batch", apiKey: ""), guest: bridge)
    }
    defer { task.cancel() }
    func expect(_ n: Int) async throws {
        let deadline = ContinuousClock.now.advanced(by: .seconds(2))
        while pending.count < n && ContinuousClock.now < deadline {
            try await Task.sleep(for: .milliseconds(5))
        }
        precondition(pending.count == n)
    }
    try await expect(1)
    try await Task.sleep(for: .milliseconds(300))
    precondition(pending.count == 1)
    phase.set(3)
    try await expect(2)
    // 最早送出的工作尚未回覆，第三項須等第二項釋出額度。
    try await Task.sleep(for: .milliseconds(300))
    precondition(pending.count == 2)
    bridge.receive(pending.removeLast())
    try await expect(2)
    for output in pending.reversed() { bridge.receive(output) }
    let entries = try await task.value
    precondition(entries.filter { $0.kind == .tool }.map(\.text) == ["2","3","2","5"])
    print("CPU 取樣、計數回繞、滿載降速、等待期間恢復與並行上限通過。")
}

@MainActor private func checkToolBatch() async throws {
    let config = URLSessionConfiguration.ephemeral
    config.protocolClasses = [ModelFixture.self]
    let capacity = TestCapacity()
    let client = ResponsesClient(configuration: config, cpuSample: { nil }, toolCapacity: { capacity.get() })
    func settings(_ model: String) -> ProviderSettings {
        ProviderSettings(baseURL: "http://localhost/v1", model: model, apiKey: "")
    }
    var bridge: GuestAgentTools!
    var pending: [String] = []
    var sent = 0
    var hold = false
    var progress = [String]()
    bridge = GuestAgentTools { message in
        let parts = message.components(separatedBy: "\t")
        if parts[1] == "list" {
            bridge.receive(parts[0] + "\t" + #"{"tools":[{"type":"function","name":"text_stats"}]}"#)
            return true
        }
        sent += 1
        if hold { return true }
        let args = try! JSONSerialization.jsonObject(with: Data(parts[2].utf8)) as! [String:String]
        let output = parts[0] + "\t" + String(args["text"]!.utf8.count)
        if sent == 1 {
            precondition(args["text"]!.utf8.count == 2)
            capacity.set(2)
            bridge.receive(output)
        } else {
            pending.append(output)
            if pending.count == 2 {
                for item in pending.reversed() { bridge.receive(item) }
            }
        }
        return true
    }
    defer { bridge.close(); bridge = nil }
    var attempt = ToolAttempt()
    let observe: ToolObserver = { attempt.record($0) }
    do {
        _ = try await client.answer(prompt: "無效", history: [], settings: settings("batch-invalid"), guest: bridge, observe: observe)
        preconditionFailure()
    } catch ProviderError.invalidResponse { precondition(sent == 0 && attempt == ToolAttempt()) }
    var activity = [ToolActivity]()
    let entries = try await client.answer(prompt: "批次", history: [], settings: settings("batch"), guest: bridge,
                                          onActivity: { activity.append($0) }, onTool: { progress.append($0) }, observe: observe)
    precondition(attempt.planned == 3 && attempt.coalesced == 1 && attempt.sent == 3)
    precondition(attempt.replied == 3 && attempt.writes == 0 && attempt.failed == 0)
    let decoded = try JSONDecoder().decode(ToolAttempt.self, from: JSONEncoder().encode(attempt))
    precondition(decoded == attempt)
    attempt = ToolAttempt()
    precondition(activity.map(\.names.count) == [1, 0, 1, 2, 1, 0])
    precondition(activity.flatMap { $0.names }.allSatisfy { $0 == "text_stats" })
    precondition(activity.compactMap { $0.batch?.completed } == [0,1,1,1,2])
    precondition(activity.compactMap { $0.batch?.fields(running: $0.names.count)["queued"] } == [2,2,1,0,0])
    precondition(activity.dropLast().allSatisfy { $0.batch?.total == 3 && $0.batch?.coalesced == 1 })
    precondition(activity.last?.batch == nil)
    let tools = entries.filter { $0.kind == .tool }
    precondition(tools[2].run == .reused)
    var summary = ConversationUsage()
    summary.append(try JSONDecoder().decode([TranscriptEntry].self, from: JSONEncoder().encode(entries)))
    precondition(summary.toolTotal.executions == 3 && summary.toolTotal.reused == 1)
    precondition(summary.toolTotal.failed == 0 && summary.toolTotal.untracked == 0)
    precondition(summary.latestTools?.executions == 3)
    summary.append([TranscriptEntry(kind: .assistant, text: "沒有工具")])
    precondition(summary.latestTools?.executions == 0 && summary.toolTotal.executions == 3)
    activity.removeAll()
    precondition(sent == 3 && progress.count == 3 && pending.count == 2)
    precondition(entries.filter { $0.kind == .tool }.map(\.text) == ["2","3","2","5"])
    hold = true
    capacity.set(1)
    let task = Task { [bridge] in
        try await client.answer(prompt: "取消", history: [], settings: settings("batch"), guest: bridge,
                                onActivity: { activity.append($0) }, observe: observe)
    }
    let end = ContinuousClock.now.advanced(by: .seconds(2))
    while sent < 4 && ContinuousClock.now < end { try await Task.sleep(for: .milliseconds(2)) }
    task.cancel()
    do { _ = try await task.value; preconditionFailure() }
    catch is CancellationError { precondition(sent == 4) }
    precondition(attempt.planned == 3 && attempt.coalesced == 1 && attempt.unsent == 2)
    precondition(attempt.sent == 1 && attempt.unconfirmed == 1 && attempt.unconfirmedWrites == 0)
    precondition(activity.map(\.names) == [["text_stats"], []] && activity.last?.batch == nil)
    print("執行狀態、統計還原、同輪工具去重、Unicode 位元組區分、動態補位、反序回覆、整批檢查與取消通過。")
}

@MainActor private func checkDisplayTools() async throws {
    let suite = "agenticos.test.display." + UUID().uuidString
    let defaults = UserDefaults(suiteName: suite)!
    defer { defaults.removePersistentDomain(forName: suite) }
    var published = 15
    let guest = GuestAgentTools(display: AppleDisplayTools(defaults: defaults), frameStatistics: {
        ["published_1s": published, "presented_1s": 12]
    }) { _ in false }
    for expected in [15, 18] {
        published = expected
        let result = await guest.call(AppleDisplayTools.read, arguments: "{}")
        let object = try JSONSerialization.jsonObject(with: Data(result!.utf8)) as! [String: Any]
        let frames = object["framebuffer"] as! [String: Int]
        precondition(frames["published_1s"] == expected && frames["presented_1s"] == 12)
    }
    let invalid = await guest.call(AppleDisplayTools.read, arguments: #"{"a":1}"#)
    precondition(invalid!.contains("error") && !invalid!.contains("framebuffer"))
    let initial = guest.displayDefinitions()!
    precondition(initial.contains(AppleDisplayTools.read) && !initial.contains(AppleDisplayTools.write))
    defaults.set(true, forKey: AppleDisplayTools.permissionKey)
    let configuration = URLSessionConfiguration.ephemeral
    configuration.protocolClasses = [ModelFixture.self]
    var attempt = ToolAttempt()
    let entries = try await ResponsesClient(configuration: configuration).answer(
        prompt: "調整更新率", history: [],
        settings: ProviderSettings(baseURL: "http://localhost/v1", model: "display", apiKey: ""), guest: guest,
        observe: { attempt.record($0) })
    precondition(attempt.sent == 3 && attempt.writes == 1 && attempt.unconfirmedWrites == 0)
    precondition(attempt.replied == 3 && attempt.failed == 0 && attempt.unsent == 0)
    precondition(entries.last?.text == "完成")
    defaults.set(false, forKey: AppleDisplayTools.permissionKey)
    let refused = await guest.call(AppleDisplayTools.write, arguments: #"{"refresh":"display","scaling":"keep"}"#)
    precondition(refused!.contains("error") && defaults.string(forKey: AppleDisplayTools.policyKey) == "limit30")
    defaults.set("limit60", forKey: AppleDisplayTools.policyKey)
    let manual = await guest.call(AppleDisplayTools.read, arguments: "{}")
    precondition(manual!.contains("limit60"))
    guest.close()
    let afterClose = await guest.call(AppleDisplayTools.read, arguments: "{}")
    precondition(afterClose == nil)
    print("顯示工具查詢、寫入順序、手動更改、撤銷權限與結束工作階段通過")
}

@MainActor private func checkWorkspaceTools() async throws {
    try await checkWorkspaceTools(group: false)
    try await checkWorkspaceTools(group: true)
}

@MainActor private func checkWorkspaceTools(group: Bool) async throws {
    let suite = "agenticos.test.workspace." + UUID().uuidString
    let defaults = UserDefaults(suiteName: suite)!
    defer { defaults.removePersistentDomain(forName: suite) }
    var sent: [String] = []
    var guest: GuestAgentTools!
    var desktops = 1
    guest = GuestAgentTools(display: AppleDisplayTools(defaults: defaults)) { message in
        let parts = message.components(separatedBy: "\t")
        if parts[1] == "list" { return false }
        precondition(parts[1] == "workspace")
        sent.append(parts[2])
        if parts[2] == "list-v2" {
            guard group else { return false }
            guest.receive(parts[0] + "\t" + #"{"tools":[{"type":"function","name":"desktop_workspaces"},{"type":"function","name":"desktop_open_background"},{"type":"function","name":"desktop_open_group"}]}"#)
        } else if parts[2] == "list" {
            guest.receive(parts[0] + "\t" + #"{"tools":[{"type":"function","name":"desktop_workspaces"},{"type":"function","name":"desktop_open_background"}]}"#)
        } else {
            if parts[2] == (group ? "desktop_open_group" : "desktop_open_background") { desktops += 1 }
            guest.receive(parts[0] + "\t" + String(desktops))
        }
        return true
    }
    defer { guest.close(); guest = nil }
    let hidden = await guest.workspaceDefinitions()
    precondition(hidden == nil && sent.isEmpty)
    defaults.set(true, forKey: GuestAgentTools.workspacePermission)
    let config = URLSessionConfiguration.ephemeral
    config.protocolClasses = [ModelFixture.self]
    var attempt = ToolAttempt()
    _ = try await ResponsesClient(configuration: config).answer(prompt: "背景開啟計算機", history: [],
        settings: ProviderSettings(baseURL: "http://localhost/v1", model: "workspace", apiKey: ""), guest: guest,
        observe: { attempt.record($0) })
    precondition(attempt.sent == 3 && attempt.writes == 1 && attempt.unconfirmedWrites == 0)
    precondition(attempt.replied == 3 && attempt.failed == 0 && attempt.unsent == 0)
    let expected = group ? ["list-v2","desktop_workspaces","desktop_open_group","desktop_workspaces"]
                         : ["list-v2","list","desktop_workspaces","desktop_open_background","desktop_workspaces"]
    precondition(sent == expected)
    defaults.set(false, forKey: GuestAgentTools.workspacePermission)
    let revoked = await guest.workspaceDefinitions()
    let reply = await guest.call("desktop_open_background", arguments: #"{"id":"calculator","target":"new"}"#)
    precondition(revoked == nil && reply!.contains("error") && sent == expected)
    print("背景桌面工具的預設權限、查詢與啟動順序、撤銷權限通過。")
}


// 送出失敗、送出後失聯，以及真的收到錯誤，三者的重試風險不同。
@MainActor private func checkToolDelivery() async throws {
    let suite = "agenticos.test.delivery." + UUID().uuidString
    let defaults = UserDefaults(suiteName: suite)!
    defer { defaults.removePersistentDomain(forName: suite) }
    defaults.set(true, forKey: GuestAgentTools.workspacePermission)
    let config = URLSessionConfiguration.ephemeral
    config.protocolClasses = [ModelFixture.self]
    let client = ResponsesClient(configuration: config)
    for result in ["declined", "lost", #"{"isError":true}"#, #"{"isError":1,"error":null}"#] {
        var guest: GuestAgentTools!
        guest = GuestAgentTools(display: AppleDisplayTools(defaults: defaults)) { message in
            let parts = message.components(separatedBy: "\t")
            guard parts[1] == "workspace" else { return false }
            if parts[2] == "list-v2" {
                guest.receive(parts[0] + "\t" + #"{"tools":[{"type":"function","name":"desktop_workspaces"},{"type":"function","name":"desktop_open_background"},{"type":"function","name":"desktop_open_group"}]}"#)
                return true
            }
            precondition(parts[2] == "desktop_open_background")
            switch result {
            case "declined": return false
            case "lost": guest.close()
            default: guest.receive(parts[0] + "\t" + result)
            }
            return true
        }
        defer { guest.close(); guest = nil }
        var attempt = ToolAttempt()
        _ = try await client.answer(prompt: "開啟計算機", history: [],
            settings: ProviderSettings(baseURL: "http://localhost/v1", model: "delivery", apiKey: ""),
            guest: guest, observe: { attempt.record($0) })
        precondition(attempt.planned == 1 && attempt.sent == attempt.writes)
        precondition(attempt.unsent == (result == "declined" ? 1 : 0))
        precondition(attempt.unconfirmedWrites == (result == "lost" ? 1 : 0))
        precondition(attempt.replied == (result.hasPrefix("{") ? 1 : 0))
        precondition(attempt.failed == (result == #"{"isError":true}"# ? 1 : 0))
    }
    print("拒絕派送、送出後失聯、錯誤回覆與數值型旗標的區分通過。")
}

@MainActor private func checkMixedDispatch() async throws {
    let suite = "agenticos.test.mixed." + UUID().uuidString
    let defaults = UserDefaults(suiteName: suite)!
    defer { defaults.removePersistentDomain(forName: suite) }
    defaults.set(true, forKey: GuestAgentTools.workspacePermission)
    let config = URLSessionConfiguration.ephemeral
    config.protocolClasses = [ModelFixture.self]
    let capacity = TestCapacity()
    let client = ResponsesClient(configuration: config, cpuSample: { nil }, toolCapacity: { capacity.get() })
    let read = "desktop_workspaces", write = "desktop_open_background"
    var bridge: GuestAgentTools!
    var pending: [(name: String, id: String)] = []
    bridge = GuestAgentTools(display: AppleDisplayTools(defaults: defaults)) { message in
        let parts = message.components(separatedBy: "\t")
        let name = parts[1] == "workspace" ? parts[2] : parts[1]
        switch name {
        case "list":
            bridge.receive(parts[0] + "\t" + #"{"tools":[{"type":"function","name":"text_stats"}]}"#)
        case "list-v2":
            bridge.receive(parts[0] + "\t" + #"{"tools":[{"type":"function","name":"desktop_workspaces"},{"type":"function","name":"desktop_open_background"},{"type":"function","name":"desktop_open_group"}]}"#)
        default:
            pending.append((name, parts[0]))
        }
        return true
    }
    defer { bridge.close(); bridge = nil }
    var active = [String]()
    var batch: ToolBatch?
    func start(_ model: String) -> Task<[TranscriptEntry], Error> {
        Task { [bridge] in
            try await client.answer(prompt: "背景工作", history: [],
                settings: ProviderSettings(baseURL: "http://localhost/v1", model: model, apiKey: ""), guest: bridge,
                onActivity: { active = $0.names; batch = $0.batch })
        }
    }
    func expect(_ names: [String]) async throws {
        let deadline = ContinuousClock.now.advanced(by: .seconds(2))
        while pending.count < names.count && ContinuousClock.now < deadline {
            try await Task.sleep(for: .milliseconds(5))
        }
        precondition(pending.map(\.name).sorted() == names.sorted())
    }
    func finish(_ name: String, _ output: String) {
        let item = pending.remove(at: pending.firstIndex { $0.name == name }!)
        bridge.receive(item.id + "\t" + output)
    }
    let mixed = start("mixed-reads")
    try await expect([read])
    precondition(batch == ToolBatch(total: 4, coalesced: 0))
    capacity.set(2)
    try await expect([read, "text_stats"])
    finish("text_stats", "3")
    try await Task.sleep(for: .milliseconds(40))
    precondition(pending.map(\.name) == [read] && active == [read])
    finish(read, "0")
    try await expect([write])
    precondition(batch?.completed == 2 && batch?.total == 4)
    finish(write, "1")
    try await expect([read])
    finish(read, "1")
    _ = try await mixed.value
    // 連續兩筆相同寫入不得合併，其後的重複讀取只需派送一次。
    let repeated = start("mixed-repeat")
    for result in ["1","2"] {
        try await expect([write])
        precondition(batch?.total == 3 && batch?.coalesced == 1)
        finish(write, result)
    }
    try await expect([read])
    finish(read, "2")
    let writes = try await repeated.value.filter { $0.kind == .tool }
    precondition(writes.count == 4 && writes.map(\.run).filter { $0 == .reused }.count == 1)
    precondition(writes.last?.run == .reused && active.isEmpty)
    let after = start("mixed-after")
    try await expect([read])
    finish(read, "0")
    try await expect([write])
    finish(write, "1")
    try await expect([read, "text_stats"])
    finish("text_stats", "3")
    finish(read, "1")
    _ = try await after.value
    // 進度通知切到主執行緒時，使用者仍可能取消尚未送出的寫入。
    var stopped = ToolAttempt()
    let beforeWrite = Task { [bridge] in
        try await client.answer(prompt: "取消啟動", history: [],
            settings: ProviderSettings(baseURL: "http://localhost/v1", model: "mixed-repeat", apiKey: ""),
            guest: bridge, onTool: { _ in withUnsafeCurrentTask { $0?.cancel() } }, observe: { stopped.record($0) })
    }
    do { _ = try await beforeWrite.value; preconditionFailure() }
    catch is CancellationError { precondition(pending.isEmpty) }
    precondition(stopped.unsent == 3 && stopped.coalesced == 1 && stopped.sent == 0 && stopped.writes == 0)
    let cancelled = start("mixed-reads")
    try await expect([read,"text_stats"])
    cancelled.cancel()
    do { _ = try await cancelled.value; preconditionFailure() }
    catch is CancellationError { precondition(!pending.contains { $0.name == write }) }
    precondition(active.isEmpty)
    print("混合調度的動態補位、反序回覆、寫入順序、分段去重與取消通過。")
}
