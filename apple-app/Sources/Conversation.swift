import Darwin
import Foundation
import Observation

// 每次模型請求只取完成事件的整數計數，略過其他供應商欄位。
struct ModelRound: Equatable, Codable, Sendable {
    let input: UInt32?
    let cached: UInt32?
    let output: UInt32?
    let reasoning: UInt32?

    init(usage: Any?) {
        func count(_ value: Any?) -> UInt32? {
            guard let n = value as? NSNumber, CFGetTypeID(n) != CFBooleanGetTypeID(),
                  !["d", "f"].contains(String(cString: n.objCType)) else { return nil }
            return UInt32(n.stringValue)
        }
        let fields = usage as? [String: Any] ?? [:]
        let responses = fields["input_tokens"] != nil ||
            (fields["prompt_tokens"] == nil && fields["output_tokens"] != nil)
        let first = responses ? "input_tokens" : "prompt_tokens"
        let last = responses ? "output_tokens" : "completion_tokens"
        input = count(fields[first])
        output = count(fields[last])
        let read = count((fields[first + "_details"] as? [String: Any])?["cached_tokens"] ?? fields["cached_input_tokens"])
        let thought = count((fields[last + "_details"] as? [String: Any])?["reasoning_tokens"] ?? fields["reasoning_output_tokens"])
        cached = input.flatMap { limit in read.flatMap { $0 <= limit ? $0 : nil } }
        reasoning = output.flatMap { limit in thought.flatMap { $0 <= limit ? $0 : nil } }
    }

    init(input: Int, prefix: Int, output: Int) {
        self.input = UInt32(input)
        self.cached = UInt32(prefix)
        self.output = UInt32(output)
        self.reasoning = nil
    }
}

// 同批完全相同的讀取只計一次耗時。舊版沒有執行資料，保留為未知。
enum ToolRun: Codable, Equatable, Sendable {
    case executed(milliseconds: UInt32, failed: Bool)
    case reused
}

struct ToolTotals: Codable, Sendable {
    private(set) var executions = 0
    private(set) var failed = 0
    private(set) var reused = 0
    private(set) var untracked = 0
    private(set) var milliseconds: UInt64 = 0
    private(set) var longest: UInt32 = 0

    mutating func add(_ run: ToolRun?) {
        switch run {
        case .executed(let duration, let error):
            executions += 1
            if error { failed += 1 }
            milliseconds += UInt64(duration)
            longest = max(longest, duration)
        case .reused: reused += 1
        case nil: untracked += 1
        }
    }

    var fields: [String: Any] {
        ["executions": executions, "failed": failed, "reused": reused, "untracked": untracked,
         "duration_ms": executions > 0 ? milliseconds as Any : NSNull(),
         "longest_ms": executions > 0 ? longest as Any : NSNull()]
    }
}

// 暫存統計只含數字，工具名稱僅供目前桌面顯示。
struct ToolBatch: Codable, Sendable, Equatable {
    let total: Int
    let coalesced: Int
    var completed = 0
    var failed = 0

    func fields(running: Int) -> [String: Int] {
        ["total": total, "completed": completed, "failed": failed,
         "queued": total - completed - running, "coalesced": coalesced]
    }
}

struct ToolActivity: Sendable, Equatable {
    let names: [String]
    let batch: ToolBatch?
}

// 工具名稱、參數、結果與呼叫識別碼不進入派送摘要。
enum ToolEvent: Sendable {
    case planned(jobs: Int, coalesced: Int)
    case sent(write: Bool)
    case replied(write: Bool, failed: Bool)
}

typealias ToolObserver = @MainActor @Sendable (ToolEvent) -> Void

struct ToolAttempt: Codable, Sendable, Equatable {
    enum Status: String, Codable, Sendable { case running, completed, cancelled, failed, interrupted }
    fileprivate(set) var status: Status = .running
    private(set) var planned = 0
    private(set) var coalesced = 0
    private(set) var sent = 0
    private(set) var replied = 0
    private(set) var failed = 0
    private(set) var writes = 0
    private(set) var writesReplied = 0

    var unsent: Int { planned - sent }
    var unconfirmed: Int { sent - replied }
    var unconfirmedWrites: Int { writes - writesReplied }

