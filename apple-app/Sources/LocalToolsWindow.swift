#if os(macOS)
import AppKit
import SwiftUI
import UniformTypeIdentifiers

struct LocalTool: Decodable, Identifiable {
    struct Schema: Decodable {
        struct Field: Decodable {
            let description: String?
            let `enum`: [String]?
        }
        let properties: [String: Field]
        let required: [String]
    }
    let name: String
    let description: String
    let inputSchema: Schema
    var id: String { name }
    var fields: [String] {
        let first = ["text", "request", "expression", "from", "to", "action", "mode"]
        let keys = inputSchema.properties.keys
        return first.filter { keys.contains($0) } + keys.filter { !first.contains($0) }.sorted()
    }
    // 只複製欄位名稱與合法選項，不複製表單值、檔案路徑或範例。
    @MainActor static func copyIndex(_ tools: [Self], to board: NSPasteboard) -> Bool {
        guard !tools.isEmpty else { return false }
        let items: [[String: Any]] = tools.map { tool in
            ["id": tool.id.contains(".") ? tool.id : "cli." + tool.id,
             "name": tool.id, "options": tool.inputSchema.properties.mapValues { $0.enum ?? [] }]
        }
        guard let data = try? JSONSerialization.data(withJSONObject: ["tools":items], options: [.sortedKeys]) else {
            return false
        }
        board.clearContents()
        return board.setString(String(decoding: data, as: UTF8.self), forType: .string)
    }

    var change: LocalTextChange? { LocalTextChange(rawValue: name) }
    var schedule: LocalSchedule? { LocalSchedule(rawValue: name) }
    var defaults: [String: String] {
        if let schedule { return schedule.values(example: false) }
        // 缺省值以工具宣告為準。空字串也能代表合法的 JSON 根路徑或選填值。
        var args = inputSchema.properties.mapValues { $0.enum?.first ?? "" }
        if change?.compares == true { args["context"] = "3" }
        if change == .select { args["hunks"] = "1" }
        if name == "json_tools" { args["mode"] = "pretty" }
        if name == "table_tools" || name == "table_query" { args["to"] = "records" }
        if name == "data_codec" { args["to"] = "base64" }
        return args
    }
}

struct LocalToolFailure: LocalizedError {
    let errorDescription: String?
    init(_ text: String) { errorDescription = text }
}

actor LocalToolRunner {
    static let bundled = Bundle.main.bundleURL.appending(path: "Contents/Helpers/agenticos-apple-tools")
    private let executable: URL
    init(executable: URL = bundled) { self.executable = executable }

    // 保留呼叫端的標準輸入、輸出及結束碼，不啟動桌面或取得單一實例鎖。
    static func forward(_ args: [String]) -> Never {
        var argv = ([bundled.path] + args).map { strdup($0) } + [nil]
        guard argv.dropLast().allSatisfy({ $0 != nil }) else { exit(EXIT_FAILURE) }
        execv(bundled.path, &argv)
        perror("agenticos-apple-tools")
        exit(EXIT_FAILURE)
    }

    private func run(_ arguments: [String], input: Data = Data(), file: FileHandle? = nil, job: Process = Process()) throws -> Data {
        guard input.count <= 256 * 1024 else { throw LocalToolFailure(String(localized: "參數超過 256 KiB")) }
        try Task.checkCancellation()
        let stdin = Pipe(), output = Pipe()
        job.executableURL = executable
        job.arguments = arguments
        if let file { job.standardInput = file } else { job.standardInput = stdin }
        job.standardOutput = output
        job.standardError = output
        // 子行程先讀到 EOF 再輸出。即使工具提前退出，也不讓 SIGPIPE 中止 Mac App。
        let writer = stdin.fileHandleForWriting
        _ = fcntl(writer.fileDescriptor, F_SETNOSIGPIPE, 1)
        try job.run()
        defer {
            try? writer.close()
            if job.isRunning { job.terminate() }
        }
        try Task.checkCancellation()
        if file == nil { try writer.write(contentsOf: input) }
        try writer.close()
        let reader = output.fileHandleForReading
        var data = Data()
        while let block = try reader.read(upToCount: 65536), !block.isEmpty {
            try Task.checkCancellation()
            guard data.count + block.count <= 2 * 1024 * 1024 else {
                throw LocalToolFailure(String(localized: "結果超過 2 MiB，請縮小輸入範圍。"))
            }
            data.append(block)
        }
        job.waitUntilExit()
        guard job.terminationStatus == 0 else {
            throw LocalToolFailure(String(decoding: data.prefix(4096), as: UTF8.self)
                .trimmingCharacters(in: .whitespacesAndNewlines))
        }
        return data
    }

    func inventory(_ folder: URL) throws -> String {
        let scoped = folder.startAccessingSecurityScopedResource()
        defer { if scoped { folder.stopAccessingSecurityScopedResource() } }
        let data = try run(["--storage-report", "--inventory", folder.path])
        return String(decoding: data, as: UTF8.self)
    }

    func packageInfo(_ file: URL) throws -> LocalPackageSummary {
        let scoped = file.startAccessingSecurityScopedResource()
        defer { if scoped { file.stopAccessingSecurityScopedResource() } }
        let data = try run(["--app-info", file.path])
        return try JSONDecoder().decode(LocalPackageSummary.self, from: data)
    }

    func compareFolders(_ left: URL, _ right: URL, offset: Int) async throws -> LocalFolderReport {
        let scoped = right.startAccessingSecurityScopedResource()
        defer { if scoped { right.stopAccessingSecurityScopedResource() } }
        return try await scan(left, mode: "--compare-folders",
                              options: [right.path, "--offset", String(offset), "--limit", "32768"])
    }

    func duplicates(_ folder: URL, size: String, offset: Int, byPrivate: Bool = false) async throws -> LocalDuplicateReport {
        try await scan(folder, mode: "--duplicates",
                       options: ["--offset", String(offset), "--limit", String(LocalDuplicateReport.pageSize)]
                           + (byPrivate ? ["--private"] : [])
                           + (size.isEmpty ? [] : ["--size", size]))
    }

    func footprint(_ folder: URL, scope: String, sort: String, offset: Int, filter: LocalDiskFilter) async throws -> LocalDiskReport {
        try await scan(folder, mode: "--footprint", options: ["--scope", scope, "--sort", sort,
            "--offset", String(offset), "--limit", String(LocalDiskReport.pageSize)] + filter.arguments)
    }

    private func scan<T: Decodable & Sendable>(_ folder: URL, mode: String, options: [String]) async throws -> T {
        let scoped = folder.startAccessingSecurityScopedResource()
        defer { if scoped { folder.stopAccessingSecurityScopedResource() } }
        let arguments = ["--storage-report", mode, folder.path] + options
        let job = Process()
        // 中止正在等候讀取的子行程，不必等到掃描結束才接受取消。
        return try await withTaskCancellationHandler {
            let data = try run(arguments, job: job)
            try Task.checkCancellation()
            return try JSONDecoder().decode(T.self, from: data)
        } onCancel: {
            if job.isRunning { job.terminate() }
        }
    }

    func catalog() throws -> [LocalTool] {
        struct Listing: Decodable { let tools: [LocalTool] }
        return try JSONDecoder().decode(Listing.self, from: run(["--local-tool", "--list"])).tools
    }

    func search(_ query: String) throws -> [String] {
        struct Page: Decodable {
            let tools: [String]
            let next_offset: Int?
        }
        var ids: [String] = []
        var offset = 0
        repeat {
            try Task.checkCancellation()
            let input = try JSONSerialization.data(withJSONObject: [
                "query": "ids: " + query, "offset": offset, "limit": 128
            ])
            let data = try run(["--local-tool", "--search"], input: input)
            let page = try JSONDecoder().decode(Page.self, from: data)
            ids.append(contentsOf: page.tools.map { $0.hasPrefix("cli.") ? String($0.dropFirst(4)) : $0 })
            guard let next = page.next_offset else { return ids }
            guard next > offset, next == ids.count else {
                throw LocalToolFailure(String(localized: "工具目錄已變更，請重新搜尋"))
            }
            offset = next
        } while true
    }

    // 主機工具會逐位元比對內建頁面。配對碼只經標準輸入傳給本機控制器。
    func matterPage(html: Data, script: Data, request: Data) throws -> String {
        guard html.count + script.count + request.count + 2 <= 256 * 1024 else {
            throw LocalToolFailure("智慧家庭頁面過大")
        }
        var input = html
        input.append(0)
        input.append(script)
        input.append(0)
        input.append(request)
        let job = Process()
        #if DEBUG
        if ProcessInfo.processInfo.environment["AGENTICOS_NATIVE_SMOKE_PHASE"] == "matter-a" {
            guard let directory = NativeDesktopSmoke.matterTestHome else { throw LocalToolFailure("缺少測試環境") }
            var environment = ProcessInfo.processInfo.environment
            environment["HOME"] = directory.path
            job.environment = environment
        }
        #endif
        let data = try run(["--matter-ui"], input: input, job: job)
        return String(decoding: data, as: UTF8.self)
    }

    struct Output {
        let json: String
        let text: String?
        let metrics: [(String, String)]
        let report: LocalToolReport?
        let preview: [[String]]?
    }

    // 僅預覽能無損辨識的小表格。引號、巢狀資料或大表格沿用原文。
    private func table(_ id: String, _ format: String?, _ text: String?) -> [[String]]? {
        if id == LocalTextChange.ranges.rawValue, let text {
            let keys = ["hunk", "old_start", "old_count", "new_start", "new_count"]
            let decoder = JSONDecoder()
            var rows = [["差異區塊","原文起始行","原文行數","新版起始行","新版行數"]]
            for line in text.split(separator: "\n") {
                guard let values = try? decoder.decode([String: Int].self, from: Data(line.utf8)),
                      keys.allSatisfy({ values[$0] != nil }) else { return nil }
                rows.append(keys.map { String(values[$0]!) })
            }
            return rows
        }
        guard ["table_tools", "table_query", "table_join", "table_mask"].contains(id),
              let text, text.utf8.count <= 16_000 else { return nil }
        var rows: [[String]]
        switch format {
        case "json":
            guard let data = try? JSONDecoder().decode([[String]].self, from: Data(text.utf8)) else { return nil }
            rows = data
        case "tsv", "csv":
            guard !text.contains("\"") else { return nil }
            let separator: Character = format == "tsv" ? "\t" : ","
            let lines = text.split(omittingEmptySubsequences: false, whereSeparator: \.isNewline)
            guard !lines.isEmpty else { return nil }
            rows = lines.map { $0.split(separator: separator, omittingEmptySubsequences: false).map(String.init) }
        case "records":
            guard let records = try? JSONDecoder().decode([[String: String]].self, from: Data(text.utf8)),
                  let first = records.first, records.count <= 24,
                  records.allSatisfy({ $0.keys == first.keys }) else { return nil }
            let keys = first.keys.sorted()
            rows = [keys] + records.map { row in keys.map { row[$0] ?? "" } }
        default: return nil
        }
        let widthLimit = id == "table_query" ? 12 : 5
        guard let first = rows.first, (1...widthLimit).contains(first.count), rows.count <= 25,
              rows.allSatisfy({ $0.count == first.count && $0.allSatisfy { $0.count <= 50 } }) else { return nil }
        return rows
    }

    func evaluate(_ id: String, arguments: [String: String]) throws -> Output {
        let data = try run(["--local-tool", id], input: JSONEncoder().encode(arguments))
        return try output(id, arguments: arguments, data: data)
    }

    func usageFile(_ url: URL, options: String) async throws -> Output {
        let scoped = url.startAccessingSecurityScopedResource()
        defer { if scoped { url.stopAccessingSecurityScopedResource() } }
        guard url.isFileURL, try url.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile == true else {
            throw LocalToolFailure(String(localized: "請選擇一般檔案"))
        }
        // 檔案描述符直接交給子行程，路徑和對話原文均不放進命令列或 MCP。
        let file = try FileHandle(forReadingFrom: url)
        defer { try? file.close() }
        let job = Process()
        return try await withTaskCancellationHandler {
            let data = try run(["--usage-report", "--events", options], file: file, job: job)
            try Task.checkCancellation()
            return try output("usage_report", arguments: [:], data: data)
        } onCancel: {
            if job.isRunning { job.terminate() }
        }
    }

    private func output(_ id: String, arguments: [String: String], data: Data) throws -> Output {
        let value = try JSONSerialization.jsonObject(with: data, options: .fragmentsAllowed)
        // 大型結果保留工具輸出的 UTF-8，避免縮排時再配置整份 JSON。
        let formatted = data.count > 16_000 ? data : try JSONSerialization.data(withJSONObject: value,
            options: [.prettyPrinted, .sortedKeys, .withoutEscapingSlashes, .fragmentsAllowed])
        let object = value as? [String: Any] ?? [:]
        let text = object["text"] as? String ?? (id == "xml_inspect" ? object["xml"] as? String : nil)
        let keys = object.keys.sorted()
        let metrics = keys.compactMap { key -> (String, String)? in
            guard key != "text", let field = object[key], field is String || field is NSNumber else { return nil }
            let label = String(describing: field)
            return label.utf8.count <= 32 ? (key, label) : nil
        }
        return Output(json: String(decoding: formatted, as: UTF8.self), text: text, metrics: metrics,
                      report: LocalToolReport(id, object: object), preview: table(id, arguments["to"] ?? object["format"] as? String, text))
    }
}

