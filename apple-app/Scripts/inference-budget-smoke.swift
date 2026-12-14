import Foundation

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
        try await checkToolRounds()
        try await checkToolBatch()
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
        if let model = data["model"] as? String, model.hasPrefix("mixed-") {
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
    let entries = try await client.answer(prompt: "計算", history: [], settings: settings("fixture"), guest: bridge) {
        progress.append($0)
    }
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
    do {
        _ = try await client.answer(prompt: "無效", history: [], settings: settings("batch-invalid"), guest: bridge)
        preconditionFailure()
    } catch ProviderError.invalidResponse { precondition(sent == 0) }
    let entries = try await client.answer(prompt: "批次", history: [], settings: settings("batch"), guest: bridge) {
        progress.append($0)
    }
    precondition(sent == 3 && progress.count == 3 && pending.count == 2)
    precondition(entries.filter { $0.kind == .tool }.map(\.text) == ["2","3","2","5"])
    hold = true
    capacity.set(1)
    let task = Task { [bridge] in
        try await client.answer(prompt: "取消", history: [], settings: settings("batch"), guest: bridge)
    }
    let end = ContinuousClock.now.advanced(by: .seconds(2))
    while sent < 4 && ContinuousClock.now < end { try await Task.sleep(for: .milliseconds(2)) }
    task.cancel()
    do { _ = try await task.value; preconditionFailure() }
    catch is CancellationError { precondition(sent == 4) }
    print("同輪工具去重、Unicode 位元組區分、動態補位、反序回覆、整批檢查與取消通過。")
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
    let entries = try await ResponsesClient(configuration: configuration).answer(
        prompt: "調整更新率", history: [],
        settings: ProviderSettings(baseURL: "http://localhost/v1", model: "display", apiKey: ""), guest: guest)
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
    _ = try await ResponsesClient(configuration: config).answer(prompt: "背景開啟計算機", history: [],
        settings: ProviderSettings(baseURL: "http://localhost/v1", model: "workspace", apiKey: ""), guest: guest)
    let expected = group ? ["list-v2","desktop_workspaces","desktop_open_group","desktop_workspaces"]
                         : ["list-v2","list","desktop_workspaces","desktop_open_background","desktop_workspaces"]
    precondition(sent == expected)
    defaults.set(false, forKey: GuestAgentTools.workspacePermission)
    let revoked = await guest.workspaceDefinitions()
    let reply = await guest.call("desktop_open_background", arguments: #"{"id":"calculator","target":"new"}"#)
    precondition(revoked == nil && reply!.contains("error") && sent == expected)
    print("背景桌面工具的預設權限、查詢與啟動順序、撤銷權限通過。")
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
    func start(_ model: String) -> Task<[TranscriptEntry], Error> {
        Task { [bridge] in
            try await client.answer(prompt: "背景工作", history: [],
                settings: ProviderSettings(baseURL: "http://localhost/v1", model: model, apiKey: ""), guest: bridge)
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
    capacity.set(2)
    try await expect([read, "text_stats"])
    finish("text_stats", "3")
    try await Task.sleep(for: .milliseconds(40))
    precondition(pending.map(\.name) == [read])
    finish(read, "0")
    try await expect([write])
    finish(write, "1")
    try await expect([read])
    finish(read, "1")
    _ = try await mixed.value
    // 連續兩筆相同寫入不得合併，其後的重複讀取只需派送一次。
    let repeated = start("mixed-repeat")
    for result in ["1","2"] {
        try await expect([write])
        finish(write, result)
    }
    try await expect([read])
    finish(read, "2")
    _ = try await repeated.value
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
    let beforeWrite = Task { [bridge] in
        try await client.answer(prompt: "取消啟動", history: [],
            settings: ProviderSettings(baseURL: "http://localhost/v1", model: "mixed-repeat", apiKey: ""),
            guest: bridge) { _ in withUnsafeCurrentTask { $0?.cancel() } }
    }
    do { _ = try await beforeWrite.value; preconditionFailure() }
    catch is CancellationError { precondition(pending.isEmpty) }
    let cancelled = start("mixed-reads")
    try await expect([read,"text_stats"])
    cancelled.cancel()
    do { _ = try await cancelled.value; preconditionFailure() }
    catch is CancellationError { precondition(!pending.contains { $0.name == write }) }
    print("混合調度的動態補位、反序回覆、寫入順序、分段去重與取消通過。")
}