    mutating func record(_ event: ToolEvent) {
        switch event {
        case .planned(let jobs, let merged):
            planned += jobs
            coalesced += merged
        case .sent(let write):
            sent += 1
            if write { writes += 1 }
        case .replied(let write, let error):
            replied += 1
            if write { writesReplied += 1 }
            if error { failed += 1 }
        }
    }

    var fields: [String: Any] {
        ["status": status.rawValue, "planned": planned, "coalesced": coalesced, "sent": sent,
         "replied": replied, "failed": failed, "not_sent": unsent, "unconfirmed": unconfirmed,
         "writes": writes, "unconfirmed_writes": unconfirmedWrites]
    }
}

// 只為需要核對的提問保留摘要。正常結束前的最後一次修改另存，避免正常回覆擠掉舊紀錄。
struct ToolReviewLog: Codable, Sendable {
    struct Record: Codable, Sendable, Equatable {
        let milliseconds: Int64
        let attempt: ToolAttempt
        // 舊版沒有這個欄位，視同尚未核對。使用者標記與工具回報各自獨立。
        fileprivate var reviewed: Bool?

        var isReviewed: Bool { reviewed == true }
        var date: Date { Date(timeIntervalSince1970: Double(milliseconds) / 1000) }
        var fields: [String: Any] {
            var result = attempt.fields
            result["recorded_at_ms"] = milliseconds
            result["reviewed"] = isReviewed
            return result
        }

        // 磁碟資料可能損毀。先驗證各項關係，才可做減法或顯示日期。
        var valid: Bool {
            let a = attempt
            guard (0...253402300799999).contains(milliseconds), a.status != .running,
                  (1...Int(UInt32.max)).contains(a.planned), (0...Int(UInt32.max)).contains(a.coalesced),
                  (0...a.planned).contains(a.sent), (0...a.sent).contains(a.replied),
                  (0...a.replied).contains(a.failed), (0...a.sent).contains(a.writes),
                  (0...min(a.writes, a.replied)).contains(a.writesReplied),
                  a.unconfirmedWrites <= a.unconfirmed else { return false }
            return (a.status != .completed || a.unconfirmedWrites > 0) &&
                (a.status != .interrupted || a.writes > 0)
        }
    }

    private struct Archive: Codable {
        let records: [Record]
        let checkpoint: Record?

        func write(to url: URL) throws {
            try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
            try JSONEncoder().encode(self).write(to: url, options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
        }
    }

    enum Edit {
        case setReviewed(index: Int, value: Bool)
        case removeReviewed
    }

    static let limit = 8
    private(set) var records = [Record]()
    private(set) var saved = true
    private var unreadable = false
    var pendingCount: Int { records.filter { !$0.isReviewed }.count }

    func visibleIndices(writesOnly: Bool, pendingOnly: Bool) -> [Int] {
        records.indices.filter { (!writesOnly || records[$0].attempt.writes > 0) && (!pendingOnly || !records[$0].isReviewed) }
    }

    mutating func restore(from url: URL) {
        do {
            let info = try url.resourceValues(forKeys: [.fileSizeKey, .isRegularFileKey, .isSymbolicLinkKey])
            guard info.isRegularFile == true, info.isSymbolicLink != true,
                  let size = info.fileSize, size <= 8192 else { throw CocoaError(.fileReadCorruptFile) }
            let archive = try JSONDecoder().decode(Archive.self, from: Data(contentsOf: url))
            guard archive.records.count <= Self.limit, archive.records.allSatisfy(\.valid),
                  archive.checkpoint.map({ $0.valid && !$0.isReviewed && $0.attempt.status == .interrupted }) ?? true
            else { throw CocoaError(.fileReadCorruptFile) }
            records = archive.records
            if let pending = archive.checkpoint { prepend(pending) }
        } catch let error as CocoaError where error.code == .fileReadNoSuchFile {
            return
        } catch {
            // 保留無法解析的檔案，讓使用者決定是否清除。對話與新摘要仍可在記憶體運作。
            unreadable = true
            saved = false
        }
    }