// 樞紐表和手寫查詢保留各自的設定，共用同一份輸入資料。
struct LocalPivotDraft {
    var enabled = false
    var row = 1
    var category = 2
    var value = 3
    var metric = "sum"
    var rowTotals = true
    var columnTotals = true
    var format = "tsv"

    // 僅替換預覽中的合計標籤，保留工具輸出供試算表和 MCP 使用。
    func preview(_ rows: [[String]], headers: [String]) -> [[String]] {
        guard enabled, var names = rows.first, !names.isEmpty else { return rows }
        var display = rows
        let objects = format == "records"
        if columnTotals, rows.count > 1 {
            let index = objects ? (headers.indices.contains(row - 1) ? names.firstIndex(of: headers[row - 1]) : nil) : 0
            if let index { display[rows.count - 1][index] = String(localized: "欄總計") }
        }
        if rowTotals {
            let key = metric == "count" ? "total_count" : "total_\(metric)_\(value)"
            if let index = objects ? names.firstIndex(of: key) : names.indices.last {
                names[index] = String(localized: "列總計")
                display[0] = names
            }
        }
        return display
    }

    func parameters(_ input: [String: String]) throws -> [String: String] {
        guard row > 0, category > 0, metric == "count" || value > 0 else {
            throw LocalToolFailure(String(localized: "欄號從 1 開始。"))
        }
        guard row != category else { throw LocalToolFailure(String(localized: "分組欄與類別欄請選不同欄位。")) }
        var query: [String: Any] = ["header": true, "group_by": [row], "pivot": [category],
            "pivot_totals": rowTotals, "pivot_column_totals": columnTotals]
        if metric != "count" { query[metric] = [value] }
        var result = input
        let data = try JSONSerialization.data(withJSONObject: query, options: [.sortedKeys])
        result["query"] = String(decoding: data, as: UTF8.self)
        result["to"] = format
        return result
    }
}

@MainActor
final class LocalToolsModel: ObservableObject {
    @Published private(set) var catalog: [LocalTool] = []
    @Published private(set) var tool: LocalTool?
    @Published var pivot = LocalPivotDraft() {
        didSet { invalidate() }
    }
    @Published private(set) var pivotHeaders: [String] = []
    @Published var arguments: [String: String] = [:] {
        didSet {
            if arguments["text"] != oldValue["text"] || arguments["from"] != oldValue["from"] {
                pivotHeaders.removeAll()
            }
            if form != nil { form = nil } else { invalidate() }
        }
    }
    @Published var form: LocalRequestDraft? {
        didSet { invalidate() }
    }
    @Published private(set) var output: LocalToolRunner.Output?
    @Published private(set) var message: String?
    @Published private(set) var busy = false
    private(set) var revision = 0
    private var initialRevision = 0
    private(set) var flowTools: [String] = []
    private let runner: LocalToolRunner

    init(runner: LocalToolRunner = LocalToolRunner()) { self.runner = runner }

    func packageInfo(_ file: URL) async throws -> LocalPackageSummary {
        try await runner.packageInfo(file)
    }

    struct CatalogResult {
        let query: String
        let matches: Set<String>
        let failure: String?
    }
    @Published private(set) var catalogResult: CatalogResult?

    // 快速搜尋留在視窗。進階條件停止輸入後才送出，取消的舊查詢不得蓋掉目前結果。
    func searchCatalog(_ query: String?) async {
        guard !Task.isCancelled else { return }
        catalogResult = nil
        guard let query else { return }
        do {
            try await Task.sleep(for: .milliseconds(180))
            let result = try await runner.search(query)
            try Task.checkCancellation()
            catalogResult = CatalogResult(query: query, matches: Set(result), failure: nil)
        } catch {
            guard !Task.isCancelled else { return }
            catalogResult = CatalogResult(query: query, matches: [], failure: error.localizedDescription)
        }
    }

    func load() async {
        guard catalog.isEmpty, !busy else { return }
        busy = true
        defer { busy = false }
        do {
            catalog = try await runner.catalog()
            flowTools = catalog.map(\.id).filter { $0 != "desktop.calculate_flow" }
            select(catalog.first { $0.name == "table_tools" } ?? catalog.first)
        } catch { message = error.localizedDescription }
    }

    private(set) var scheduleHistory: [String] = []
    private var pageHistory: [Int] = []

    func moveSchedule(back: Bool) async {
        guard tool?.schedule != nil, !busy, let current = arguments["after"],
              let next = back ? scheduleHistory.last : output?.report?.nextScheduleTime else { return }
        // 只留基準時間。以最後一次啟動或重疊起點續查，正反向都排除該時刻。
        var history = scheduleHistory
        if back { history.removeLast() } else { history.append(current) }
        arguments["after"] = next
        scheduleHistory = history
        await evaluate()
    }

    private var scheduleDraft: [String: String] = [:]

    func changeSchedule(_ mode: LocalSchedule) {
        guard let current = tool?.schedule, current != mode,
              let next = catalog.first(where: { $0.schedule == mode }) else { return }
        scheduleDraft.merge(arguments) { _, value in value }
        tool = next
        var values = next.defaults
        for key in next.fields {
            if let value = scheduleDraft[key] { values[key] = value }
        }
        arguments = values
    }

    private var comparisonDraft: [String: String] = [:]
    private(set) var previousComparison: (LocalTool, [String: String])?

    func navigate(_ next: LocalTool) {
        if let schedule = next.schedule, tool?.schedule != nil {
            changeSchedule(schedule)
        } else if let mode = next.change, let current = tool?.change, mode.compares == current.compares {
            comparisonDraft.merge(arguments) { _, new in new }
            tool = next
            arguments = next.defaults.merging(comparisonDraft.filter {
                next.inputSchema.properties[$0.key] != nil
            }) { _, new in new }
        } else { select(next) }
    }

    func previewPatch() async {
        guard !busy, let tool, let mode = tool.change, let result = output?.text,
              result.utf8.count <= 32768 else { return }
        if mode.producesPatch, let source = arguments["left"],
           let next = catalog.first(where: { $0.change == .apply }) {
            previousComparison = (tool, arguments)
            self.tool = next
            arguments = ["text": source, "patch": result]
        } else if !mode.compares, let patch = arguments["patch"],
                  let next = catalog.first(where: { $0.change == (mode == .apply ? .reverse : .apply) }) {
            self.tool = next
            arguments = ["text": result, "patch": patch]
        } else { return }
        await evaluate()
    }

    func restoreComparison() async {
        guard !busy, let (previous, values) = previousComparison else { return }
        previousComparison = nil
        tool = previous
        arguments = values
        await evaluate()
    }

    func select(_ selected: LocalTool?) {
        comparisonDraft.removeAll()
        previousComparison = nil
        scheduleDraft.removeAll()
        tool = selected
        pivot = LocalPivotDraft()
        pivotHeaders.removeAll()
        arguments = selected?.defaults ?? [:]
        form = selected?.spec.map(LocalRequestDraft.init)
        initialRevision = revision
    }

    enum Example { case single, batch, quotes, itinerary, prices }