    private mutating func prepend(_ entry: Record) {
        if records.count == Self.limit {
            records.remove(at: records.lastIndex(where: \.isReviewed) ?? records.count - 1)
        }
        records.insert(entry, at: 0)
    }

    mutating func store(_ attempt: ToolAttempt, at url: URL) {
        let pending = attempt.status == .running
        var snapshot = attempt
        if pending { snapshot.status = .interrupted }
        let record = Record(milliseconds: Int64(Date().timeIntervalSince1970 * 1000), attempt: snapshot)
        // 正常完成且所有寫入已回覆時只撤掉檢查點，保留前次待核對紀錄。
        if !pending && record.valid { prepend(record) }
        guard !unreadable else { return }
        do {
            try Archive(records: records, checkpoint: pending ? record : nil).write(to: url)
            saved = true
        } catch { saved = false }
    }

    mutating func apply(_ edit: Edit, matching snapshot: [Record], at url: URL) throws {
        // 同一毫秒可能有多筆紀錄，須依當時看見的整份清單核對位置。
        guard saved, records == snapshot else { throw CocoaError(.fileWriteUnknown) }
        var updated = records
        switch edit {
        case .setReviewed(let index, let value):
            guard updated.indices.contains(index) else { throw CocoaError(.fileWriteUnknown) }
            updated[index].reviewed = value ? true : nil
        case .removeReviewed:
            updated.removeAll(where: \.isReviewed)
        }
        guard updated != records else { return }
        var disk = Self()
        disk.restore(from: url)
        guard disk.saved, disk.records == records else { throw CocoaError(.fileWriteUnknown) }
        // 恢復過的檢查點已列在清單內，不能再寫一次。落盤成功才變更畫面。
        try Archive(records: updated, checkpoint: nil).write(to: url)
        records = updated
    }

    mutating func clear(at url: URL) throws {
        // 只移除這個檔名，不遞迴刪除同名目錄。
        if unlink(url.path) != 0, errno != ENOENT { throw CocoaError(.fileWriteUnknown) }
        self = Self()
    }
}

// 只統計已提交的對話。輸入、輸出可各自缺值，細項的分母只包含有回報的回合。
struct ConversationUsage: Codable, Sendable {
    struct Counts: Codable, Sendable {
        private(set) var reported = 0
        private(set) var tokens: UInt64 = 0
        private(set) var detailReported = 0
        private(set) var detailBase: UInt64 = 0
        private(set) var detailTokens: UInt64 = 0

        mutating func add(_ value: UInt32?, detail: UInt32?) {
            guard let value else { return }
            reported += 1
            tokens += UInt64(value)
            if let detail, detail <= value {
                detailReported += 1
                detailBase += UInt64(value)
                detailTokens += UInt64(detail)
            }
        }

        var frame: String {
            "\(reported)\t\(tokens)\t\(detailReported)\t\(detailBase)\t\(detailTokens)"
        }
    }

    struct Totals: Codable, Sendable {
        private(set) var rounds = 0
        private(set) var input = Counts()
        private(set) var output = Counts()

        var incomplete: Bool { input.reported < rounds || output.reported < rounds }

        static func summarize(_ values: [ModelRound]) -> Self? {
            guard !values.isEmpty else { return nil }
            var result = Self()
            for value in values { result.add(value) }
            return result
        }

        mutating func add(_ round: ModelRound) {
            rounds += 1
            input.add(round.input, detail: round.cached)
            output.add(round.output, detail: round.reasoning)
        }
    }

    private(set) var replies = 0
    private(set) var tools = 0
    fileprivate(set) var runningTools = 0
    fileprivate(set) var batch: ToolBatch?
    fileprivate(set) var attempt: ToolAttempt?
    fileprivate(set) var reviews = ToolReviewLog()
    private(set) var toolTotal = ToolTotals()
    private(set) var latestTools: ToolTotals?
    private(set) var trackedReplies = 0
    private(set) var latest: Totals?
    private(set) var total = Totals()

    mutating func append(_ entries: [TranscriptEntry],
                         onReply: (Int, ToolTotals, Totals?) -> Void = { _, _, _ in }) {
        var currentTools = ToolTotals()
        for (offset, entry) in entries.enumerated() {
            switch entry.kind {
            case .user: currentTools = ToolTotals()
            case .tool:
                tools += 1
                toolTotal.add(entry.run)
                currentTools.add(entry.run)
            case .assistant:
                replies += 1
                latestTools = currentTools
                latest = entry.usage.flatMap(Totals.summarize)
                onReply(offset, currentTools, latest)
                currentTools = ToolTotals()
                if let usage = entry.usage, !usage.isEmpty {
                    trackedReplies += 1
                    for round in usage { total.add(round) }
                }
            }
        }
    }

    static func report(_ t: Totals) -> [String: Any] {
        func value(_ n: UInt64, _ reports: Int) -> Any {
            if reports > 0 { return n }
            return NSNull()
        }
        let i = t.input, o = t.output
        return ["rounds": t.rounds, "input_rounds": i.reported, "output_rounds": o.reported,
                "input_tokens": value(i.tokens, i.reported), "output_tokens": value(o.tokens, o.reported),
                "cache_rounds": i.detailReported, "cached_input_tokens": value(i.detailTokens, i.detailReported),
                "cache_base_tokens": value(i.detailBase, i.detailReported),
                "reasoning_rounds": o.detailReported, "reasoning_output_tokens": value(o.detailTokens, o.detailReported),
                "reasoning_base_tokens": value(o.detailBase, o.detailReported)]
    }

    // 只輸出狀態、數字和回報覆蓋率，不提供對話文字、工具參數或環境名稱。
    var fields: [String: Any] {
        return ["available": true, "replies": replies, "tool_calls": tools, "tracked_replies": trackedReplies,
                "tool_attempt": attempt?.fields as Any? ?? NSNull(),
                "tool_reviews": reviews.records.map(\.fields), "tool_reviews_saved": reviews.saved,
                "tool_reviews_pending": reviews.pendingCount,
                "tool_activity": ["running": runningTools, "total": toolTotal.fields,
                                  "batch": batch?.fields(running: runningTools) as Any? ?? NSNull(),
                                  "latest": latestTools?.fields as Any? ?? NSNull()] as [String: Any],
                "latest": latest.map(Self.report) as Any? ?? NSNull(), "total": Self.report(total)]
    }

    // Apple 主機沒有 Linux 桌面的對話位元組預算。只傳回已知的統計，不虛構上下文上限。
    func frames(for request: String) -> [(UInt8, String)] {
        var frames: [(UInt8, String)] = [(103, "1\t\(replies)\t\(tools)")]
        let fields = request.split(separator: "\t", maxSplits: 2, omittingEmptySubsequences: false)
        guard fields.count == 3, fields[0] == "v1", let serial = UInt32(fields[1]), serial != 0 else { return frames }
        func emit(_ value: Totals, prefix: String) {
            guard value.input.reported > 0 || value.output.reported > 0 else { return }
            let header = "\(serial)\t\(value.rounds)\t"
            frames.append((0x0b, prefix + "v1\t" + header + value.input.frame))
            if value.output.reported > 0 {
                frames.append((0x0b, prefix + "output-v1\t" + header + value.output.frame))
            }
        }
        if let latest { emit(latest, prefix: "") }
        emit(total, prefix: "total-")
        return frames
    }
}

struct TranscriptEntry: Identifiable, Codable, Equatable, Sendable {
    enum Kind: String, Codable, Sendable { case user, tool, assistant }

    var id = UUID()
    let kind: Kind
    let text: String
    var tool: String? = nil
    var run: ToolRun? = nil
    var usage: [ModelRound]? = nil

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

// 每筆只索引回覆在原對話的位置與篩選旗標。翻頁時才加總選定的回覆，
// 不複製對話、工具參數或結果，也不改變原有用量封包。
struct ConversationTurns {
    enum Filter: String, CaseIterable, Sendable {
        case all, tools, failed, reused, incomplete
    }

    struct Row: Identifiable, Sendable {
        let id: Int
        let usage: ConversationUsage.Totals?
        let tools: ToolTotals
        var toolCalls: Int { tools.executions + tools.reused + tools.untracked }
        var fields: [String: Any] {
            ["number": id, "usage": usage.map(ConversationUsage.report) as Any? ?? NSNull(),
             "tool_calls": toolCalls, "tool_activity": tools.fields]
        }
    }