    func useExample(_ variant: Example = .single) {
        guard let example = tool?.example else { return }
        scheduleDraft.removeAll()
        comparisonDraft.removeAll()
        previousComparison = nil
        let inForm = form != nil
        if pivot.enabled, tool?.id == "table_query" {
            pivot = LocalPivotDraft(enabled: true)
            arguments["from"] = "csv"
            arguments["text"] = "門市,月份,營收\n台北,一月,2400\n台北,一月,1800\n台中,一月,3600\n台北,二月,5200\n台中,二月,4600\n高雄,二月,3900"
        } else if variant == .itinerary, tool?.id == "desktop.calculate_flow" {
            arguments = ["request": #"""
            {
              "plan_only": true,
              "failure_context": true,
              "batch": {"pointer":"/行程表","format":"csv","id":"/行程"},
              "input_schema": {"type":"object","required":["行程","時間","時區"],"additionalProperties":false,"properties":{"行程":{"type":"string","minLength":1},"時間":{"type":"string","minLength":1},"時區":{"type":"string","minLength":1}}},
              "calls": [{"name":"timestamp_zoned","arguments":{"text":{"from":"inputs","pointer":"/時間"},"from":"rfc3339","zone":{"from":"inputs","pointer":"/時區"}}}],
              "outputs": {"當地時間":{"from":0,"pointer":"/local"},"時區":{"from":0,"pointer":"/zone"}},
              "inputs": {"行程表":"行程,時間,時區\n台北晨會,2026-03-09T01:30:00Z,Asia/Taipei\n倫敦展覽,2026-03-29T01:30:00Z,Europe/London\n東京接機,2026-04-02T15:30:00Z,Asia/Tokyo"}
            }
            """#]
        } else if variant == .prices, tool?.id == "desktop.calculate_flow" {
            arguments = ["request": #"""
            {
              "plan_only": true,
              "failure_context": true,
              "batch": {"pointer":"/商品表","format":"tsv","id":"/編號"},
              "input_schema": {"type":"object","required":["編號","原價","調整率"],"additionalProperties":false,"properties":{"編號":{"type":"string","minLength":1},"原價":{"type":"string","minLength":1},"調整率":{"type":"string","minLength":1}}},
              "calls": [{"name":"percentage_calc","arguments":{"request":{"json":{"mode":"adjust","a":null,"b":null},"bindings":{"/a":{"from":"inputs","pointer":"/原價"},"/b":{"from":"inputs","pointer":"/調整率"}}}}}],
              "outputs": {"調整後金額":{"from":0,"pointer":"/value"}},
              "inputs": {"商品表":"編號\t原價\t調整率\n001\t1200\t-10\n002\t450\t-5\n003\t1680\t15"}
            }
            """#]
        } else if variant == .quotes, tool?.id == "desktop.calculate_flow" {
            arguments = ["request": #"""
            {
              "plan_only": true, "failure_context": true,
              "batch": {
                "pointer": "/items", "id": "/id", "shared": "/rates",
                "shared_schema": {"type":"object","required":["rate"],"properties":{"rate":{"type":"string","minLength":1}}}
              },
              "inputs": {"rates":{"rate":"8"},"items":[{"id":"A","amount":"100"},{"id":"B","amount":"250"}]},
              "calls": [{"name":"percentage_calc","arguments":{"request":{
                "json":{"mode":"adjust","a":null,"b":null},
                "bindings":{"/a":{"from":"inputs","pointer":"/amount"},"/b":{"from":"shared","pointer":"/rate"}}
              }}}],
              "outputs": {"total":{"from":0,"pointer":"/value"}}
            }
            """#]
        } else {
            arguments = example
        }
        if variant == .batch && tool?.id == "desktop.calculate_flow" {
            switchInput(toForm: true)
            form?.edit("batch", value: #"{"pointer":"/rows","id":"/name"}"#)
            form?.edit("inputs", value: #"{"rows":[{"name":"第一組","hours":"36 * 8"},{"name":"第二組","hours":"5 + 8"}]}"#)
            if !inForm { switchInput(toForm: false) }
        } else if inForm { switchInput(toForm: true) }
    }

    func switchInput(toForm: Bool) {
        guard let spec = tool?.spec, toForm != (form != nil) else { return }
        do {
            if toForm {
                let raw = arguments["request"] ?? ""
                form = raw.isEmpty ? LocalRequestDraft(spec) : try LocalRequestDraft(spec, request: raw)
            } else if let form {
                let encoded = try form.request()
                if form.activeFields.contains(where: { $0.kind == .jsonValue }) {
                    arguments = ["request": encoded]
                    return
                }
                let value = try JSONSerialization.jsonObject(with: Data(encoded.utf8))
                let json = try JSONSerialization.data(withJSONObject: value, options: [.prettyPrinted, .sortedKeys, .withoutEscapingSlashes])
                arguments = ["request": String(decoding: json, as: UTF8.self)]
            }
        } catch { message = error.localizedDescription }
    }

    func pasteFlowTable(from board: NSPasteboard) {
        guard let key = form?.flowTable?.key else { return }
        updateFlowTable(board.string(forType: .string) ?? "", key: key, resetSelection: true)
    }

    func updateFlowTable(_ text: String, key: String, resetSelection: Bool = false) {
        guard tool?.id == "desktop.calculate_flow", var draft = form else { return }
        do {
            try draft.replaceFlowTable(text, key: key, resetSelection: resetSelection)
            form = draft
        } catch { message = error.localizedDescription }
    }

    func pasteProfileRules(from board: NSPasteboard) async {
        guard !busy, tool?.id == "table_profile", let original = form else { return }
        let current = revision
        busy = true
        defer { busy = false }
        let invalid = LocalToolFailure(String(localized: "請貼上不含原始資料的表格檢查規則。"))
        do {
            guard let text = board.string(forType: .string), text.utf8.count <= 65536,
                  var next = try? LocalRequestDraft(original.spec, request: text),
                  next.values["data"] == nil, !next.rows.isEmpty else { throw invalid }
            // 只替換規則和檢視設定。已有表格時，先用共用引擎檢查規則能否套用。
            next.resetPage()
            var result: LocalToolRunner.Output?
            if let data = original.values["data"], !data.isEmpty {
                next.values["data"] = data
                result = try await runner.evaluate("table_profile", arguments: ["request":try next.request()])
            } else {
                var columns = Set<Int>()
                for row in next.rows {
                    guard let column = Int(row.values["column"] ?? ""), column > 0,
                          columns.insert(column).inserted, row.values["required"] == "true"
                          || row.values["unique"] == "true" || row.values["kind"]?.isEmpty == false else { throw invalid }
                }
            }
            guard !Task.isCancelled, current == revision else { return }
            form = next
            output = result
        } catch {
            if !Task.isCancelled, current == revision { message = error.localizedDescription }
        }
    }

    func pasteRows(from board: NSPasteboard) {
        guard var draft = form else { return }
        do {
            try draft.paste(board.string(forType: .string) ?? "")
            form = draft
        } catch { message = error.localizedDescription }
    }

    func resolved() throws -> [String: String] {
        if pivot.enabled, tool?.id == "table_query" { return try pivot.parameters(arguments) }
        guard let form else { return arguments }
        return ["request": try form.request()]
    }

    private func invalidate() {
        scheduleHistory.removeAll()
        pageHistory.removeAll()
        revision &+= 1
        output = nil
        message = nil
    }

    enum CopyItem { case request, policy, result, json }

    func copy(_ item: CopyItem, to board: NSPasteboard) -> Bool {
        let text: String
        switch item {
        case .policy:
            guard let id = tool?.id, ["table_mask", "table_profile"].contains(id),
                  var draft = form, !draft.rows.isEmpty else { return false }
            draft.values.removeValue(forKey: "data")
            draft.resetPage()
            do { text = try draft.request() }
            catch { message = error.localizedDescription; return false }
        case .request:
            guard let tool else { return false }
            let parameters: [String: String]
            // 環境設定可能包含秘密。只提供固定範例，不把目前的明文放進剪貼簿。
            if tool.id == "env_compare" {
                guard let example = tool.example else { return false }
                parameters = example
            } else {
                do { parameters = try resolved() }
                catch { message = error.localizedDescription; return false }
            }
            let envelope: [String: Any] = ["jsonrpc": "2.0", "id": 1, "method": "tools/call",
                "params": ["name": tool.name, "arguments": parameters] as [String: Any]]
            guard let data = try? JSONSerialization.data(withJSONObject: envelope, options: [.sortedKeys]) else {
                return false
            }
            text = String(decoding: data, as: UTF8.self)
        case .result, .json:
            guard let output else { return false }
            text = item == .json ? output.json : output.text ?? output.json
        }
        board.clearContents()
        return board.setString(text, forType: .string)
    }

    // 只在編輯停頓後預覽。手動執行、重設與切換工具都會使排程失效。
    func preview() async {
        let current = revision
        guard current != initialRevision, output == nil, message == nil else { return }
        if tool?.id == "table_mask", form?.rows.isEmpty != false { return }
        if let id = tool?.id, ["storage_report", "table_profile"].contains(id), form?.values["data"]?.isEmpty != false { return }
        if form == nil && tool?.change == nil {
            if pivot.enabled, tool?.id == "table_query" {
                guard arguments["text"]?.isEmpty == false else { return }
            } else {
                guard tool?.schedule != nil, arguments.values.allSatisfy({ !$0.isEmpty }) else { return }
            }
        }
        do {
            try await Task.sleep(for: .milliseconds(380))
            while busy && current == revision { try await Task.sleep(for: .milliseconds(40)) }
            guard !Task.isCancelled, current == revision, output == nil, message == nil else { return }
            await evaluate()
        } catch {}
    }

    var page: (previous: Int?, next: Int?)? {
        guard let form, let defaultLimit = form.spec.defaultPageSize, let report = output?.report,
              form.activeFields.contains(where: { $0.id == "offset" }) else { return nil }
        let offset = Int(form.values["offset"] ?? "") ?? 0
        let limit = report.pageSize ?? Int(form.values["limit"] ?? "") ?? defaultLimit
        guard offset > 0 || report.nextOffset != nil else { return nil }
        return (pageHistory.last ?? (offset > 0 ? max(0, offset - limit) : nil), report.nextOffset)
    }

    func inspectColumns() async {
        guard !busy, tool?.id == "table_mask", var draft = form,
              let data = draft.values["data"], !data.isEmpty, let format = draft.values["format"] else { return }
        let current = revision
        busy = true
        defer { busy = false }
        do {
            let json = try JSONSerialization.data(withJSONObject: ["inspect":true, "data":data, "format":format])
            let result = try await runner.evaluate("table_mask", arguments: ["request":String(decoding: json, as: UTF8.self)])
            struct Rules: Decodable { let columns: [[String: String]] }
            let rules = try JSONDecoder().decode(Rules.self, from: Data(result.json.utf8))
            guard !Task.isCancelled, current == revision else { return }
            draft.rows = rules.columns.map { LocalRequestDraft.Row(values: $0) }
            form = draft
        } catch {
            if !Task.isCancelled, current == revision { message = error.localizedDescription }
        }
    }

    func preparePoll() {
        guard !busy, tool?.id == "meeting_windows", let json = output?.json,
              let report = try? JSONSerialization.jsonObject(with: Data(json.utf8)) as? [String: Any],
              let slots = report["slots"] as? [String], !slots.isEmpty,
              let people = report["people"] as? [[String: String]],
              let target = catalog.first(where: { $0.id == "meeting_poll" }), let spec = target.spec else { return }
        let votes = String(repeating: "-", count: slots.count)
        let members = people.compactMap { person in person["name"].map { ["name": $0, "votes": votes] } }
        do {
            let data = try JSONSerialization.data(withJSONObject: ["slots": slots, "minimum": 1, "people": members])
            let draft = try LocalRequestDraft(spec, request: String(decoding: data, as: UTF8.self))
            select(target)
            form = draft
        } catch { message = error.localizedDescription }
    }

    func selectFailedRows() {
        guard !busy, tool?.id == "desktop.calculate_flow", var draft = form,
              let indices = output?.report?.failedRows, !indices.isEmpty else { return }
        draft.edit("row_indices", value: indices.map(String.init).joined(separator: ", "))
        draft.edit("plan_only", value: "true")
        form = draft
    }

    func runPlannedFlow() async {
        guard !busy, tool?.name == "desktop.calculate_flow", output?.report?.planned == true,
              form?.values["plan_only"] == "true" else { return }
        form?.edit("plan_only", value: "false")
        await evaluate()
    }

    func pinStorage() {
        guard !busy, tool?.id == "storage_report", output?.report?.storage != nil,
              var draft = form, draft.values["baseline"]?.isEmpty != false,
              let data = draft.values["data"], !data.isEmpty else { return }
        draft.edit("baseline", value: data)
        draft.edit("baseline_format", value: draft.values["format"] ?? "csv")
        draft.edit("data", value: "")
        draft.edit("scope", value: "")
        form = draft
    }

    func unpinStorage() async {
        guard !busy, tool?.id == "storage_report", var draft = form,
              let data = draft.values["baseline"], !data.isEmpty else { return }
        if draft.values["data"]?.isEmpty != false {
            draft.edit("data", value: data)
            if let format = draft.values["baseline_format"], !format.isEmpty {
                draft.edit("format", value: format)
            }
        }
        draft.edit("baseline", value: "")
        draft.edit("baseline_format", value: "")
        draft.edit("scope", value: "")
        form = draft
        await evaluate()
    }

    func importFolder(_ folder: URL) async {
        guard !busy, tool?.name == "storage_report", let spec = tool?.spec, form != nil else { return }
        let current = revision
        busy = true
        defer { busy = false }
        do {
            let request = try await runner.inventory(folder)
            guard revision == current, !Task.isCancelled else { return }
            var draft = try LocalRequestDraft(spec, request: request)
            draft.values["limit"] = "20"
            draft.values["offset"] = "0"
            if let prior = form?.values, prior["baseline"]?.isEmpty == false ||
                prior["group"] == "category" || prior["category"]?.isEmpty == false {
                for key in ["group", "category", "size", "limit"] {
                    if let value = prior[key], !value.isEmpty { draft.values[key] = value }
                }
            }
            if let prior = form?.values, prior["baseline"]?.isEmpty == false {
                // 先前的清單可由使用者貼入。切換為掃描得到的 TSV 時保留原有的格式與篩選。
                draft.values["baseline"] = prior["baseline"]
                let format = prior["baseline_format"] ?? ""
                draft.values["baseline_format"] = format.isEmpty ? (prior["format"] ?? "csv") : format
            }
            let result = try await runner.evaluate("storage_report", arguments: ["request": draft.request()])
            guard revision == current, !Task.isCancelled else { return }
            form = draft
            output = result
        } catch {
            if revision == current && !Task.isCancelled { message = error.localizedDescription }
        }
    }

    // 清單中的路徑不是主機檔案網址。只更新計算範圍，不重新讀取資料夾。
    func selectStorageCategory(_ key: String) async {
        guard !busy, tool?.name == "storage_report", var draft = form,
              LocalRequestSpec.storageCategories[key] != nil else { return }
        draft.edit("group", value: key.isEmpty ? "category" : "file")
        draft.edit("category", value: key)
        draft.edit("scope", value: "")
        form = draft
        await evaluate()
    }

    func browseStorage(_ scope: String) async {
        guard !busy, tool?.name == "storage_report", form?.values["group"] == "tree" else { return }
        form?.edit("scope", value: scope)
        await evaluate()
    }

    func applySchema() async {
        guard !busy, tool?.id == "output_check", let schema = output?.report?.inferredSchema, var draft = form else { return }
        draft.edit("source", value: "schema")
        draft.edit("schema", value: schema)
        form = draft
        await evaluate()
    }

    func pinOutputs() async {
        guard !busy, tool?.id == "output_eval", output?.report?.canSetBaseline == true,
              var draft = form, let current = draft.values["outputs"] else { return }
        draft.edit("baseline", value: current)
        draft.edit("filter", value: "all")
        draft.edit("reason", value: "")
        form = draft
        await evaluate()
    }

    func inspectReference(_ reference: String) async {
        guard tool?.id == "reconcile_report", var draft = form, !busy else { return }
        draft.edit("reference", value: reference)
        draft.values["filter"] = "all"
        form = draft
        await evaluate()
    }

    func filterLogHour(_ hour: Int?) async {
        guard tool?.id == "log_query", var draft = form, !busy else { return }
        if let hour, !(0..<24).contains(hour) { return }
        draft.edit("hours.from", value: hour.map { String(format: "%02d:00", $0) } ?? "")
        draft.edit("hours.until", value: hour.map { String(format: "%02d:00", $0 + 1) } ?? "")
        form = draft
        await evaluate()
    }

    func movePage(to offset: Int?) async {
        guard let offset, let page, !busy, offset == page.previous || offset == page.next else { return }
        // 回應可能因資料長度提前換頁。沿實際看過的頁首返回，編輯表單時清空。
        var history = pageHistory
        if offset == page.next {
            history.append(Int(form?.values["offset"] ?? "") ?? 0)
        } else {
            _ = history.popLast()
        }
        form?.values["offset"] = String(offset)
        pageHistory = history
        await evaluate()
    }

    func evaluate() async {
        guard let tool, !busy else { return }
        let request = revision
        busy = true
        defer { busy = false }
        do {
            if tool.id == "table_query", pivot.enabled, pivotHeaders.isEmpty {
                // 由共用表格解析器只輸出標題，保留引號、換行、JSON 欄序和重複欄名。
                var requestHeader = arguments
                requestHeader["to"] = "json"
                requestHeader["query"] = #"{"header":true,"limit":0}"#
                let header = try await runner.evaluate(tool.name, arguments: requestHeader)
                guard !Task.isCancelled, request == revision else { return }
                if let text = header.text {
                    pivotHeaders = try JSONDecoder().decode([[String]].self, from: Data(text.utf8)).first ?? []
                }
            }
            let result = try await runner.evaluate(tool.name, arguments: resolved())
            if !Task.isCancelled && request == revision { output = result }
        } catch {
            if !Task.isCancelled && request == revision { message = error.localizedDescription }
        }
    }
}

// 僅描述顯示順序及名稱。工具是否可用與參數一律取自執行中的目錄。
private struct LocalToolGroup: Identifiable {
    let id: String
    let title: String
    let items: [(tool: LocalTool, title: String)]

    static func sections(_ catalog: [LocalTool], locale: Locale) -> [Self] {
        var remaining = Dictionary(uniqueKeysWithValues: catalog.map { ($0.id, $0) })
        var result = [Self]()
        func group(_ icon: String, _ title: String.LocalizationValue, _ entries: [(String, String.LocalizationValue)]) {
            let tools = entries.compactMap { key, label in
                remaining.removeValue(forKey: key).map { ($0, String(localized: label, locale: locale)) }
            }
            if !tools.isEmpty {
                result.append(Self(id: icon, title: String(localized: title, locale: locale), items: tools))
            }
        }
        group("tablecells", "辦公與表格", [
            ("table_tools", "表格轉換"),
            ("table_query", "表格查詢"),
            ("table_join", "合併表格"),
            ("table_stack", "多表彙整"),
            ("table_profile", "表格資料品質"),
            ("table_mask", "欄位遮蔽"),
            ("table_compare", "比對表格"),
            ("weighted_average", "加權平均"),
            ("timesheet_total", "工時統計"),
            ("workday_calc", "工作日"),
            ("timestamp_convert", "時間戳轉換"),
            ("timestamp_zoned", "時間戳與時區"),
            ("meeting_windows", "跨時區排程"),
            ("meeting_poll", "時段投票"),
            ("project_schedule", "專案排程"),
            ("mail_merge", "合併列印"),
            ("print_plan", "列印規劃"),
            ("restock", "庫存補貨"),
            ("expense_claim", "費用報銷"),
            ("sales_quote", "報價單"),
            ("team_plan", "活動分組"),
            ("decision_matrix", "方案評比"),
            ("shift_plan", "團隊排班表"),
            ("purchase_plan", "採購清單"),
            ("break_even", "損益平衡"),
            ("cashflow_report", "收支報表"),
            ("budget_report", "預算執行"),
            ("aging_report", "帳齡分析"),
            ("reconcile_report", "雙表對帳"),
        ])
        group("function", "日常試算", [
            ("calculate", "算式計算"),
            ("percentage_calc", "百分比"),
            ("convert_all_units", "單位換算"),
            ("compare_unit_prices", "比較單價"),
            ("split_bill", "分帳"),
            ("trip_cost", "旅費"),
            ("subscription_calendar", "訂閱行事曆"),
            ("energy_cost", "電費"),
            ("recipe_scale", "食譜份量"),
            ("meal_plan", "多餐備料"),
            ("image_print_size", "相片列印尺寸"),
            ("image_size_calc", "圖片尺寸"),
            ("color_contrast", "色彩對比"),
            ("board_replay", "棋譜重播"),
            ("board_variation", "棋譜變化"),
        ])
        group("textformat", "文字與開發", [
            ("text_stats", "文字統計"),
            ("text_diff", "文字比對"),
            ("text_diff_whitespace", "空白比對"),
            ("text_diff_select", "選取差異區塊"),
            ("text_diff_ranges", "變更行號"),
            ("text_patch", "套用差異"),
            ("text_patch_reverse", "還原差異"),
            ("text_frequency", "詞頻分析"),
            ("text_lines", "逐行整理"),
            ("compare_lists", "清單比對"),
            ("data_codec", "編碼轉換"),
            ("data_checksums", "計算校驗碼"),
            ("data_verify_checksum_entry", "核對校驗碼"),
            ("calculate_integer", "程式設計計算機"),
            ("env_compare", "環境設定比對"),
            ("compare_versions", "版本比較"),
            ("url_inspect", "解析網址"),
            ("xml_inspect", "XML 檢視器"),
            ("uuid_inspect", "解析 UUID"),
            ("uuid_convert", "轉換 UUID"),
            ("uuid_filter", "篩選 UUID"),
        ])
        group("curlybraces", "JSON 處理", [
            ("json_tools", "格式與驗證"),
            ("json_pointer", "讀取路徑"),
            ("json_pointer_page", "分頁讀取"),
            ("json_keys", "列出鍵名"),
            ("json_find_key", "搜尋鍵名"),
            ("json_set", "更新欄位"),
            ("json_merge", "合併物件"),
            ("json_concat", "串接陣列"),
            ("json_zip", "配對陣列"),
            ("json_rank", "資料排名"),
            ("json_rank_grouped", "分組排名"),
            ("json_compare_records", "紀錄比對"),
            ("json_patch", "產生修補資料"),
            ("json_apply", "套用修補資料"),
        ])
        group("externaldrive", "系統與網路", [
            ("batch_plan", "分批規劃"),
            ("raid_capacity", "磁碟陣列容量"),
            ("disk_allocation", "磁碟配置"),
            ("storage_report", "檔案容量分布"),
            ("estimate_transfer", "傳輸時間"),
            ("subnet_calc", "子網路"),
            ("cron_preview", "排程預覽"),
            ("cron_overlap", "同時啟動"),
            ("cron_windows", "執行重疊"),
            ("permission_mode", "檔案權限"),
            ("permission_compare", "比對權限"),
            ("permission_umask", "計算 umask"),
            ("permission_apply_umask", "套用 umask"),
            ("frame_memory", "畫格記憶體"),
            ("frame_report", "畫格報表"),
        ])
        group("cpu", "Agent 與分析", [
            ("desktop.calculate_flow", "多步計算"),
            ("inference_report", "推論報表"),
            ("output_check", "結構化輸出檢查"),
            ("trace_report", "執行時間軸"),
            ("har_report", "網路效能分析"),
            ("coverage_report", "測試覆蓋率"),
            ("junit_report", "測試報告"),
            ("test_stability", "測試穩定度"),
            ("schema_migration", "規格遷移測試"),
            ("output_eval", "Agent 回歸測試"),
            ("tool_profile", "工具效能"),
            ("usage_report", "用量報表"),
            ("log_query", "日誌查詢"),
        ])
        if !remaining.isEmpty {
            result.append(Self(id: "wrench", title: String(localized: "其他", locale: locale),
                items: remaining.values.sorted { $0.id < $1.id }.map { ($0, $0.id) }))
        }
        return result
    }
}

extension LocalTool {
    var spec: LocalRequestSpec? {
        guard inputSchema.required == ["request"] else { return nil }
        return LocalRequestSpec.all[name]
    }

    var example: [String: String]? {
        if let schedule { return schedule.values(example: true) }
        if let spec { return ["request": spec.example] }
        if let mode = change {
            let left = "專案計畫\n負責人：小林\n期限：週三\n\n確認需求\n整理資料\n撰寫報告\n交付：草稿\n"
            let right = left.replacingOccurrences(of: "週三", with: "週五")
                .replacingOccurrences(of: "草稿", with: "定稿")
            if mode.compares {
                var args = defaults
                args["context"] = "1"
                args["left"] = left
                args["right"] = right
                if mode == .whitespace {
                    args["whitespace"] = "trailing"
                    args["right"] = right.replacingOccurrences(of: "專案計畫", with: "專案計畫   ")
                }
                return args
            }
            return ["text": mode == .apply ? "期限：週三\n" : "期限：週五\n",
                    "patch": "--- a/text\n+++ b/text\n@@ -1 +1 @@\n-期限：週三\n+期限：週五\n"]
        }
        let orders = "品項,金額\n鍵盤,1140\n滑鼠,340\n鍵盤,810"
        let sample: [String: String]
        switch name {
        case "table_tools": sample = ["text": orders, "to": "tsv"]
        case "table_query": sample = ["text": orders, "query": #"{"header":true,"group_by":[1],"sum":[2]}"#]
        case "timestamp_convert": sample = ["text": "1711929600123456789", "from": "ns"]
        case "timestamp_zoned": sample = ["text": "2026-03-09T01:30:00Z", "from": "rfc3339", "zone": "Asia/Taipei"]
        case "calculate": sample = ["expression": "(1140 + 340 + 810) / 2"]
        case "json_tools": sample = ["text": #"{"items":[{"name":"鍵盤","price":1140},{"name":"滑鼠","price":340}]}"#]
        case "json_pointer": sample = ["text": #"{"items":["鍵盤","滑鼠"]}"#, "pointer": "/items/0"]
        case "text_stats", "text_frequency", "text_lines": sample = ["text": "鍵盤\n滑鼠\n鍵盤\n螢幕"]
        case "data_codec", "data_checksums": sample = ["text": "AgenticOS"]
        default: return nil
        }
        return defaults.merging(sample) { _, value in value }
    }
}

enum LocalTextChange: String, CaseIterable {
    case compare = "text_diff", whitespace = "text_diff_whitespace"
    case select = "text_diff_select", ranges = "text_diff_ranges"
    case apply = "text_patch", reverse = "text_patch_reverse"
    static let whitespaceNames = [
        "exact":"精確比對", "leading":"忽略行首", "trailing":"忽略行尾", "edges":"忽略首尾",
        "tabs2":"縮排 2 欄", "tabs4":"縮排 4 欄", "tabs8":"縮排 8 欄",
        "collapse":"合併連續空白", "all":"忽略空格與 Tab"
    ]
    var compares: Bool { self != .apply && self != .reverse }
    var producesPatch: Bool { compares && self != .ranges }
}

private struct LocalChangeRanges: View {
    let rows: [[String]]
    @State private var start = 1
    private let limit = 20
    var body: some View {
        if rows.count > 1 {
            if rows.count > limit + 1 {
                HStack {
                    Button("上一頁") { start -= limit }.disabled(start <= 1)
                    Text(verbatim: "\(start)–\(min(start + limit, rows.count) - 1) / \(rows.count - 1)")
                    Button("下一頁") { start += limit }.disabled(start + limit >= rows.count)
                }
            }
            LocalResultGrid(rows: [rows[0]] + rows.dropFirst(start).prefix(limit), localized: true)
        } else { Text("沒有符合的變更").foregroundStyle(.secondary) }
    }
}

// 只拆分本機引擎產生的區塊。套用、複製與 MCP 始終使用完整原文。
private struct LocalPatchPreview: View {
    let sections: [String]
    @Environment(\.colorScheme) private var scheme
    @State private var index = 0

    init(patch: String) {
        sections = patch.components(separatedBy: "\n@@ ").dropFirst().map { "@@ " + $0 }
    }

    private func colored(_ block: String) -> AttributedString {
        var text = AttributedString()
        for line in block.prefix(16000).split(whereSeparator: { $0 == "\n" || $0 == "\r\n" }) {
            var part = AttributedString(String(line) + "\n")
            if line.hasPrefix("+") { part.foregroundColor = scheme == .dark ? .green : Color(red: 0.02, green: 0.42, blue: 0.21) }
            else if line.hasPrefix("-") { part.foregroundColor = scheme == .dark ? .red : Color(red: 0.75, green: 0.12, blue: 0.12) }
            else if line.hasPrefix("@@") { part.foregroundColor = .accentColor }
            text += part
        }
        return text
    }

    var body: some View {
        if sections.indices.contains(index) {
            HStack {
                Button("上一處", systemImage: "chevron.left") { index -= 1 }.disabled(index == 0)
                Text(verbatim: "\(index + 1) / \(sections.count)").monospacedDigit()
                Button("下一處", systemImage: "chevron.right") { index += 1 }.disabled(index + 1 >= sections.count)
            }
            ScrollView([.horizontal, .vertical]) {
                Text(colored(sections[index])).textSelection(.enabled)
                    .font(.system(.body, design: .monospaced)).fixedSize().padding(12)
            }.id(index).frame(maxWidth: .infinity, minHeight: 128, maxHeight: 340, alignment: .topLeading)
                .background(.quaternary.opacity(0.5), in: RoundedRectangle(cornerRadius: 9))
            if !sections[index].dropFirst(16000).isEmpty {
                Text("僅預覽前 16,000 字，複製可取得完整結果。").font(.caption).foregroundStyle(.secondary)
            }
        } else {
            Text("沒有符合的變更").foregroundStyle(.secondary)
        }
    }
}

// 日期字串依本機鐘面時間產生，後續推算與 CLI、MCP 共用同一個 cron 引擎。
enum LocalSchedule: String, CaseIterable {
    case preview = "cron_preview", overlap = "cron_overlap", windows = "cron_windows"

    static func now() -> String {
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: "en_US_POSIX")
        formatter.calendar = Calendar(identifier: .gregorian)
        formatter.timeZone = .current
        formatter.dateFormat = "yyyy-MM-dd'T'HH:mm"
        return formatter.string(from: Date())
    }

    func values(example: Bool) -> [String: String] {
        var args = ["expression": "", "after": example ? "2026-12-18T08:00" : Self.now(), "count": example ? "5" : "8"]
        if self != .preview { args["other"] = "" }
        if self == .windows {
            args["minutes"] = "15"
            args["other_minutes"] = "20"
        }
        if example {
            args["expression"] = self == .windows ? "55 23 * * *" : "0 9 * * MON-FRI"
            if self != .preview { args["other"] = self == .windows ? "0 0 * * *" : "0 9 * * MON" }
        }
        return args
    }
}

private struct LocalPivotEditor: View {
    @ObservedObject var model: LocalToolsModel
    let tool: LocalTool

    private func column(_ title: LocalizedStringKey, _ number: Binding<Int>) -> some View {
        VStack(alignment: .leading, spacing: 5) {
            Text(title).font(.callout.weight(.medium))
            if model.pivotHeaders.isEmpty || model.pivotHeaders.count > 128 {
                TextField(title, value: number, format: .number.grouping(.never))
                    .textFieldStyle(.roundedBorder)
            } else {
                Picker(title, selection: number) {
                    if !(1...model.pivotHeaders.count).contains(number.wrappedValue) {
                        Text("請選欄位").tag(number.wrappedValue)
                    }
                    ForEach(model.pivotHeaders.indices, id: \.self) { i in
                        Text(verbatim: "\(i+1) · " + String(model.pivotHeaders[i].prefix(48))).tag(i+1)
                    }
                }.labelsHidden()
            }
        }.frame(maxWidth: .infinity, alignment: .leading)
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack(spacing: 14) {
                column("分組欄", $model.pivot.row)
                Button("交換列與欄", systemImage: "arrow.left.arrow.right") {
                    var draft = model.pivot
                    (draft.row, draft.category) = (draft.category, draft.row)
                    model.pivot = draft
                }.labelStyle(.iconOnly).help("交換列與欄").padding(.top, 18)
                column("類別欄", $model.pivot.category)
                column("統計值", $model.pivot.value).disabled(model.pivot.metric == "count")
                VStack(alignment: .leading, spacing: 5) {
                    Text("統計方式").font(.callout.weight(.medium))
                    Picker("統計方式", selection: $model.pivot.metric) {
                        Text("加總").tag("sum")
                        Text("筆數").tag("count")
                        Text("平均").tag("avg")
                        Text("中位數").tag("median")
                        Text("最小值").tag("min")
                        Text("最大值").tag("max")
                        Text("相異值數").tag("distinct")
                        Text("空白格數").tag("blank")
                        Text("非空白格數").tag("nonblank")
                    }.labelsHidden()
                }
            }
            HStack(spacing: 16) {
                Toggle("每列總計", isOn: $model.pivot.rowTotals)
                Toggle("每欄總計", isOn: $model.pivot.columnTotals)
                Spacer()
                Picker("輸出格式", selection: $model.pivot.format) {
                    ForEach(tool.inputSchema.properties["to"]?.enum ?? [], id: \.self) { key in
                        Text(verbatim: key.uppercased()).tag(key)
                    }
                }.fixedSize()
            }
            if model.pivotHeaders.isEmpty || model.pivotHeaders.count > 128 {
                Text("首列請填欄名，欄號從 1 開始。").font(.caption).foregroundStyle(.secondary)
            } else if model.pivot.rowTotals || model.pivot.columnTotals {
                Text("總計依全部明細重算。平均值不計空白格。")
                    .font(.caption).foregroundStyle(.secondary)
            }
        }
        .padding(12).background(.quaternary.opacity(0.45), in: RoundedRectangle(cornerRadius: 10))
    }
}

private struct LocalScheduleEditor: View {
    @ObservedObject var model: LocalToolsModel
    let mode: LocalSchedule

    private func field(_ key: String) -> Binding<String> {
        Binding(get: { model.arguments[key] ?? "" }, set: { value in
            if model.tool?.schedule == mode { model.arguments[key] = value }
        })
    }

    private func rule(_ second: Bool) -> some View {
        let key = second ? "other" : "expression"
        let expression = field(key)
        return VStack(alignment: .leading, spacing: 6) {
            HStack {
                Text(second ? LocalizedStringKey("排程 B") : LocalizedStringKey("排程 A")).fontWeight(.medium)
                Spacer()
                Menu("常用規則") {
                    Button("每 15 分鐘") { expression.wrappedValue = "*/15 * * * *" }
                    Button("每小時整點") { expression.wrappedValue = "0 * * * *" }
                    Button("每天午夜") { expression.wrappedValue = "0 0 * * *" }
                    Button("週一至週五上午九點") { expression.wrappedValue = "0 9 * * MON-FRI" }
                    Button("每月一日午夜") { expression.wrappedValue = "0 0 1 * *" }
                }.fixedSize()
            }
            HStack {
                TextField("分 時 日 月 星期", text: expression)
                    .font(.system(.body, design: .monospaced))
                    .accessibilityIdentifier("local-tools-field-" + key)
                if mode == .windows {
                    let duration = second ? "other_minutes" : "minutes"
                    Text("持續分鐘")
                    TextField("1–1440", text: field(duration)).frame(width: 80)
                        .accessibilityIdentifier("local-tools-field-" + duration)
                }
            }
        }
    }

    var body: some View {
        let count = field("count")
        let amount = Int(count.wrappedValue).flatMap { (1...32).contains($0.magnitude) ? $0 : nil } ?? 5
        let reverse = Binding(get: { amount < 0 }, set: { count.wrappedValue = String($0 ? -abs(amount) : abs(amount)) })
        let quantity = Binding(get: { abs(amount) }, set: { count.wrappedValue = String(amount < 0 ? -$0 : $0) })
        VStack(alignment: .leading, spacing: 12) {
            Picker("排程模式", selection: Binding(get: { mode }, set: { model.changeSchedule($0) })) {
                Text("排程預覽").tag(LocalSchedule.preview)
                Text("同時啟動").tag(LocalSchedule.overlap)
                Text("執行重疊").tag(LocalSchedule.windows)
            }.labelsHidden().pickerStyle(.segmented)
            rule(false)
            if mode != .preview { rule(true) }
            Divider()
            HStack {
                Text("基準時間")
                TextField("YYYY-MM-DDTHH:MM", text: field("after")).monospacedDigit()
                    .accessibilityIdentifier("local-tools-field-after")
                Button("現在") { field("after").wrappedValue = LocalSchedule.now() }
                Picker("方向", selection: reverse) {
                    Text("往前").tag(true)
                    Text("往後").tag(false)
                }.labelsHidden().frame(width: 92)
                Stepper(value: quantity, in: 1...32) {
                    Text("筆數") + Text(verbatim: " " + String(abs(amount)))
                }.fixedSize().monospacedDigit()
            }
            Text("不含基準時刻。依鐘面時間試算，不套用夏令時間，也不執行工作。")
                .font(.caption).foregroundStyle(.secondary)
        }.textFieldStyle(.roundedBorder).padding(14)
            .background(Color.accentColor.opacity(0.045), in: RoundedRectangle(cornerRadius: 10))
    }
}

struct LocalPackageSummary: Decodable, Identifiable {
    let id, file, category, sha256: String
    let name: [String: String]
    let size, revision: Int

    func title(_ locale: Locale) -> String {
        let code = locale.language.languageCode?.identifier
        return name[code == "zh" ? "zh-TW" : code ?? "en"] ?? name["en"] ?? id
    }

    var categoryLabel: LocalizedStringKey {
        switch category {
        case "productivity": "生產力"
        case "utilities": "實用工具"
        case "development": "開發工具"
        case "media": "多媒體"
        case "games": "遊戲"
        default: "其他"
        }
    }
}

struct LocalPackageDetails: View {
    let info: LocalPackageSummary
    @Environment(\.locale) private var locale
    @Environment(\.dismiss) private var dismiss
    @State private var copied = false

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            HStack(spacing: 12) {
                Image(systemName: "shippingbox").font(.largeTitle).foregroundStyle(Color.accentColor)
                VStack(alignment: .leading, spacing: 4) {
                    Text(verbatim: info.title(locale)).font(.title2.bold()).lineLimit(2)
                    Text(verbatim: info.id).font(.system(.callout, design: .monospaced))
                        .foregroundStyle(.secondary).textSelection(.enabled)
                }
                Spacer()
                Text(verbatim: "v\(info.revision)").font(.headline.monospacedDigit())
                    .padding(.horizontal, 10).padding(.vertical, 5)
                    .background(Color.accentColor.opacity(0.12), in: Capsule())
            }
            Divider()
            Grid(alignment: .leading, horizontalSpacing: 24, verticalSpacing: 10) {
                GridRow { Text("檔案").foregroundStyle(.secondary); Text(verbatim: info.file).textSelection(.enabled) }
                GridRow { Text("類別").foregroundStyle(.secondary); Text(info.categoryLabel) }
                GridRow {
                    Text("檔案大小").foregroundStyle(.secondary)
                    HStack(spacing: 4) {
                        Text(info.size, format: .number).monospacedDigit()
                        Text("位元組")
                    }
                }
            }
            VStack(alignment: .leading, spacing: 6) {
                Text(verbatim: "SHA-256").font(.caption.bold()).foregroundStyle(.secondary)
                Text(verbatim: info.sha256).font(.system(.callout, design: .monospaced))
                    .textSelection(.enabled).fixedSize(horizontal: false, vertical: true)
            }.padding(12).frame(maxWidth: .infinity, alignment: .leading)
                .background(Color.secondary.opacity(0.09), in: RoundedRectangle(cornerRadius: 8))
            HStack {
                Button {
                    NSPasteboard.general.clearContents()
                    copied = NSPasteboard.general.setString(info.sha256, forType: .string)
                } label: {
                    Label(copied ? "已複製" : "複製 SHA-256", systemImage: copied ? "checkmark" : "doc.on.doc")
                }
                Spacer()
                Button("關閉") { dismiss() }.keyboardShortcut(.defaultAction)
            }
        }
        .padding(24).frame(width: 516)
    }
}

private struct LocalPackagePicker: View {
    let model: LocalToolsModel
    @State private var loading = false
    @State private var info: LocalPackageSummary?
    @State private var failed = false

    var body: some View {
        Button {
            let panel = NSOpenPanel()
            panel.allowedContentTypes = [UTType(filenameExtension: "aosapp") ?? .data]
            guard panel.runModal() == .OK, let file = panel.url else { return }
            loading = true
            Task {
                defer { loading = false }
                do { info = try await model.packageInfo(file) }
                catch { failed = true }
            }
        } label: {
            Label("檢視套件資訊", systemImage: "shippingbox")
                .frame(maxWidth: .infinity, alignment: .leading)
        }
        .disabled(loading)
        .sheet(item: $info) { LocalPackageDetails(info: $0) }
        .alert("無法讀取套件", isPresented: $failed) {} message: {
            Text("請選擇格式正確且不超過 64 MiB 的 .aosapp 檔案。")
        }
    }
}

enum UsageEventFormat: String {
    case mixed
    case codexExec = "codex_exec"
    case chatTrailer = "chat_trailer"

    var hint: LocalizedStringKey {
        switch self {
        case .mixed: "沿用費率與視窗設定，略過 Codex 回合總量。"
        case .codexExec: "只計完成回合。沿用費率，不計算單次推論的視窗餘量。"
        case .chatTrailer: "只計 choices 為空陣列且附有用量的聊天片段。"
        }
    }
}

struct UsageFileSelection: Identifiable {
    let id = UUID()
    let url: URL
    let form: LocalRequestDraft
    var format: UsageEventFormat = .mixed

    func options() throws -> String {
        var draft = form
        draft.rows = []
        draft.values["group_by"] = "model"
        draft.values["offset"] = "0"
        draft.values["limit"] = "128"
        if format == .codexExec {
            draft.values["context_window"] = ""
            draft.values["reserve_output"] = ""
        }
        let options = try draft.request()
        guard format != .mixed else { return options }
        // 僅插入固定的列舉值。保留表單驗證過的費率 JSON 原文及精度。
        return "{\"event_format\":\"\(format.rawValue)\"," + options.dropFirst()
    }
}

private struct UsageFileReport: View {
    let selection: UsageFileSelection
    @Environment(\.dismiss) private var dismiss
    @State private var result: LocalToolRunner.Output?
    @State private var error: String?
    @State private var copied = false

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack {
                Label("用量日誌", systemImage: "chart.bar.doc.horizontal").font(.title2.bold())
                Text(verbatim: selection.url.lastPathComponent).lineLimit(1).truncationMode(.middle)
                    .foregroundStyle(.secondary)
                Spacer()
                if let result {
                    Button(copied ? "已複製" : "複製 JSON") {
                        NSPasteboard.general.clearContents()
                        copied = NSPasteboard.general.setString(result.json, forType: .string)
                    }
                }
                Button("關閉") { dismiss() }.keyboardShortcut(.cancelAction)
            }
            if let error {
                Text(verbatim: error).foregroundStyle(.red).textSelection(.enabled)
            } else if let report = result?.report {
                ScrollView { LocalReportView(report: report).padding(2) }
            } else {
                ProgressView("正在讀取用量日誌…").frame(maxWidth: .infinity, maxHeight: .infinity)
            }
        }.padding(20).frame(width: 740, height: 520, alignment: .topLeading)
            .task {
                do {
                    result = try await LocalToolRunner().usageFile(selection.url, options: selection.options())
                } catch {
                    if !Task.isCancelled { self.error = error.localizedDescription }
                }
            }
    }
}

struct LocalToolsWindow: View {
    static let windowID = "local-tools"
    @AppStorage("appLanguage") private var language: AppLanguage = .automatic
    @AppStorage("appPalette") private var palette: AppPalette = .bright
    @StateObject private var model: LocalToolsModel
    @State private var sections: [LocalToolGroup] = []
    @State private var search = ""
    @State private var advanced = false
    @State private var raw = false
    @State private var copied: String?
    @State private var expanded = false
    @State private var showDuplicates = false
    @State private var showDiskUsage = false
    @State private var showComparison = false
    @State private var usageFile: UsageFileSelection?
    @State private var usageFormat: UsageEventFormat = .mixed
    @AppStorage("localToolAutoPreview") private var automatic = true

    init(model: LocalToolsModel? = nil, catalogQuery: String? = nil) {
        _model = StateObject(wrappedValue: model ?? LocalToolsModel())
        _advanced = State(initialValue: catalogQuery != nil)
        _search = State(initialValue: catalogQuery ?? "")
    }

    var body: some View {
        HStack(spacing: 0) {
            sidebar.frame(width: 235)
            Divider()
            if let tool = model.tool {
                details(tool).id(tool.id)
            } else if let message = model.message {
                VStack(spacing: 12) {
                    Text(message).textSelection(.enabled)
                    Button("重新載入") { Task { await model.load() } }
                }.frame(maxWidth: .infinity)
            } else {
                ProgressView().frame(maxWidth: .infinity)
            }
        }
        .frame(minWidth: 790, minHeight: 510)
        .background(palette.surface)
        .preferredColorScheme(palette.scheme)
        .environment(\.locale, language.locale)
        .task { await model.load() }
        .onChange(of: model.catalog.map(\.id), initial: true) { refreshSections() }
        .onChange(of: language) { refreshSections() }
        .onChange(of: model.tool?.id) { expanded = false; raw = false; copied = nil }
        .onChange(of: model.revision) { copied = nil }
        .task(id: automatic ? model.revision : -1) {
            if automatic { await model.preview() }
        }
        .task(id: copied) {
            guard copied != nil else { return }
            try? await Task.sleep(for: .seconds(1.5))
            if !Task.isCancelled { copied = nil }
        }
        .onDisappear { model.select(model.tool) }
    }

    private func refreshSections() {
        sections = LocalToolGroup.sections(model.catalog, locale: language.locale)
    }

    private var sidebar: some View {
        let query = search.trimmingCharacters(in: .whitespacesAndNewlines)
        let lookup = advanced && !query.isEmpty ? query : nil
        let pending = lookup != nil && model.catalogResult?.query != lookup
        let visible = sections.compactMap { group -> LocalToolGroup? in
            guard !query.isEmpty else { return group }
            let items = group.items.filter {
                if advanced { return !pending && model.catalogResult?.matches.contains($0.tool.id) == true }
                return $0.title.localizedCaseInsensitiveContains(query)
                    || $0.tool.name.localizedCaseInsensitiveContains(query)
                    || group.title.localizedCaseInsensitiveContains(query)
                    || ($0.tool.id == "table_query" && (String(localized: "樞紐分析", locale: language.locale)
                        .localizedCaseInsensitiveContains(query) || "pivot".localizedCaseInsensitiveContains(query)))
                    || ($0.tool.id == "storage_report" && (String(localized: "重複檔案", locale: language.locale)
                        .localizedCaseInsensitiveContains(query) || "duplicates".localizedCaseInsensitiveContains(query)
                        || String(localized: "磁碟空間分析", locale: language.locale).localizedCaseInsensitiveContains(query)
                        || String(localized: "比較資料夾", locale: language.locale).localizedCaseInsensitiveContains(query)
                        || "compare folders".localizedCaseInsensitiveContains(query)
                        || "footprint".localizedCaseInsensitiveContains(query)))
            }
            return items.isEmpty ? nil : LocalToolGroup(id: group.id, title: group.title, items: items)
        }
        return VStack(spacing: 0) {
            HStack {
                Button { advanced.toggle() } label: {
                    Image(systemName: advanced ? "line.3.horizontal.decrease.circle.fill" : "line.3.horizontal.decrease.circle")
                        .foregroundStyle(advanced ? Color.accentColor : Color.secondary)
                }
                .buttonStyle(.plain)
                .accessibilityLabel("進階搜尋")
                .accessibilityAddTraits(advanced ? .isSelected : [])
                .accessibilityIdentifier("local-tools-advanced")
                .help("進階搜尋")
                TextField(advanced ? LocalizedStringKey("進階搜尋") : LocalizedStringKey("搜尋工具"), text: $search).textFieldStyle(.plain)
                    .accessibilityIdentifier("local-tools-search")
                if !search.isEmpty {
                    Button { search = "" } label: { Image(systemName: "xmark.circle.fill") }
                        .buttonStyle(.plain).foregroundStyle(.secondary)
                }
            }.padding(8).background(.background, in: RoundedRectangle(cornerRadius: 8)).padding(12)
            .onChange(of: lookup) { if copied == "tool-index" { copied = nil } }
            .task(id: lookup) { await model.searchCatalog(lookup) }
            if advanced {
                HStack {
                    Menu("搜尋範例") {
                        Button("辦公應用程式") { search = "app:office.*" }
                        Button("可輸出 CSV") { search = "param:to=csv" }
                        Button("表格工具") { search = "name:table_*" }
                        Button("支援預檢") { search = "is:checkable" }
                    }
                    .menuStyle(.borderlessButton)
                    .fixedSize()
                    Spacer()
                    if pending {
                        ProgressView().controlSize(.small)
                    } else {
                        Button {
                            if LocalTool.copyIndex(visible.flatMap { $0.items.map(\.tool) }, to: .general) {
                                copied = "tool-index"
                            }
                        } label: {
                            Image(systemName: copied == "tool-index" ? "checkmark" : "doc.on.doc")
                        }
                        .help("複製工具索引")
                        .accessibilityLabel("複製工具索引")
                        .accessibilityIdentifier("local-tools-copy-index")
                        .disabled(visible.isEmpty)
                        .buttonStyle(.borderless)
                    }
                }.padding(.horizontal, 14).padding(.bottom, 6)
            }
            ScrollViewReader { reader in
                ScrollView {
                    LazyVStack(alignment: .leading, spacing: 2) {
                        if let lookup, let result = model.catalogResult, result.query == lookup, let searchFailure = result.failure {
                            Text(verbatim: searchFailure).foregroundStyle(.secondary).padding(12)
                        } else if visible.isEmpty && !search.isEmpty && !pending {
                            Text("沒有符合的工具").foregroundStyle(.secondary).padding(12)
                        }
                        ForEach(visible) { group in
                            Text(group.title).font(.caption.weight(.semibold)).foregroundStyle(.secondary)
                                .padding(.leading, 10).padding(.top, 10).padding(.bottom, 4)
                                .id(group.id)
                            ForEach(group.items, id: \.tool.id) { entry in
                                let active = entry.tool.id == model.tool?.id
                                Button {
                                    if !active {
                                        model.navigate(entry.tool)
                                    }
                                } label: {
                                    HStack(spacing: 9) {
                                        Image(systemName: group.id).frame(width: 18)
                                            .foregroundStyle(active ? Color.white : Color.accentColor)
                                        Text(entry.title).lineLimit(1)
                                        Spacer(minLength: 0)
                                    }
                                    .padding(.horizontal, 10).frame(height: 32)
                                    .foregroundStyle(active ? Color.white : Color.primary)
                                    .background(active ? Color(red: 0.11, green: 0.39, blue: 0.76) : .clear,
                                                in: RoundedRectangle(cornerRadius: 7))
                                    .contentShape(Rectangle())
                                }
                                .buttonStyle(.plain).help(entry.tool.id)
                                .accessibilityAddTraits(active ? .isSelected : [])
                                .id(entry.tool.id)
                            }
                        }
                    }.padding(.horizontal, 10).padding(.bottom, 8)
                }
                .onChange(of: sections.count, initial: true) {
                    guard let id = model.tool?.id,
                          let group = visible.first(where: { $0.items.contains { $0.tool.id == id } }) else { return }
                    reader.scrollTo(group.id, anchor: .top)
                    reader.scrollTo(id)
                }
                .onChange(of: model.tool?.change) {
                    if let mode = model.tool?.change { reader.scrollTo(mode.rawValue) }
                }
                .onChange(of: model.tool?.schedule) {
                    if let mode = model.tool?.schedule { reader.scrollTo(mode.rawValue) }
                }
                .onChange(of: visible.first?.items.first?.tool.id) {
                    if let first = visible.first?.items.first { reader.scrollTo(first.tool.id, anchor: .top) }
                }
                .onMoveCommand { direction in
                    guard direction == .up || direction == .down else { return }
                    let rows = visible.flatMap { $0.items.map(\.tool) }
                    let index = rows.firstIndex { $0.id == model.tool?.id } ?? -1
                    let next = max(0, index + (direction == .up ? -1 : 1))
                    if rows.indices.contains(next), next != index {
                        model.navigate(rows[next])
                        reader.scrollTo(rows[next].id)
                    }
                }
            }
            Divider()
            LocalPackagePicker(model: model).padding(.horizontal, 12).padding(.top, 10)
            HStack {
                Label("只在本機運算", systemImage: "lock")
                Spacer()
                if !pending {
                    Text(visible.reduce(0) { $0 + $1.items.count }, format: .number).monospacedDigit()
                }
            }.font(.caption).foregroundStyle(.secondary).padding(14)
        }.background(Color.accentColor.opacity(0.055))
    }

    private func details(_ tool: LocalTool) -> some View {
        let title = sections.lazy.compactMap { $0.items.first { $0.tool.id == tool.id }?.title }.first ?? tool.id
        return VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 4) {
                    Text(title).font(.title2.bold())
                    Text(tool.id).font(.system(.caption, design: .monospaced)).foregroundStyle(.secondary)
                        .textSelection(.enabled)
                }
                Spacer()
                if tool.spec != nil {
                    Picker("輸入模式", selection: Binding(get: { model.form != nil },
                        set: { model.switchInput(toForm: $0) })) {
                        Text("表單").tag(true)
                        Text("原始輸入").tag(false)
                    }.labelsHidden().pickerStyle(.segmented).frame(width: 144)
                }
                if tool.id == "desktop.calculate_flow" {
                    Menu("套用範例") {
                        Button("單筆計算") { model.useExample() }
                        Button("批次計算") { model.useExample(.batch) }
                        Button("批次報價") { model.useExample(.quotes) }
                        Button("跨時區行程表 · CSV") { model.useExample(.itinerary) }
                        Button("試算表調價 · TSV") { model.useExample(.prices) }
                    }.fixedSize()
                } else if tool.example != nil {
                    Button("套用範例") { model.useExample() }
                }
                Button("重設", systemImage: "arrow.counterclockwise") { model.select(tool) }
            }.padding(.horizontal, 20).padding(.vertical, 13)
            Divider()
            ScrollView {
                VStack(alignment: .leading, spacing: 12) {
                    DisclosureGroup("工具說明", isExpanded: $expanded) {
                        Text(tool.description).textSelection(.enabled)
                            .fixedSize(horizontal: false, vertical: true)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(.top, 5)
                    }.font(.callout).foregroundStyle(.secondary)
                    if tool.id == "table_query" {
                        Picker("表格操作", selection: $model.pivot.enabled) {
                            Text("查詢條件").tag(false)
                            Text("樞紐分析").tag(true)
                        }.pickerStyle(.segmented).labelsHidden().fixedSize()
                            .accessibilityIdentifier("local-tools-pivot-mode")
                    }
                    if tool.id == "table_query", model.pivot.enabled {
                        HStack {
                            Text("資料來源").font(.headline)
                            Spacer()
                            Picker("來源格式", selection: Binding(get: { model.arguments["from"] ?? "csv" },
                                set: { if model.tool?.id == "table_query" { model.arguments["from"] = $0 } })) {
                                ForEach(tool.inputSchema.properties["from"]?.enum ?? [], id: \.self) { key in
                                    Text(verbatim: key.uppercased()).tag(key)
                                }
                            }.fixedSize()
                        }
                        field("text", tool: tool)
                        LocalPivotEditor(model: model, tool: tool)
                    } else if let mode = tool.schedule {
                        LocalScheduleEditor(model: model, mode: mode)
                    } else if let change = tool.change {
                        if model.previousComparison != nil {
                            Button("返回比對", systemImage: "arrow.backward") {
                                Task { await model.restoreComparison() }
                            }.disabled(model.busy)
                        }
                        HStack(alignment: .top, spacing: 14) {
                            field(change.compares ? "left" : "text", tool: tool)
                            field(change.compares ? "right" : "patch", tool: tool)
                        }
                        if change.compares {
                            HStack(spacing: 14) {
                                field("context", tool: tool)
                                if change == .select { field("hunks", tool: tool) }
                                if change == .whitespace { field("whitespace", tool: tool) }
                            }
                        }
                    } else if let form = model.form {
                        if tool.id == "usage_report" {
                            HStack {
                                Picker("統計來源", selection: $usageFormat) {
                                    Text("逐次推論").tag(UsageEventFormat.mixed)
                                    Text("Codex CLI · 完成回合").tag(UsageEventFormat.codexExec)
                                    Text("LocalAI · 串流結尾").tag(UsageEventFormat.chatTrailer)
                                }.fixedSize().accessibilityIdentifier("local-tools-usage-format")
                                Button("分析用量日誌…", systemImage: "doc.badge.magnifyingglass") {
                                    let panel = NSOpenPanel()
                                    panel.allowsMultipleSelection = false
                                    if panel.runModal() == .OK, let url = panel.url {
                                        usageFile = UsageFileSelection(url: url, form: form, format: usageFormat)
                                    }
                                }.disabled(model.busy).accessibilityIdentifier("local-tools-usage-file")
                                 .sheet(item: $usageFile) { UsageFileReport(selection: $0) }
                            }
                            Text(usageFormat.hint).font(.callout).foregroundStyle(.secondary)
                        }
                        if tool.id == "table_mask" {
                            Text("只輸出規則指定的欄位。同欄同值共用代號，分享前請檢查保留欄位。")
                                .font(.callout).foregroundStyle(.secondary)
                        }
                        if tool.id == "storage_report" {
                            HStack {
                                Button("選取資料夾", systemImage: "folder.badge.plus") {
                                    let panel = NSOpenPanel()
                                    panel.canChooseDirectories = true
                                    panel.canChooseFiles = false
                                    panel.allowsMultipleSelection = false
                                    panel.resolvesAliases = false
                                    if panel.runModal() == .OK, let url = panel.url {
                                        Task { await model.importFolder(url) }
                                    }
                                }.disabled(model.busy)
                                if form.values["baseline"]?.isEmpty == false {
                                    if form.values["data"]?.isEmpty == false {
                                        Button("移除基準") { Task { await model.unpinStorage() } }
                                    } else {
                                        Button("還原清單") { Task { await model.unpinStorage() } }
                                    }
                                } else {
                                    Button("設為基準", systemImage: "pin") { model.pinStorage() }
                                        .disabled(model.busy || model.output?.report?.storage == nil)
                                }
                                Spacer()
                                Button("重複檔案", systemImage: "doc.on.doc") { showDuplicates = true }
                                    .accessibilityIdentifier("local-tools-duplicates")
                                    .sheet(isPresented: $showDuplicates) {
                                        LocalDuplicateFiles(size: form.values["size"] ?? "")
                                    }
                            }
                            HStack(spacing: 10) {
                                Button("磁碟空間分析", systemImage: "internaldrive") { showDiskUsage = true }
                                    .accessibilityIdentifier("local-tools-footprint")
                                    .sheet(isPresented: $showDiskUsage) { LocalDiskUsage() }
                                Button("比較資料夾", systemImage: "arrow.left.arrow.right") { showComparison = true }
                                    .accessibilityIdentifier("local-tools-compare-folders")
                                    .sheet(isPresented: $showComparison) { LocalFolderComparison() }
                            }
                            Text("容量清單僅匯入路徑與大小。掃描重複檔案或比較資料夾時會讀取檔案內容。")
                                .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                        }
                        LocalFormEditor(model: model, draft: form)
                    } else {
                        let choices = tool.fields.filter { tool.inputSchema.properties[$0]?.enum != nil }
                        ForEach(tool.fields.filter { !choices.contains($0) }, id: \.self) { key in
                            field(key, tool: tool)
                        }
                        if !choices.isEmpty {
                            LazyVGrid(columns: [GridItem(.adaptive(minimum: 150), spacing: 14)], spacing: 12) {
                                ForEach(choices, id: \.self) { key in field(key, tool: tool) }
                            }
                        }
                    }
                    HStack {
                        Button {
                            if model.copy(tool.id == "table_mask" ? .policy : .request, to: .general) { copied = "request" }
                        } label: {
                            if copied == "request" { Label("已複製", systemImage: "checkmark") }
                            else if tool.id == "table_mask" { Label("複製規則", systemImage: "doc.on.doc") }
                            else if tool.id == "env_compare" { Label("複製 MCP 範例", systemImage: "chevron.left.forwardslash.chevron.right") }
                            else { Label("複製 MCP 呼叫", systemImage: "chevron.left.forwardslash.chevron.right") }
                        }.buttonStyle(.borderless)
                            .disabled(tool.id == "table_mask" && model.form?.rows.isEmpty != false)
                        Spacer()
                        if let form = model.form {
                            if tool.id == "table_mask" {
                                Button("讀取欄名", systemImage: "tablecells") {
                                    Task { await model.inspectColumns() }
                                }.disabled(model.busy || form.values["data"]?.isEmpty != false)
                                .help("重新讀取會將所有欄位設為遮蔽")
                            } else if tool.id == "table_profile" {
                                Button("複製規則", systemImage: copied == "policy" ? "checkmark" : "doc.on.doc") {
                                    if model.copy(.policy, to: .general) { copied = "policy" }
                                }.disabled(form.rows.isEmpty)
                                Button("貼上規則", systemImage: "doc.on.clipboard") {
                                    Task { await model.pasteProfileRules(from: .general) }
                                }.disabled(model.busy)
                            } else if form.rows.isEmpty, form.spec.grid?.minRows == 0 {
                                Button("新增容量", systemImage: "plus") { model.form?.append() }
                            }
                        }
                        if model.form != nil || tool.schedule != nil || tool.change != nil || model.pivot.enabled {
                            Toggle("自動試算", isOn: $automatic).toggleStyle(.checkbox)
                        }
                        if model.busy { ProgressView().controlSize(.small) }
                        Button("執行", systemImage: "play.fill") {
                            Task { await model.evaluate() }
                        }.keyboardShortcut(.return, modifiers: .command)
                            .buttonStyle(.borderedProminent).controlSize(.large).disabled(model.busy)
                            .accessibilityIdentifier("local-tools-run")
                    }
                    Divider()
                    output
                }.padding(.horizontal, 20).padding(.vertical, 12)
            }
        }
    }

    private func caption(_ key: String) -> Text {
        switch key {
        case "left" where model.tool?.change != nil: Text("原文")
        case "right" where model.tool?.change != nil: Text("新版")
        case "text" where model.tool?.change == .apply: Text("原文")
        case "text" where model.tool?.change == .reverse: Text("新版")
        case "patch" where model.tool?.change != nil: Text("統一格式差異")
        case "context": Text("前後保留行數")
        case "whitespace": Text("空白比對方式")
        case "hunks": Text("差異區塊")
        case "added": Text("新增行數")
        case "removed": Text("刪除行數")
        case "text", "request": Text("輸入資料")
        case "expression": Text("算式")
        case "zone": Text("時區")
        case "from": Text("來源格式")
        case "to": Text("輸出格式")
        case "action": Text("操作")
        case "mode": Text("模式")
        case "query": Text("查詢條件")
        case "columns": Text("欄數")
        case "rows": Text("列數")
        case "average": Text("目前平均")
        case "completed_percent": Text("已完成權重（%）")
        case "required_average": Text("待評所需平均")
        case "maximum": Text("最高分")
        case "minimum": Text("最低分")
        case "target": Text("目標分數")
        default: Text(verbatim: key)
        }
    }

    private func field(_ key: String, tool: LocalTool) -> some View {
        let value = Binding<String>(
            get: { model.arguments[key] ?? "" },
            set: { if model.tool?.id == tool.id { model.arguments[key] = $0 } }
        )
        let options = tool.inputSchema.properties[key]
        return VStack(alignment: .leading, spacing: 6) {
            if !(key == "text" && tool.id == "table_query" && model.pivot.enabled) {
                caption(key).font(.headline)
            }
            if let choices = options?.enum {
                Picker(selection: value) {
                    ForEach(choices, id: \.self) { option in
                        if key == "whitespace", let title = LocalTextChange.whitespaceNames[option] {
                            Text(LocalizedStringKey(title)).tag(option)
                        } else { Text(verbatim: option).tag(option) }
                    }
                } label: { caption(key) }
                    .labelsHidden().frame(maxWidth: .infinity)
            } else if ["text", "request", "left", "right", "before", "after", "lookup", "patch"].contains(key) {
                TextEditor(text: value)
                    .font(.system(.body, design: .monospaced)).scrollContentBackground(.hidden)
                    .autocorrectionDisabled(tool.change != nil)
                    .frame(height: tool.change != nil ? 165 : (tool.fields.count == 1 || (tool.id == "table_query" && model.pivot.enabled) ? 154 : 104)).padding(9)
                    .background(.background, in: RoundedRectangle(cornerRadius: 9))
                    .overlay(RoundedRectangle(cornerRadius: 9).stroke(.quaternary))
                    .accessibilityLabel(caption(key))
            } else {
                TextField(key, text: value).textFieldStyle(.roundedBorder).controlSize(.large)
            }
        }.help(options?.description ?? key).accessibilityIdentifier("local-tools-field-" + key)
    }

    private func copyShopping(_ text: String) {
        NSPasteboard.general.clearContents()
        if NSPasteboard.general.setString(text, forType: .string) { copied = "shopping" }
    }

    private var output: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack {
                Text("結果").font(.headline)
                Spacer()
                if let value = model.output {
                    if !raw, let batches = value.report?.shoppingBatches, let first = batches.first {
                        if batches.count == 1 {
                            Button(copied == "shopping" ? "已複製" : "複製採買清單") { copyShopping(first) }
                        } else {
                            Menu("複製採買清單") {
                                ForEach(batches.indices, id: \.self) { index in
                                    Button("第 \(index + 1) 批，共 \(batches.count) 批") { copyShopping(batches[index]) }
                                }
                            }
                        }
                    }
                    if !raw, let report = value.report, !report.rows.isEmpty, !report.truncated {
                        Button(copied == "table" ? "已複製" : (model.tool?.schedule == nil && model.page == nil && report.nextOffset == nil ? "複製表格" : "複製本頁")) {
                            if let table = report.table(locale: language.locale) {
                                NSPasteboard.general.clearContents()
                                if NSPasteboard.general.setString(table, forType: .string) { copied = "table" }
                            }
                        }
                    }
                    if value.text != nil || value.report != nil {
                        Toggle("檢視原始 JSON", isOn: $raw).toggleStyle(.checkbox)
                    }
                    Button {
                        if model.copy(raw ? .json : .result, to: .general) { copied = "output" }
                    } label: {
                        if copied == "output" { Label("已複製", systemImage: "checkmark") }
                        else if raw || value.text == nil { Label("複製 JSON", systemImage: "doc.on.doc") }
                        else { Label("複製結果", systemImage: "doc.on.doc") }
                    }
                }
            }
            if let error = model.message {
                Label(error, systemImage: "exclamationmark.triangle")
                    .foregroundStyle(.red).textSelection(.enabled)
            } else if let value = model.output {
                if let report = value.report, !raw {
                    if model.tool?.schedule != nil {
                        HStack {
                            Button("上一頁", systemImage: "chevron.left") {
                                Task { await model.moveSchedule(back: true) }
                            }.disabled(model.scheduleHistory.isEmpty || model.busy)
                            Button("下一頁", systemImage: "chevron.right") {
                                Task { await model.moveSchedule(back: false) }
                            }.disabled(report.nextScheduleTime == nil || model.busy)
                            if report.rows.isEmpty {
                                Text("查無符合的時刻").foregroundStyle(.secondary)
                            }
                        }
                    }
                    if let page = model.page {
                        HStack {
                            Button("上一頁", systemImage: "chevron.left") {
                                Task { await model.movePage(to: page.previous) }
                            }.disabled(page.previous == nil || model.busy)
                            Button("下一頁", systemImage: "chevron.right") {
                                Task { await model.movePage(to: page.next) }
                            }.disabled(page.next == nil || model.busy)
                        }
                    }
                    if model.form == nil, let offset = report.nextOffset {
                        HStack {
                            Text("下一頁起始索引")
                            Text(verbatim: String(offset)).monospacedDigit()
                        }
                    }
                    if model.tool?.id == "reconcile_report", let draft = model.form {
                        if !(draft.values["reference"] ?? "").isEmpty {
                            Button("回到全部單號", systemImage: "arrow.backward") {
                                Task { await model.inspectReference("") }
                            }.disabled(model.busy)
                        } else if !report.rows.isEmpty {
                            Menu("查看單號明細") {
                                ForEach(report.rows.indices, id: \.self) { index in
                                    let reference = report.rows[index][0]
                                    Button { Task { await model.inspectReference(reference) } }
                                    label: { Text(verbatim: reference) }
                                }
                            }.fixedSize().disabled(model.busy)
                        }
                    }
                    if let schema = report.inferredSchema {
                        HStack {
                            if model.form != nil {
                                Button("套用推導規格") { Task { await model.applySchema() } }.disabled(model.busy)
                            }
                            Button(copied == "schema" ? "已複製" : "複製規格") {
                                NSPasteboard.general.clearContents()
                                if NSPasteboard.general.setString(schema, forType: .string) { copied = "schema" }
                            }
                        }
                        DisclosureGroup("查看推導規格") {
                            Text(verbatim: schema).font(.system(.caption, design: .monospaced)).textSelection(.enabled)
                        }
                    }
                    if model.tool?.id == "output_eval", model.form != nil {
                        HStack {
                            Button("本次輸出設為基準") { Task { await model.pinOutputs() } }
                                .disabled(!report.canSetBaseline || model.busy)
                            if !report.canSetBaseline { Text("請先補齊全部案例輸出").font(.caption) }
                        }
                        if !report.reasonCounts.isEmpty {
                            LazyVGrid(columns: [GridItem(.adaptive(minimum: 142))], alignment: .leading) {
                                ForEach(report.reasonCounts, id: \.0) { code, count in
                                    let selected = model.form?.values["reason"] == code
                                    Button {
                                        model.form?.edit("reason", value: selected ? "" : code)
                                        Task { await model.evaluate() }
                                    } label: {
                                        HStack {
                                            if selected { Image(systemName: "checkmark") }
                                            Text(LocalizedStringKey(LocalRequestSpec.evalReasons[code] ?? code))
                                            Text(verbatim: String(count)).monospacedDigit()
                                        }
                                    }.disabled(model.busy)
                                }
                            }
                        }
                    }
                    if report.planned {
                        Text("只檢查規格，尚未執行。索引從 0 開始，待驗參數需等執行時核對。")
                            .font(.caption).foregroundStyle(.secondary)
                    }
                    LocalReportView(report: report, browse: model.form == nil ? nil : { scope in
                        Task { await model.browseStorage(scope) }
                    }, filterCategory: model.form == nil ? nil : { key in
                        Task { await model.selectStorageCategory(key) }
                    }, filterMonth: model.form == nil ? nil : { month in
                        guard !model.busy, model.tool?.id == "subscription_calendar" else { return }
                        model.form?.edit("month", value: month)
                        Task { await model.evaluate() }
                    }, filterHour: model.form == nil ? nil : { hour in
                        Task { await model.filterLogHour(hour) }
                    })
                    if model.tool?.id == "meeting_windows" {
                        if report.rows.isEmpty {
                            Text("找不到共同時段，請調整班表、天數或會議長度。").foregroundStyle(.secondary)
                        } else {
                            Button("將本頁帶入時段投票", systemImage: "calendar.badge.plus") {
                                model.preparePoll()
                            }.disabled(model.busy)
                        }
                    }
                    if report.failuresOnly && !report.planned {
                        if report.allRowsPassed {
                            Label("全部通過。成功列只保留統計。", systemImage: "checkmark.circle")
                        } else if !report.failedRows.isEmpty {
                            Label("只列失敗，成功列只保留統計。", systemImage: "line.3.horizontal.decrease.circle")
                        }
                    }
                    if !report.failedRows.isEmpty && model.form != nil {
                        Button("選取失敗列並返回預檢", systemImage: "arrow.counterclockwise") {
                            model.selectFailedRows()
                        }.disabled(model.busy)
                    }
                    if report.planned && model.form != nil {
                        Button("執行此流程", systemImage: "play.fill") {
                            Task { await model.runPlannedFlow() }
                        }.disabled(model.busy)
                    }
                } else if !raw, !value.metrics.isEmpty {
                    LazyVGrid(columns: [GridItem(.adaptive(minimum: 145), spacing: 10)], spacing: 10) {
                        ForEach(value.metrics.filter { model.tool?.change == nil || ["added", "removed", "hunks"].contains($0.0) }.prefix(6), id: \.0) { key, number in
                            VStack(alignment: .leading, spacing: 5) {
                                caption(key).foregroundStyle(.secondary).font(.caption)
                                Text(verbatim: number).font(.title3.weight(.semibold)).monospacedDigit()
                                    .foregroundStyle(Color.accentColor).textSelection(.enabled)
                            }.frame(maxWidth: .infinity, alignment: .leading)
                                .padding(12).background(Color.accentColor.opacity(0.07), in: RoundedRectangle(cornerRadius: 9))
                        }
                    }
                }
                if !raw, let mode = model.tool?.change, let text = value.text {
                    if value.metrics.contains(where: { $0.0 == "coarse" && $0.1 == "1" }) {
                        Label("變更過多，部分內容以整段替換呈現。", systemImage: "exclamationmark.triangle")
                    }
                    if mode != .ranges && (!mode.compares || !text.isEmpty) && text.utf8.count <= 32768 {
                        Button(mode.producesPatch ? "預覽套用結果" : "以結果反向驗證") {
                            Task { await model.previewPatch() }
                        }.disabled(model.busy)
                    }
                }
                if !raw, model.tool?.change?.producesPatch == true, let patch = value.text {
                    LocalPatchPreview(patch: patch).id(model.revision)
                } else if !raw, model.tool?.change == .ranges, let rows = value.preview {
                    LocalChangeRanges(rows: rows).id(model.revision)
                } else if let preview = value.preview, !raw {
                    let isPivot = model.tool?.id == "table_query" && model.pivot.enabled
                    let rows = isPivot ? model.pivot.preview(preview, headers: model.pivotHeaders) : preview
                    let hasFooter = isPivot && model.pivot.columnTotals && rows.count > 1
                    let count = rows.first?.count ?? 0
                    if count > 5 {
                        ScrollView(.horizontal) {
                            LocalResultGrid(rows: rows, localized: false, footer: hasFooter)
                                .frame(minWidth: CGFloat(count) * 112)
                        }
                    } else {
                        LocalResultGrid(rows: rows, localized: false, footer: hasFooter)
                    }
                } else if raw || value.report?.showPayload != false {
                    let result = raw ? value.json : value.text ?? value.json
                    ScrollView([.horizontal, .vertical]) {
                        Text(verbatim: String(result.prefix(16000)))
                            .textSelection(.enabled).font(.system(.body, design: .monospaced))
                            .fixedSize().padding(12)
                    }.frame(maxWidth: .infinity, minHeight: 128, maxHeight: 340, alignment: .topLeading)
                        .background(.quaternary.opacity(0.5), in: RoundedRectangle(cornerRadius: 9))
                    if result.dropFirst(16000).first != nil {
                        Text("僅預覽前 16,000 字，複製可取得完整結果。").font(.caption).foregroundStyle(.secondary)
                    }
                }
            } else if !model.busy {
                Text("輸入資料後按「執行」，或按 ⌘↩。").foregroundStyle(.secondary)
            }
        }
    }
}
#endif