    struct Page {
        let filter: Filter
        let replies: Int
        let items: [Row]
        let next: String?

        var fields: [String: Any] {
            ["available": true, "filter": filter.rawValue, "replies": replies,
             "items": items.map(\.fields), "next_cursor": next as Any? ?? NSNull()]
        }
    }

    struct Query {
        let filter: Filter?
        let cursor: String?
        let limit: Int

        init?(arguments: [String: Any]) {
            guard arguments.keys.allSatisfy({ ["filter", "cursor", "limit"].contains($0) }) else { return nil }
            if let value = arguments["filter"] {
                guard let raw = value as? String, let item = Filter(rawValue: raw) else { return nil }
                filter = item
            } else { filter = nil }
            if let value = arguments["cursor"] {
                guard let token = value as? String, (1...96).contains(token.utf8.count) else { return nil }
                cursor = token
            } else { cursor = nil }
            if let value = arguments["limit"] {
                guard let n = value as? NSNumber, CFGetTypeID(n) != CFBooleanGetTypeID(),
                      let count = Int(n.stringValue), (1...20).contains(count) else { return nil }
                limit = count
            } else { limit = 10 }
        }
    }

    private struct Marker {
        let end: Int
        let hasTools: Bool
        let failed: Bool
        let reused: Bool
        let incomplete: Bool

        func matches(_ filter: Filter) -> Bool {
            switch filter {
            case .all: true
            case .tools: hasTools
            case .failed: failed
            case .reused: reused
            case .incomplete: incomplete
            }
        }
    }

    private var markers: [Marker] = []
    private var entryCount = 0
    // 每次開啟對話產生新範圍，舊游標不會落入另一環境。序號由最早的回覆起算。
    private let scope = UUID().uuidString

    mutating func append(_ entries: [TranscriptEntry], updating usage: inout ConversationUsage) {
        usage.append(entries) { offset, tools, tokens in
            markers.append(Marker(end: entryCount + offset,
                hasTools: tools.executions + tools.reused + tools.untracked > 0,
                failed: tools.failed > 0, reused: tools.reused > 0,
                incomplete: tokens?.incomplete ?? true))
        }
        entryCount += entries.count
    }

    func page(in entries: [TranscriptEntry], filter requested: Filter?, cursor: String?, limit: Int) -> Page? {
        guard (1...20).contains(limit), entryCount == entries.count else { return nil }
        var filter = requested ?? .all
        var upper = markers.count
        if let cursor {
            let pieces = cursor.split(separator: ":", omittingEmptySubsequences: false)
            guard pieces.count == 3, pieces[0] == scope, let saved = Filter(rawValue: String(pieces[1])),
                  requested == nil || requested == saved, let end = Int(pieces[2]),
                  end > 0, end < markers.count, pieces[2] == String(end) else { return nil }
            filter = saved
            upper = end
        }
        var items = [Row]()
        var next: String?
        for index in (0..<upper).reversed() where markers[index].matches(filter) {
            if items.count == limit {
                next = "\(scope):\(filter.rawValue):\(index + 1)"
                break
            }
            let end = markers[index].end
            let start = index == 0 ? 0 : markers[index - 1].end + 1
            var tools = ToolTotals()
            for entry in entries[start..<end].reversed() {
                if entry.kind == .user { break }
                if entry.kind == .tool { tools.add(entry.run) }
            }
            let usage = entries[end].usage.flatMap(ConversationUsage.Totals.summarize)
            items.append(Row(id: index + 1, usage: usage, tools: tools))
        }
        return Page(filter: filter, replies: markers.count, items: items, next: next)
    }
}

@MainActor @Observable
final class Conversation {
    private(set) var usage = ConversationUsage()
    private var turns = ConversationTurns()

    func turnPage(filter: ConversationTurns.Filter?, cursor: String?, limit: Int) -> ConversationTurns.Page? {
        turns.page(in: entries, filter: filter, cursor: cursor, limit: limit)
    }

    private(set) var entries = [TranscriptEntry]()
    private(set) var sending = false
    private(set) var pendingPrompt: String?
    private(set) var pendingReply = ""
    private(set) var storageAvailable = false
    var showToolReview = false
    var error: String?

    private let directory: URL
    private let client = ResponsesClient()

    init(directory: URL) {
        self.directory = directory
        reload()
        usage.reviews.restore(from: reviewFile)
        if let latest = usage.reviews.records.first {
            showToolReview = latest.attempt.status == .interrupted && !latest.isReviewed
        }
    }

    private var file: URL { directory.appending(path: "conversation.json") }

    private var reviewFile: URL { directory.appending(path: "tool-reviews.json") }
    var reviewAttempt: ToolAttempt? { usage.attempt ?? usage.reviews.records.first?.attempt }

    func editReviews(_ edit: ToolReviewLog.Edit, matching snapshot: [ToolReviewLog.Record]) throws {
        guard !sending else { throw CocoaError(.fileWriteNoPermission) }
        try usage.reviews.apply(edit, matching: snapshot, at: reviewFile)
        if case .setReviewed(index: 0, value: true) = edit { showToolReview = false }
    }

    func clearReviews(matching snapshot: [ToolReviewLog.Record]) throws {
        guard !sending, snapshot == usage.reviews.records else { throw CocoaError(.fileWriteNoPermission) }
        try usage.reviews.clear(at: reviewFile)
        showToolReview = false
    }

    private func finishAttempt(_ status: ToolAttempt.Status) {
        guard var attempt = usage.attempt else { return }
        attempt.status = status
        usage.attempt = attempt
        showToolReview = status != .completed || attempt.unconfirmedWrites > 0
        if showToolReview || attempt.writes > 0 { usage.reviews.store(attempt, at: reviewFile) }
    }

    private func reload() {
        do {
            entries = try JSONDecoder().decode([TranscriptEntry].self, from: Data(contentsOf: file))
            turns.append(entries, updating: &usage)
            storageAvailable = true
        } catch let error as CocoaError where error.code == .fileReadNoSuchFile {
            storageAvailable = true
        } catch {
            storageAvailable = false
            self.error = "無法讀取對話紀錄。\(error.localizedDescription)"
        }
    }

    @discardableResult
    func send(_ draft: String, settings: ProviderSettings,
              onPreview: (@MainActor @Sendable (String) -> Void)? = nil,
              linuxTool: URL? = nil, guest: GuestAgentTools? = nil,
              onActivity: (@MainActor @Sendable (ToolActivity) -> Void)? = nil,
              onTool: (@MainActor @Sendable (String) -> Void)? = nil) async -> Bool {
        await send(draft) { prompt in
            try await client.answer(prompt: prompt, history: entries, settings: settings, onPreview: { [weak self] text in
                guard let self, !Task.isCancelled, pendingReply != text else { return }
                pendingReply = text
                onPreview?(text)
            }, linuxTool: linuxTool, guest: guest, onActivity: { [weak self] activity in
                self?.usage.runningTools = activity.names.count
                self?.usage.batch = activity.batch
                onActivity?(activity)
            }, onTool: onTool, observe: { [weak self] event in
                guard let self else { return }
                if usage.attempt == nil { usage.attempt = ToolAttempt() }
                usage.attempt?.record(event)
                // 只在修改的派送邊界保存，不因預覽文字、目錄查詢或唯讀工具而寫檔。
                switch event {
                case .sent(write: true), .replied(write: true, failed: _):
                    if let attempt = usage.attempt { usage.reviews.store(attempt, at: reviewFile) }
                default: break
                }
            })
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
            return [TranscriptEntry(kind: .user, text: prompt), reply]
        }
    }

    private func send(_ draft: String, answer: (String) async throws -> [TranscriptEntry]) async -> Bool {
        let prompt = draft.trimmingCharacters(in: .whitespacesAndNewlines)
        guard storageAvailable, !sending, !prompt.isEmpty else { return false }
        sending = true
        showToolReview = false
        usage.attempt = nil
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
            turns.append(turn, updating: &usage)
            entries = updated
            finishAttempt(.completed)
            return true
        } catch {
            finishAttempt(Task.isCancelled ? .cancelled : .failed)
            self.error = Task.isCancelled ? nil : error.localizedDescription
            return false
        }
    }
}
