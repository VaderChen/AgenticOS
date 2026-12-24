import AppKit
import SwiftUI

// 直接載入 App 使用的視圖與執行器，不擷取螢幕，也不更改使用者的偏好。
@main @MainActor struct LocalToolsSmoke {
    static func verifyToolSearch(_ model: LocalToolsModel, _ runner: LocalToolRunner, _ board: NSPasteboard) async throws {
        let selection = model.tool?.id
        let privateInput = "不要匯出到搜尋索引"
        let original = model.arguments
        model.arguments["text"] = privateInput
        defer { model.arguments = original }
        for label in ["表格資料品質", "Table Quality", "表データの品質", "표 데이터 품질"] {
            let ids = try await runner.search("app:" + label)
            precondition(ids == ["table_profile"])
        }
        let ids = try await runner.search("param:to=csv")
        precondition(Set(ids) == ["table_join", "table_query", "table_tools"])
        for query in ["app:office.*", "is:checkable", "name:table_*"] {
            let matches = try await runner.search(query)
            precondition(!matches.isEmpty && Set(matches).isSubset(of: Set(model.catalog.map(\.id))))
        }
        let unknown = try await runner.search("app:unknown.application")
        let all = try await runner.search("")
        precondition(unknown.isEmpty && Set(all) == Set(model.catalog.map(\.name)))
        let tools = model.catalog.filter { ids.contains($0.id) }
        precondition(LocalTool.copyIndex(tools, to: board))
        let raw = board.string(forType: .string)!
        precondition(!raw.contains(privateInput) && model.tool?.id == selection && model.arguments["text"] == privateInput)
        let object = try JSONSerialization.jsonObject(with: Data(raw.utf8)) as! [String:Any]
        let list = object["tools"] as! [[String:Any]]
        precondition(list.count == tools.count)
        for (item, tool) in zip(list, tools) {
            precondition(item["id"] as? String == "cli." + tool.id)
            precondition(item["name"] as? String == tool.id)
            let options = item["options"] as! [String:[String]]
            precondition(options["to"]?.contains("csv") == true && options["text"] == [])
        }
        precondition(!LocalTool.copyIndex([], to: board) && board.string(forType: .string) == raw)
        let obsolete = Task { await model.searchCatalog("app:office.*") }
        await Task.yield()
        obsolete.cancel()
        await model.searchCatalog("param:to=csv")
        await obsolete.value
        precondition(model.catalogResult?.matches == Set(ids))
        await model.searchCatalog(nil)
        precondition(model.catalogResult == nil)
        print("工具搜尋四語、範例、篩選及不含輸入內容的剪貼簿索引通過")
    }

    static func verifyTables(_ model: LocalToolsModel, _ board: NSPasteboard) async throws {
        model.useExample(.itinerary)
        precondition(model.form?.flowTable?.format == "csv", model.message ?? "無行程表")
        let original = try model.resolved()
        model.switchInput(toForm: false)
        model.switchInput(toForm: true)
        let restored = try model.resolved()
        precondition(original == restored)
        await model.evaluate()
        precondition(model.output?.report?.planned == true, model.message ?? "行程表預檢失敗")
        await model.runPlannedFlow()
        guard let report = model.output?.report else { throw LocalToolFailure(model.message ?? "行程表無輸出") }
        precondition(report.rows.count == 3 && report.header.contains("當地時間"))
        precondition(report.rows[1].contains("2026-03-29T02:30:00.000+01:00"))
        precondition(report.rows[2].contains("2026-04-03T00:30:00.000+09:00"))
        model.useExample(.prices)
        precondition(model.form?.flowTable?.format == "tsv")
        model.form?.edit("row_indices", value: "1")
        let values = "編號\t原價\t調整率\r\n001\t1200\t-10\r\n=2+3\t250\t8"
        board.clearContents()
        board.setString(values, forType: .string)
        model.pasteFlowTable(from: board)
        precondition(model.form?.flowTable?.text == values && model.form?.values["row_indices"] == "")
        await model.evaluate()
        await model.runPlannedFlow()
        precondition(model.output?.report?.rows == [["0","001","1080.00"],["1","=2+3","270.00"]])
        precondition(model.output?.report?.table(locale: Locale(identifier: "zh-Hant"))?.contains("'=2+3") == true)
        let previous = try model.resolved()
        board.clearContents()
        board.setString(String(repeating: "x", count: 65537), forType: .string)
        model.pasteFlowTable(from: board)
        let unchanged = try model.resolved()
        precondition(model.message != nil && previous == unchanged)
        model.form?.edit("inputs", value: #"{"商品表":"A","其他":"B"}"#)
        precondition(model.form?.flowTable == nil)
        model.form?.edit("inputs", value: #"{"商品表":"A","商品表":"B"}"#)
        precondition(model.form?.flowTable == nil)
        print("行程表跨日、夏令時間、試算表貼上、調價、公式防護與原始資料保留通過")
    }

    static func verifyTableProfile(_ model: LocalToolsModel, _ board: NSPasteboard) async throws {
        model.select(model.catalog.first { $0.id == "table_profile" })
        model.useExample()
        precondition(model.form?.rows.count == 3)
        await model.evaluate()
        guard let columns = model.output?.report else { throw LocalToolFailure(model.message ?? "未取得欄位摘要") }
        precondition(columns.rows.count == 3 && columns.rows.map { $0[7] } == ["3", "4", "6"])
        precondition(columns.summary.contains { $0.0 == "問題列" && $0.1 == "3" })
        precondition(model.copy(.policy, to: board))
        let policy = try JSONSerialization.jsonObject(with: board.data(forType: .string)!) as! [String: Any]
        precondition(policy["data"] == nil && (policy["rules"] as? [[String: Any]])?.count == 3)
        model.form?.edit("view", value: "issues")
        await model.evaluate()
        let details = model.output?.report?.rows ?? []
        precondition(details.count == 3 && details[0][4] == "2" && details[1][5] == "日期" && details[2][3] == "✓")
        model.form?.edit("view", value: "ranges")
        model.form?.edit("limit", value: "1")
        await model.evaluate()
        precondition(model.output?.report?.rows == [["3", "4", "2"]] && model.page?.next == 1)
        await model.movePage(to: model.page?.next)
        precondition(model.output?.report?.rows == [["6", "6", "1"]] && model.page?.previous == 0)
        await model.movePage(to: model.page?.previous)
        precondition(model.copy(.result, to: board))
        let copy = board.string(forType: .string) ?? ""
        precondition(!copy.contains("訂單") && !copy.contains("A01") && copy.contains("range_count"))
        model.form?.edit("view", value: "summary")
        await model.evaluate()
        precondition(model.page == nil && model.output?.report?.rows.isEmpty == true)
        precondition(model.output?.report?.summary.contains { $0.0 == "違規格" && $0.1 == "3" } == true)
        precondition(model.copy(.result, to: board))
        let summary = try JSONSerialization.jsonObject(with: board.data(forType: .string)!) as! [String: Any]
        precondition(Set(summary.keys) == ["view", "summary", "valid", "issue_count"])
        model.form?.rows = []
        model.form?.edit("view", value: "columns")
        model.form?.edit("data", value: "=1+2,名稱\n一,原文")
        await model.evaluate()
        precondition(model.output?.report?.summary.first?.1 == String(localized: "未檢查"))
        let output = model.output?.report?.table(locale: Locale(identifier: "zh-Hant")) ?? ""
        precondition(output.contains("'=1+2") && !output.contains("原文"))
        let saved = board.string(forType: .string)
        let rulesOnly = String(decoding: try JSONSerialization.data(withJSONObject: policy), as: UTF8.self)
        func paste(_ text: String) async {
            board.clearContents()
            board.setString(text, forType: .string)
            await model.pasteProfileRules(from: board)
        }
        let original = try model.resolved()
        await paste(#"{"data":"不能取代","rules":[{"column":1,"unique":true}]}"#)
        let refused = try model.resolved()
        precondition(original == refused && model.message != nil)
        await paste(rulesOnly)
        let incompatible = try model.resolved()
        precondition(original == incompatible && model.message != nil)
        let fresh = "新編號,日期,數量\nK,2026-01-01,10\nK,2026-01-02,9"
        model.form?.edit("data", value: fresh)
        await paste(rulesOnly)
        precondition(model.form?.values["data"] == fresh && model.message == nil)
        precondition(model.form?.rows.count == 3 && model.output?.report?.rows[0][7] == "2")
        model.form?.edit("limit", value: "1")
        await model.evaluate()
        await model.movePage(to: model.page?.next)
        precondition(model.copy(.policy, to: board))
        let reset = try JSONSerialization.jsonObject(with: board.data(forType: .string)!) as! [String: Any]
        precondition(reset["offset"] as? Int == 0 && reset["data"] == nil)
        model.select(model.catalog.first { $0.id == "table_profile" })
        await paste(rulesOnly)
        precondition(model.message == nil && model.form?.rows.count == 3 && model.form?.values["data"] == nil)
        await model.preview()
        precondition(model.message == nil && model.output == nil)
        board.clearContents()
        if let saved { board.setString(saved, forType: .string) }
        print("表格品質摘要、問題明細、列範圍翻頁、規則剪貼簿往返、防止錯誤覆寫及公式防護通過")
    }

    static func verifyFolders(_ runner: LocalToolRunner, _ root: URL, _ board: NSPasteboard) async throws -> LocalFolderModel {
        let model = LocalFolderModel(runner: runner)
        let left = root.appendingPathComponent("設計專案")
        let right = root.appendingPathComponent("交付備份")
        let fm = FileManager.default
        for folder in [left, right] {
            try fm.createDirectory(at: folder.appendingPathComponent("會議紀錄"), withIntermediateDirectories: true)
            try Data([0, 255]).write(to: folder.appendingPathComponent("共同資料"))
            try fm.createSymbolicLink(at: folder.appendingPathComponent("返回"), withDestinationURL: root)
        }
        model.left = left
        model.right = right
        model.start()
        await model.task?.value
        precondition(model.result?.equal == true, model.message ?? "未能比對資料夾")
        for (index, folder) in [left, right].enumerated() {
            for path in ["三月預算.xlsx", "產品提案.key", "會議紀錄/四月例會.md"] {
                try Data([1, 2, UInt8(index)]).write(to: folder.appendingPathComponent(path))
            }
            try fm.createSymbolicLink(at: folder.appendingPathComponent("最新提案"),
                                      withDestinationURL: folder.appendingPathComponent("產品提案.key"))
        }
        for name in ["品牌規範.pdf", "年度時程.csv", "識別設計.sketch"] {
            try Data([3]).write(to: left.appendingPathComponent(name))
        }
        try Data().write(to: right.appendingPathComponent("封存清單.txt"))
        try Data().write(to: left.appendingPathComponent("素材庫"))
        try fm.createDirectory(at: right.appendingPathComponent("素材庫"), withIntermediateDirectories: false)
        model.start()
        model.task?.cancel()
        await model.task?.value
        precondition(model.result?.equal == true && model.task == nil)
        model.swap()
        precondition(model.result == nil && model.left == right && model.right == left)
        model.swap()
        model.start()
        await model.task?.value
        guard let report = model.result else { throw LocalToolFailure(model.message ?? "無法比較") }
        precondition(report.differences == 9 && report.unchecked == 0 && report.equal == false)
        precondition(model.visible.count == 8 && model.canGoForward)
        model.turn(forward: true)
        precondition(model.visible.count == 1 && model.canGoBack && model.task == nil)
        model.turn(forward: false)
        model.select(.content)
        precondition(model.visible.count == 3 && !model.canGoForward && model.task == nil)
        model.select(nil)
        precondition(report.rows.first(where: { $0.kind == .type })?.entry.location(in: right, regularOnly: false) != nil)
        precondition(LocalScannedPath(path: "返回/交付備份", pathHex: nil).location(in: left, regularOnly: false) == nil)
        model.copy(to: board, kind: .summary)
        let text = board.string(forType: .string)!
        let copy = try JSONDecoder().decode(LocalFolderReport.self, from: Data(text.utf8))
        precondition(copy.rows.isEmpty && !text.contains("提案") && copy.counts == report.counts)
        model.copy(to: board, kind: .json)
        precondition(board.string(forType: .string)!.contains("產品提案.key"))
        model.select(nil)
        model.start()
        await model.task?.value
        print("資料夾比較、符號連結、取消、交換、篩選、翻頁與不含檔名摘要通過")
        return model
    }

    static func verifyDisk(_ runner: LocalToolRunner, _ folder: URL, _ board: NSPasteboard) async throws -> LocalDiskModel {
        let disk = LocalDiskModel(runner: runner)
        disk.open(folder)
        await disk.task?.value
        guard let summary = disk.report else { throw LocalToolFailure(disk.message ?? "未取得磁碟用量") }
        precondition(summary.summary.files == 5 && summary.summary.logical_bytes == 5_373_952)
        precondition(summary.skipped_hard_links == 1 && summary.skipped_links_or_special == 1)
        precondition(summary.items.map(\.allocated_bytes).reduce(0, +) == summary.summary.allocated_bytes)
        precondition(summary.items.filter(\.countedElsewhere).count == 1)
        disk.openItem(summary.items.first { $0.folder && $0.name == "封存" }!)
        await disk.task?.value
        precondition(disk.report?.scope == "封存" && disk.report?.summary.files == 2)
        disk.scan(scope: "回到根目錄")
        await disk.task?.value
        precondition(disk.message != nil && disk.report?.scope == "封存")
        disk.scan(scope: disk.report!.parent, sort: "difference")
        await disk.task?.value
        precondition(disk.report?.scope == "" && disk.report?.sort == "difference" && disk.message == nil)
        disk.copy(to: board)
        let saved = try JSONDecoder().decode(LocalDiskReport.self, from: board.data(forType: .string)!)
        precondition(saved.summary.files == 5 && board.string(forType: .string)?.contains(folder.path) == false)
        disk.scan(sort: "logical")
        disk.task?.cancel()
        await disk.task?.value
        precondition(disk.task == nil && disk.message == nil && disk.report?.sort == "difference")

        let old = folder.appendingPathComponent("封存/上季簡報.pdf")
        try FileManager.default.setAttributes([.modificationDate: Date(timeIntervalSince1970: 1_620_000_000)],
                                               ofItemAtPath: old.path)
        disk.filter = LocalDiskFilter(size: " >=1MiB ", allocated: ">0", modified: "<last90d")
        precondition(disk.changed && !disk.copied)
        disk.scan()
        await disk.task?.value
        guard let matched = disk.report else { throw LocalToolFailure("未取得篩選結果") }
        precondition(!disk.changed && matched.filters?.modified_through != nil && matched.filters?.modified_from == nil)
        precondition(matched.summary.files == 1 && matched.excluded?.files == 4 && matched.count == 1)
        precondition(matched.summary.logical_bytes + matched.excluded!.logical_bytes == summary.summary.logical_bytes)
        precondition(matched.items.first?.name == "封存")
        disk.openItem(matched.items[0])
        await disk.task?.value
        precondition(disk.report?.items.first?.name == "上季簡報.pdf" && disk.report?.excluded?.files == 1)
        disk.copy(to: board)
        let filtered = try JSONDecoder().decode(LocalDiskReport.self, from: board.data(forType: .string)!)
        precondition(filtered.filters?.size == ">=1MiB" && filtered.filters?.allocated == ">0")
        disk.filter.modified = "2026-02-29"
        disk.scan()
        await disk.task?.value
        precondition(disk.changed && disk.message != nil && disk.report?.summary.files == 1 && !disk.copied)
        disk.resetFilters()
        await disk.task?.value
        precondition(!disk.changed && disk.report?.filters == nil && disk.report?.summary.files == 2)
        disk.filter.size = ">=1GiB"
        disk.scan()
        await disk.task?.value
        precondition(disk.report?.items.isEmpty == true && disk.report?.excluded?.files == 2)

        let samples = folder.appendingPathComponent("批次匯出")
        try FileManager.default.createDirectory(at: samples, withIntermediateDirectories: false)
        for i in 0..<35 { try Data([UInt8(i)]).write(to: samples.appendingPathComponent("第\(i)筆.csv")) }
        disk.filter = LocalDiskFilter(size: "1", modified: "last7d")
        disk.scan(scope: "批次匯出")
        await disk.task?.value
        guard let next = disk.report?.next_offset else { throw LocalToolFailure("未取得磁碟分析續頁") }
        disk.scan(offset: next)
        await disk.task?.value
        precondition(disk.report?.items.count == 3 && disk.report?.next_offset == nil && disk.report?.filters?.size == "1")
        disk.filter = LocalDiskFilter()
        let path = folder.appendingPathComponent("測試磁碟.img")
        try Data().write(to: path)
        let file = try FileHandle(forWritingTo: path)
        try file.truncate(atOffset: 24 * 1024 * 1024)
        try file.close()
        disk.scan(scope: "", sort: "allocated")
        await disk.task?.value
        precondition(disk.report?.summary.files == 41 && disk.report?.summary.logical_bytes == 30_539_811)
        precondition(disk.report?.summary.sharing == nil)
        disk.scan(sort: "private")
        await disk.task?.value
        guard let report = disk.report, let parts = report.summary.sharing else {
            throw LocalToolFailure("沒有獨占區塊明細")
        }
        precondition(parts.private_bytes + parts.shared_bytes + parts.unclassified_bytes == report.summary.allocated_bytes)
        precondition(report.items.map { $0.score("private") } == report.items.map { $0.score("private") }.sorted(by: >))
        disk.scan(sort: "allocated")
        await disk.task?.value
        print("磁碟分析的目錄、大小、配置、修改日、硬連結、錯誤、取消、分頁與剪貼簿通過")
        return disk
    }

    static func verifyDuplicateSpace(_ model: LocalDuplicateModel, _ root: URL, _ board: NSPasteboard) async throws {
        let folder = root.appendingPathComponent("下載項目")
        let archive = folder.appendingPathComponent("封存")
        try FileManager.default.createDirectory(at: archive, withIntermediateDirectories: true)
        let independent = folder.appendingPathComponent("專案簡報.pdf")
        let copied = archive.appendingPathComponent("專案簡報.pdf")
        let other = folder.appendingPathComponent("專案簡報（備份）.pdf")
        let clone = folder.appendingPathComponent("安裝套件.zip")
        let second = archive.appendingPathComponent("安裝套件.zip")
        let small = folder.appendingPathComponent("報表.xlsx")
        let linked = archive.appendingPathComponent("報表.xlsx")
        let alias = root.appendingPathComponent("外部硬連結")
        let unit = 1024 * 1024
        try Data(repeating: 1, count: 2 * unit).write(to: independent)
        try Data(repeating: 1, count: 2 * unit).write(to: other)
        try Data(repeating: 2, count: 5 * unit).write(to: clone)
        try Data(repeating: 3, count: unit).write(to: small)
        try Data(repeating: 3, count: unit).write(to: linked)
        try FileManager.default.linkItem(at: linked, to: alias)
        guard clonefile(independent.path, copied.path, 0) == 0,
              clonefile(clone.path, second.path, 0) == 0 else {
            throw LocalToolFailure("測試目錄需要支援 APFS 複製")
        }
        model.folder = folder
        model.start()
        await model.task?.value
        precondition(model.result?.groups.first?.file_bytes == 5 * unit && model.result?.space == nil)
        model.byPrivate = true
        precondition(model.result == nil && model.copied == nil)
        model.start()
        await model.task?.value
        guard let report = model.result, let space = report.space else {
            throw LocalToolFailure(model.message ?? "未取得重複檔案獨占空間")
        }
        precondition(report.groups_found == 3 && report.duplicate_logical_bytes == 10 * unit)
        precondition(report.groups.map(\.file_bytes) == [2 * unit, unit, 5 * unit])
        precondition(space.unclassified_files == 0 && space.linked_files == 1 && space.linked_private_bytes == UInt64(unit))
        precondition(space.extra_private_bytes == UInt64(3 * unit) && space.shared_bytes == UInt64(14 * unit))
        precondition(report.groups[0].files.compactMap { $0.space?.private_bytes }.sorted() == [0, 0, UInt64(2 * unit)])
        precondition(report.groups[1].files.compactMap { $0.space?.links }.sorted() == [1, 2])
        precondition(report.groups[2].space?.extra_private_bytes == 0)
        model.copy(to: board)
        let page = try JSONDecoder().decode(LocalDuplicateReport.self, from: board.data(forType: .string)!)
        precondition(page.space == space && page.groups[2].files.first?.space?.private_bytes == 0)
        model.copy(to: board, kind: .summary)
        let summary = try JSONDecoder().decode(LocalDuplicateReport.self, from: board.data(forType: .string)!)
        precondition(summary.groups.isEmpty && summary.space == space && board.string(forType: .string)?.contains("簡報") == false)
        model.start()
        await model.task?.value
        precondition(model.result?.space == space)
        print("重複檔案獨占排序、共享區塊、跨目錄硬連結、重掃與不含路徑的摘要通過")
    }

    static func verifyShared(_ disk: LocalDiskModel, _ folder: URL, _ board: NSPasteboard) async throws {
        let first = folder.appendingPathComponent("簡報.pdf")
        let copy = folder.appendingPathComponent("封存/簡報副本.pdf")
        guard clonefile(first.path, copy.path, 0) == 0 else { throw LocalToolFailure("測試目錄需要支援 APFS 複製") }
        let file = try FileHandle(forWritingTo: copy)
        try file.write(contentsOf: Data([0x02]))
        try file.close()
        disk.filter = LocalDiskFilter(size: ">=256KiB")
        disk.scan(sort: "shared")
        await disk.task?.value
        guard let report = disk.report, let shared = report.summary.sharing else {
            throw LocalToolFailure(disk.message ?? "未取得共享區塊用量")
        }
        precondition(report.summary.files == 7 && report.excluded?.files == 35 && shared.unclassified_files == 0)
        let image = report.items.first { $0.name == "測試磁碟.img" }!
        precondition(image.logical_bytes == 24 * 1024 * 1024 && image.allocated_bytes == 0 && image.sharing?.shared_bytes == 0)
        precondition(shared.shared_bytes > 0 && shared.private_bytes + shared.shared_bytes == report.summary.allocated_bytes)
        precondition(report.skipped_hard_links == 1 && report.items.map { $0.score("shared") }.reduce(0, +) == shared.shared_bytes)
        let archive = report.items.first { $0.name == "封存" }!
        disk.openItem(archive)
        await disk.task?.value
        guard let child = disk.report?.items.first, let split = child.sharing else { throw LocalToolFailure("未取得子資料夾用量") }
        precondition(child.name == "簡報副本.pdf" && split.private_bytes > 0 && split.shared_bytes > 0)
        precondition(disk.report?.sort == "shared" && disk.report?.filters?.size == ">=256KiB")
        disk.copy(to: board)
        let saved = try JSONDecoder().decode(LocalDiskReport.self, from: board.data(forType: .string)!)
        precondition(saved.summary.sharing?.shared_bytes == archive.score("shared") && saved.excluded?.sharing == nil)
        disk.scan(scope: "")
        await disk.task?.value
        precondition(disk.report?.summary.sharing?.shared_bytes == shared.shared_bytes)
        print("獨占與共享排序、改寫隔離、硬連結、子目錄、篩選與剪貼簿通過")
    }

    static func main() async throws {
        _ = NSApplication.shared
        NSApp.setActivationPolicy(.prohibited)
        let args = CommandLine.arguments
        let runner = LocalToolRunner(executable: URL(fileURLWithPath: args[1]))
        let model = LocalToolsModel(runner: runner)
        await model.load()
        precondition(model.message == nil && model.tool?.id == "table_tools", model.message ?? "載入失敗")
        let board = NSPasteboard.withUniqueName()
        defer { board.releaseGlobally() }
        try await verifyToolSearch(model, runner, board)
        var requests: [[String: Any]] = []
        var count = 0
        for tool in model.catalog {
            guard let example = tool.example else { continue }
            precondition(Set(example.keys) == Set(tool.inputSchema.required), tool.name)
            model.select(tool)
            model.useExample()
            if tool.spec != nil {
                precondition(model.form != nil, tool.name)
                let original = try model.resolved()
                model.switchInput(toForm: false)
                precondition(model.form == nil && model.message == nil)
                model.switchInput(toForm: true)
                let restored = try model.resolved()
                precondition(model.form != nil && original == restored, tool.name)
            }
            let expected = try model.resolved()
            await model.evaluate()
            guard let output = model.output else {
                throw LocalToolFailure(tool.name + " " + (model.message ?? "沒有結果"))
            }
            if tool.id == "trace_report" {
                precondition(output.report?.rows.count == 2 && output.report?.rows[0][0] == "Frame")
                precondition(Double(output.report?.rows[0][8] ?? "") == 7000 && Double(output.report?.rows[1][8] ?? "") == 13000)
            }
            if tool.id == "table_stack" {
                precondition(output.report?.header == ["來源","料號","數量","倉位"])
                precondition(output.report?.rows.count == 3 && output.report?.pageSize == 20)
                precondition(output.report?.rows[0].prefix(3) == ["台北","01","2"])
                precondition(output.report?.rows[2] == ["台中","03","3","A1"])
            }
            if tool.id == "env_compare" {
                precondition(output.report?.header == ["變數","狀態","基準行號","目標行號"])
                precondition(output.report?.rows.count == 5)
                precondition(output.report?.rows[0] == ["CACHE","值不同 · 目標空值","4","4"])
                precondition(output.report?.rows[2] == ["PORT","相同 · 重複定義","2","2 · 3"])
                precondition(output.report?.rows[3] == ["REGION","缺少","3","—"])
            }
            if tool.id == "coverage_report" {
                precondition(output.report?.rows.count == 2)
                precondition(output.report?.rows.first?.first == "cart.ts")
                precondition(output.report?.rows.first?.suffix(2) == ["1","0"])
                model.form?.edit("view", value: "lines")
                await model.evaluate()
                precondition(model.output?.report?.rows.first == ["cart.ts", "7", "1", "0", "失去覆蓋"])
                model.useExample()
                await model.evaluate()
            }
            if tool.id == "test_stability" {
                precondition(output.report?.rows.count == 2)
                precondition(output.report?.rows.first?.first == "cart")
                precondition(output.report?.rows.last?.first == "refund" && output.report?.rows.last?[6] == "2")
                precondition(output.report?.rows.first?[4] == "通過 → 錯誤 → 通過")
                precondition(output.report?.rows.first?.suffix(5) == ["2","0","1","3","33.33%"])
            }
            if tool.id == "junit_report" {
                precondition(output.report?.rows.count == 2)
                precondition(output.report?.rows[0].prefix(2) == ["checkout", "Store"])
                precondition(output.report?.rows[0][5] == "新失敗" && output.report?.rows[1][5] == "變慢")
            }
            if tool.id == "schema_migration" {
                precondition(output.report?.header == ["行號","狀態","原路徑","原規則","新路徑","新規則"])
                precondition(output.report?.rows.count == 6 && output.report?.rows[1][1] == "新拒絕")
                precondition(output.report?.rows[1][4] == "/qty" && output.report?.rows[1][5] == "minimum")
            }
            if tool.id == "expense_claim" {
                precondition(output.report?.header == ["日期","用途","金額","付款人","憑證編號","狀態"])
                precondition(output.report?.rows.count == 3 && output.report?.pageSize == 20)
                precondition(output.report?.rows.first == ["2028-02-29","高鐵車票","650.00","個人代墊","A-001","可核銷"])
                precondition(output.report?.rows[2].last == "待補憑證")
            }
            if tool.id == "sales_quote" {
                precondition(output.report?.header == ["品項","數量","單價","減價 %","折扣金額","折後金額"])
                precondition(output.report?.rows.count == 3 && output.report?.pageSize == 20)
                precondition(output.report?.rows.first == ["排版設計","2.500","800.00","10.00","200.00","1800.00"])
            }
            if tool.id == "team_plan" {
                precondition(output.report?.header == ["組別","原行號","姓名","類別"])
                precondition(output.report?.rows.count == 6 && output.report?.pageSize == 20)
                precondition(output.report?.rows.first == ["1","1","小林","設計"])
            }
            if tool.id == "decision_matrix" {
                precondition(output.report?.header == ["名次","方案","總分","未達標指標","各指標加權得分"])
                precondition(output.report?.rows.count == 3)
                precondition(output.report?.rows.first == ["1","海灣","72.2500","","含稅價 20.2500 · 交期（天） 22.0000 · 保固（月） 30.0000"])
                precondition(output.report?.rows.last?[3] == "交期（天）")
            }
            if tool.id == "shift_plan" {
                precondition(output.report?.header == ["開始","結束","人數","缺額","當班行號","重疊行號"])
                precondition(output.report?.rows.count == 5 && output.report?.pageSize == 20)
                precondition(output.report?.rows[2] == ["2028-03-01T01:00","2028-03-01T02:00","1","1","1 · 3","1 · 3"])
            }
            if tool.id == "purchase_plan" {
                precondition(output.report?.header == ["供應商","品號","缺口","箱數","採購件數","到貨可用","單價","金額"])
                precondition(output.report?.rows.count == 3)
                precondition(output.report?.rows.first == ["信和文具","A4-80","16","4","24","28","1.25","30.00"])
            }
            if tool.id == "subscription_calendar" {
                precondition(output.report?.header == ["扣款日","服務名稱","金額"])
                precondition(output.report?.monthlyTotals.count == 12 && output.report?.monthlyTotals[2] == "559.00")
                precondition(output.report?.rows[3][0] == "2028-02-29")
            }
            if tool.id == "weighted_average" { precondition(output.json.contains("81.60")) }
            if tool.id == "table_query" { precondition(output.text?.contains("1950") == true) }
            if tool.id == "desktop.calculate_flow" { precondition(output.json.contains(#""ok" : true"#)) }
            precondition(model.copy(.request, to: board))
            let request = try JSONSerialization.jsonObject(with: board.data(forType: .string)!) as! [String: Any]
            let params = request["params"] as! [String: Any]
            precondition(params["name"] as? String == tool.id)
            precondition(params["arguments"] as? [String: String] == (tool.id == "env_compare" ? example : expected))
            if tool.spec != nil || tool.schedule != nil || tool.change != nil {
                let direct = try await runner.evaluate(tool.id, arguments: example)
                precondition(direct.json == output.json && (output.report != nil || tool.change != nil), tool.id)
                requests.append(["request": request, "result": try JSONSerialization.jsonObject(with: Data(output.json.utf8))])
            }
            precondition(model.copy(.result, to: board))
            precondition(board.string(forType: .string) == (output.text ?? output.json))
            if tool.id == "table_tools" { precondition(output.preview?.count == 4) }
            model.arguments = tool.defaults
            precondition(model.output == nil)
            count += 1
        }
        print("已驗證 \(model.catalog.count) 項工具及 \(count) 組輸入範例")
        model.select(model.catalog.first { $0.id == "table_query" })
        model.arguments["query"] = #"{"header":true,"limit":3}"#
        let previousQuery = model.arguments["query"]
        model.pivot.enabled = true
        model.useExample()
        await model.evaluate()
        precondition(model.pivotHeaders == ["門市", "月份", "營收"])
        precondition(model.output?.preview?.last == ["total","7800","13700","21500"], model.message ?? "樞紐合計")
        precondition(model.copy(.request, to: board))
        let pivotRequest = try JSONSerialization.jsonObject(with: board.data(forType: .string)!) as! [String: Any]
        requests.append(["request": pivotRequest, "result": try JSONSerialization.jsonObject(with: Data(model.output!.json.utf8))])
        model.pivot.metric = "avg"
        model.pivot.format = "json"
        await model.preview()
        precondition(model.output?.preview?.last == ["total","2600","4566.666667","3583.333333"])
        model.pivot.category = 1
        await model.evaluate()
        precondition(model.output == nil && model.message != nil)
        model.pivot.row = 2
        model.pivot.metric = "count"
        model.arguments["text"] = "\"分,店\",月\n甲,一\n甲,一\n乙,二"
        precondition(model.pivotHeaders.isEmpty)
        await model.evaluate()
        precondition(model.pivotHeaders == ["分,店", "月"])
        precondition(model.output?.preview?.last == ["total","2","1","3"])
        model.pivot.columnTotals = false
        model.pivot.rowTotals = false
        await model.evaluate()
        precondition(model.output?.preview == [["月","甲","乙"],["一","2",""],["二","","1"]])
        model.pivot.enabled = false
        let manual = try model.resolved()
        precondition(manual["query"] == previousQuery)
        model.select(model.tool)
        precondition(!model.pivot.enabled && model.pivotHeaders.isEmpty)
        print("樞紐分析欄名、兩向總計、平均、筆數、欄位衝突、切換與重設通過")
        try await verifyTableProfile(model, board)
        model.select(model.catalog.first { $0.id == "table_stack" })
        model.useExample()
        model.form?.edit("limit", value: "30")
        let longValue = String(repeating: "a", count: 1100)
        model.form?.rows[0].values["text"] = "編號,內容\n" + (1...30).map { "\($0),短" }.joined(separator: "\n")
        model.form?.rows[1].values["text"] = "編號,內容\n" + (31...70).map { "\($0),\(longValue)" }.joined(separator: "\n")
        await model.evaluate()
        precondition(model.output?.report?.rows.count == 30 && model.page?.next == 30)
        await model.movePage(to: model.page?.next)
        let middle = model.output?.report?.rows ?? []
        precondition(middle.count > 24 && middle.count < 30 && middle.first?.last == longValue)
        await model.movePage(to: model.page?.next)
        precondition(model.page?.previous == 30 && model.page?.next == nil)
        precondition(model.output?.report?.rows.last?[1] == "70")
        await model.movePage(to: model.page?.previous)
        precondition(model.output?.report?.rows == middle && model.page?.previous == 0)
        model.form?.edit("limit", value: "100")
        await model.evaluate()
        precondition(model.page?.previous == nil && model.output?.report?.rows.first?[1] == "1")
        model.select(model.catalog.first { $0.id == "env_compare" })
        model.useExample()
        model.form?.edit("target", value: "LOCAL=private-value-for-smoke")
        await model.evaluate()
        for item in [LocalToolsModel.CopyItem.request, .json, .result] {
            precondition(model.copy(item, to: board))
            precondition(board.string(forType: .string)?.contains("private-value-for-smoke") == false)
        }
        for id in ["trace_report","table_stack","coverage_report","junit_report","test_stability","env_compare","expense_claim","sales_quote","team_plan","decision_matrix","shift_plan","purchase_plan","schema_migration","subscription_calendar","meeting_windows","storage_report","xml_inspect","compare_lists","log_query","budget_report","cashflow_report","aging_report","reconcile_report"] {
            model.select(model.catalog.first { $0.id == id })
            model.useExample()
            model.form?.values["limit"] = "1"
            if id == "log_query" { model.form?.values["text"] = "ERROR time A\nERROR time B" }
            await model.evaluate()
            precondition(model.page?.next == 1 && model.page?.previous == nil, id)
            await model.movePage(to: model.page?.next)
            precondition(model.page?.previous == 0 && model.form?.values["offset"] == "1", id)
            await model.movePage(to: model.page?.previous)
            precondition(model.form?.values["offset"] == "0" && model.output != nil, id)
        }
        model.select(model.catalog.first { $0.id == "log_query" })
        model.useExample()
        model.form?.edit("hours.unix_unit", value: "ns")
        model.form?.edit("hours.time_zone", value: "UTC")
        model.form?.edit("text", value: "[86399999999999] WARN last\n[86400000000000] INFO next")
        model.form?.values["offset"] = "1"
        await model.filterLogHour(23)
        precondition(model.form?.values["hours.until"] == "24:00" && model.form?.values["offset"] == "0")
        precondition(model.output?.report?.logHours.count == 24)
        precondition(model.output?.report?.logHours[0].count == 1 && model.output?.report?.logHours[23].count == 1)
        precondition(model.output?.report?.rows.count == 1)
        await model.filterLogHour(nil)
        precondition(model.output?.report?.rows.count == 2)
        print("原生 Unix 奈秒日誌、時段圖、跨日、清除與分頁重設通過")
        model.select(model.catalog.first { $0.id == "table_mask" })
        model.useExample()
        await model.evaluate()
        precondition(model.output?.preview?.count == 4 && model.output?.text?.contains("小安") == false)
        precondition(model.copy(.policy, to: board))
        let policy = board.string(forType: .string)!
        precondition(policy.contains("alias") && !policy.contains("小安") && !policy.contains("data"))
        model.form?.edit("data", value: "姓名,分數\n甲,20\n乙,18")
        precondition(model.form?.rows.isEmpty == true && model.output == nil)
        await model.inspectColumns()
        precondition(model.form?.rows.map { $0.values["name"] } == ["姓名","分數"])
        precondition(model.form?.rows.allSatisfy { $0.values["action"] == "mask" } == true)
        model.form?.rows[0].values["action"] = "alias"
        model.form?.rows[1].values["action"] = "keep"
        await model.evaluate()
        precondition(model.output?.text == "姓名,分數\nID1-001,20\nID1-002,18")
        print("讀取欄名、切換資料、規則與遮蔽結果通過")
        model.select(model.catalog.first { $0.id == "xml_inspect" })
        model.useExample()
        for format in ["text","xml","json"] {
            model.form?.values["format"] = format
            model.form?.values["path"] = "/orders[1]/item[2]"
            let args = try model.resolved()
            let payload = try JSONSerialization.jsonObject(with: Data(args["request"]!.utf8)) as! [String: Any]
            precondition(Set(payload.keys) == ["xml","format","path"])
            await model.evaluate()
            precondition(model.output?.json.contains("滑鼠") == true)
            if format == "text" { precondition(model.output?.text == "滑鼠") }
            if format == "xml" { precondition(model.output?.text == #"<item id="B">滑鼠</item>"#) }
        }
        model.form?.values["format"] = "list"
        await model.evaluate()
        precondition(model.output?.report?.rows.count == 2)
        model.form?.values["xml"] = "<root>" + String(repeating: "<v/>", count: 1800) + "</root>"
        model.form?.values["path"] = ""
        model.form?.values["format"] = "json"
        await model.evaluate()
        precondition(model.copy(.json, to: board))
        let large = try JSONSerialization.jsonObject(with: board.data(forType: .string)!) as! [String: Any]
        let node = large["node"] as! [String: Any]
        precondition((node["children"] as? [Any])?.count == 1800)
        model.form?.values["xml"] = "<!DOCTYPE x><x/>"
        await model.evaluate()
        precondition(model.message != nil && model.output == nil)
        model.select(model.catalog.first { $0.id == "batch_plan" })
        model.useExample()
        await model.evaluate()
        precondition(model.output?.report?.rows.count == 2)
        model.form?.values["strategy"] = "compact"
        model.form?.values["capacity"] = "25"
        await model.evaluate()
        precondition(model.output?.report?.oversized == ["預算討論 (30)"])
        let streamExample = """
        data: {"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"function":{"name":"search"}},{"index":1,"function":{"name":"read"}}]}}]}

        data: {"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"function":{"arguments":"private-stream"}}]},"finish_reason":"tool_calls"}]}

        data: [DONE]
        """
        model.select(model.catalog.first { $0.id == "meal_plan" })
        model.useExample()
        await model.evaluate()
        precondition(model.output?.report?.rows.count == 3, model.message ?? "無多餐備料結果")
        precondition(model.output?.report?.rows.first == ["白米","g","550","100","450","1","48.00","50","午餐、晚餐"])
        precondition(model.output?.report?.shoppingBatches == ["白米\t1\t500 g\t48.00\t需採買 450 g\n雞蛋\t1\t6 顆\t60.00\t需採買 2 顆"])
        precondition(model.copy(.request, to: board) && board.string(forType: .string)?.contains("meal_plan") == true)
        print("多餐備料的份數、共用庫存、包裝進位、清單和 MCP 複製通過")
        model.select(model.catalog.first { $0.id == "tool_profile" })
        model.useExample()
        model.form?.edit("stream", value: streamExample)
        model.form?.edit("rank_by", value: "calls")
        precondition(model.form?.activeGrid == nil)
        await model.evaluate()
        precondition(model.output?.report?.rows.count == 2, model.message ?? "無串流報表")
        precondition(model.output?.report?.rows.first == ["function / read","1","0","0","0","1","—","—","0"])
        precondition(model.output?.report?.summary.first?.1 == "LocalAI SSE")
        precondition(model.copy(.result, to: board))
        precondition(board.string(forType: .string)?.contains("private-stream") == false)
        model.form?.edit("stream", value: "")
        precondition(model.form?.activeGrid != nil && model.form?.rows.count == 2)
        await model.evaluate()
        precondition(model.output?.report?.rows.first?.first == "cli / calculate")
        model.form?.edit("baseline", value: #"[{"namespace":"cli","name":"calculate","status":"returned","duration_ms":7}]"#)
        model.form?.edit("rank_by", value: "p95")
        await model.evaluate()
        precondition(model.output?.report?.rows.first == ["cli / calculate","兩組皆有","7","12","+5","1","2"])
        let bulk = (0..<15).map { #"{"name":"job\#($0)","status":"failed"}"# }.joined(separator: ",")
        model.form?.edit("baseline", value: "[" + bulk + "]")
        await model.evaluate()
        precondition(model.page?.next == 12 && model.output?.report?.rows.count == 12)
        await model.movePage(to: 12)
        precondition(model.output?.report?.rows.count == 4 && model.page?.previous == 0)
        let pageRequest = try model.form!.request()
        let pageDraft = try LocalRequestDraft(LocalRequestSpec.all["tool_profile"]!, request: pageRequest)
        precondition(pageDraft.values["offset"] == "12")
        model.form?.edit("baseline", value: "")
        await model.evaluate()
        precondition(model.output?.report?.rows.count == 1 && model.page == nil)
        print("原生工具效能表單的串流合併、差異排行、翻頁、結果複製與明細切換通過")
        model.select(model.catalog.first { $0.id == "usage_report" })
        model.useExample()
        model.form?.values["limit"] = "1"
        model.form?.rows[0].values["model"] = "=1+2"
        await model.evaluate()
        precondition(model.output?.report?.exceeded == [0])
        precondition(model.output?.report?.rows.first?.suffix(8).prefix(6) == ["1","3850","3900","50","1","0"])
        precondition(model.output?.report?.rows.first?.suffix(2) == ["-60","0"])
        precondition(model.output?.report?.table(locale: .current)?.contains("'=1+2") == true)
        await model.movePage(to: model.page?.next)
        precondition(model.output?.report?.rows.first?.suffix(2) == ["528","—"])
        model.form?.values["group_by"] = ""
        model.form?.values["context_window"] = "8192"
        await model.evaluate()
        precondition(model.output?.report?.exceeded == [] && model.page == nil)
        precondition(model.output?.report?.rows == [["0","3850","3900","50"],["1","1210","1200","-10"]])
        model.form?.edit("rates", value: #"[{"input":"2","cached":"0.5","output":"8"}]"#)
        model.form?.edit("budget", value: "0.01")
        model.form?.edit("group_by", value: "model")
        model.form?.edit("limit", value: "2")
        let pricedRequest = try model.form!.request()
        let restored = try LocalRequestDraft(LocalRequestSpec.all["usage_report"]!, request: pricedRequest)
        precondition(restored.rows.count == 2 && restored.values["budget"] == "0.01")
        await model.evaluate()
        let costs = model.output?.report
        precondition(costs?.rows.first?.suffix(2) == ["0.006315","0.006315"])
        precondition(costs?.rows.last?.suffix(2) == ["0.00316","0.00496"])
        precondition(costs?.summary.first?.1 == "0.009475")
        precondition(costs?.summary[1].1 == "0.011275")
        precondition(costs?.summary[4].1 == String(localized: "尚無法判定"))
        print("模型費率與預算、原生表單還原及費用區間通過")
        do {
            let url = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
            defer { try? FileManager.default.removeItem(at: url) }
            let line = #"data: {"model":"local","usage":{"prompt_tokens":40,"completion_tokens":5}}"# + "\n"
            let contents = String(repeating: line, count: 3000) + "data: [DONE]\n"
            try Data(contents.utf8).write(to: url)
            let file = UsageFileSelection(url: url, form: model.form!)
            let options = try file.options()
            precondition(!options.contains("records") && !options.contains("3850"))
            let report = try await runner.usageFile(url, options: options)
            let data = try JSONSerialization.jsonObject(with: Data(report.json.utf8)) as! [String: Any]
            precondition(data["total_tokens"] as? Int == 135000)
            precondition((data["cost"] as? [String: Any])?["unknown_cache_count"] as? Int == 3000)
            precondition(report.report?.rows.count == 1 && report.report?.rows.first?.first == "local")
            precondition(report.report?.summary.contains { $0.0 == "事件數" && $0.1 == "3000" } == true)
            precondition(model.form?.rows.count == 2 && model.output?.report?.rows.count == 2)
            let mixed = """
            {"type":"turn.completed","usage":{"input_tokens":45,"output_tokens":13}}
            {"type":"turn.failed"}
            data: {"object":"chat.completion.chunk","choices":[{}],"usage":{"prompt_tokens":15,"completion_tokens":4}}
            data: {"object":"chat.completion.chunk","choices":[],"usage":{"prompt_tokens":15,"completion_tokens":6},"context_size":1024}
            """
            try Data(mixed.utf8).write(to: url)
            for (format, expected) in [(UsageEventFormat.codexExec, 58), (.chatTrailer, 21)] {
                var selection = file
                selection.format = format
                let opts = try selection.options()
                let output = try await runner.usageFile(url, options: opts)
                let parsed = try JSONSerialization.jsonObject(with: Data(output.json.utf8)) as! [String: Any]
                precondition(parsed["total_tokens"] as? Int == expected && parsed["cost"] != nil)
                precondition((parsed["stream"] as? [String: Any])?["event_format"] as? String == format.rawValue)
                if format == .codexExec {
                    precondition(parsed["context"] == nil && !opts.contains("reserve_output"))
                    precondition(output.report?.summary.contains { $0.0 == "略過的失敗回合" && $0.1 == "1" } == true)
                }
            }
            let unchanged = try file.options()
            precondition(options == unchanged)
            print("本機讀取 3,000 筆、Codex 完成回合、LocalAI 串流結尾、費率與保留表單通過")
        }
        model.select(model.catalog.first { $0.id == "meeting_windows" })
        model.useExample()
        await model.evaluate()
        precondition(model.output?.report?.rows.count == 5)
        precondition(model.output?.report?.rows.first?.prefix(3) == ["2026-03-09 08:30","2026-03-09 10:15","150"])
        precondition(model.output?.report?.rows.first?.last?.contains("16:30+08:00") == true)
        model.preparePoll()
        precondition(model.tool?.id == "meeting_poll" && model.form?.rows.count == 3)
        precondition(model.form?.rows.first?.values["votes"] == "-----")
        precondition(model.form?.values["slots"]?.split(separator: "\n").count == 5)
        await model.evaluate()
        precondition(model.output?.report?.rows.first?.last == "待確認")
        model.select(model.catalog.first { $0.id == "meeting_poll" })
        model.useExample()
        await model.evaluate()
        precondition(model.form?.rows.first?.values["required"] == "true")
        board.clearContents()
        board.setString("A\tYYY\tinvalid", forType: .string)
        model.pasteRows(from: board)
        precondition(model.message != nil)
        precondition(model.form?.rows.count == 4)
        precondition(model.output?.report?.rows.first?.first == "週二 14:00")
        precondition(model.output?.report?.rows.first?.last == "推薦")
        model.form?.values["slots"] = "=1+2\nB"
        model.form?.values["minimum"] = "1"
        try model.form?.paste("A\tYY\tTRUE")
        await model.evaluate()
        precondition(model.output?.report?.rows.map { $0.last! } == ["推薦", "推薦"])
        precondition(model.output?.report?.table(locale: .current)?.contains("'=1+2") == true)
        try model.form?.paste("A\t?N\ttrue")
        await model.evaluate()
        precondition(model.output?.report?.rows.map { $0.last! } == ["待確認", "必到成員缺席"])
        model.select(model.catalog.first { $0.id == "inference_report" })
        model.useExample()
        await model.evaluate()
        precondition(model.output?.report?.rows.count == 4)
        precondition(model.output?.report?.rows.allSatisfy { $0.last == "✓" } == true)
        let withLimits = model.form
        model.form?.values = model.form!.values.filter { !$0.key.hasPrefix("limits.") }
        await model.evaluate()
        precondition(model.output?.report?.rows.count == 6)
        precondition(model.output?.report?.rows.first?.suffix(3) == ["150.00", "130.00", "-13.33"])
        model.form = withLimits
        model.form?.rows[0].values["generation_ms"] = "900.25"
        await model.evaluate()
        precondition(model.output?.report?.rows[2].last == "✗")
        model.form?.values["baseline"] = ""
        await model.evaluate()
        precondition(model.output?.report?.rows.allSatisfy { $0[1] == "—" && $0.last == "✗" } == true)
        model.select(model.catalog.first { $0.schedule == .windows })
        model.useExample()
        model.arguments["after"] = "2026-12-31T23:58"
        model.arguments["count"] = "32"
        await model.preview()
        precondition(model.output?.report?.rows.first == ["2026-12-31T23:55","2027-01-01T00:00","2027-01-01T00:00","10"])
        precondition(model.output?.report?.table(locale: .current)?.split(separator: "\n").count == 33)
        let previous = model.arguments
        await model.moveSchedule(back: false)
        precondition(model.output?.report?.rows.first?[2] == "2027-02-02T00:00")
        await model.moveSchedule(back: true)
        precondition(model.arguments == previous && model.scheduleHistory.isEmpty)
        model.changeSchedule(.preview)
        precondition(Set(model.arguments.keys) == ["expression","after","count"])
        model.changeSchedule(.windows)
        precondition(model.arguments == previous)
        model.changeSchedule(.overlap)
        precondition(Set(model.arguments.keys) == ["expression","other","after","count"])
        await model.evaluate()
        precondition(model.output?.report?.rows.isEmpty == true)
        model.arguments["count"] = "-2"
        model.arguments["other"] = "55 23 * * *"
        await model.evaluate()
        precondition(model.output?.report?.rows.last == ["2","2026-12-30T23:55"])
        await model.moveSchedule(back: false)
        precondition(model.output?.report?.rows.first == ["1","2026-12-29T23:55"])
        model.changeSchedule(.windows)
        precondition(model.scheduleHistory.isEmpty)
        model.arguments["other_minutes"] = "1441"
        await model.evaluate()
        precondition(model.message != nil && model.output == nil)
        model.select(model.catalog.first { $0.id == "cashflow_report" })
        model.useExample()
        model.form?.edit("group", value: "month")
        await model.evaluate()
        precondition(model.output?.report?.rows == [["2026-12","3","90.00","37.80","52.20"]])
        model.form?.edit("to", value: "2026-12-01")
        await model.evaluate()
        precondition(model.output?.report?.rows.first?.last == "-25.50")
        model.select(model.catalog.first { $0.id == "budget_report" })
        model.useExample()
        model.form?.edit("offset", value: "2")
        model.form?.edit("status", value: "over")
        precondition(model.form?.values["offset"] == "0")
        await model.evaluate()
        precondition(model.output?.report?.rows == [["設備","12000.00","8900.00","4100.00","-1000.00","108.33","超支"]])
        precondition(model.output?.report?.summary.first?.1 == "18500.00")
        model.form?.edit("data", value: (1...50).map { "項目\($0)\t0\t1" }.joined(separator: "\n"))
        model.form?.edit("limit", value: "50")
        await model.evaluate()
        precondition(model.output?.report?.table(locale: .current)?.split(separator: "\n").count == 51)
        model.select(model.catalog.first { $0.id == "aging_report" })
        model.useExample()
        model.form?.edit("group", value: "invoice")
        model.form?.edit("bucket", value: "d91_plus")
        await model.evaluate()
        precondition(model.output?.report?.rows == [["甲公司","A02","2026-10-01","300.00","300.00","91"]])
        precondition(model.output?.report?.periods.map(\.outstanding) == ["500.00","700.00","0.00","0.00","300.00"])
        model.form?.edit("bucket", value: "current")
        model.form?.edit("data", value: "=A\t@B\t2026-12-31\t8.90")
        await model.evaluate()
        let safeTable = model.output?.report?.table(locale: .current)
        precondition(safeTable?.contains("'=A\t'@B") == true)
        model.form?.edit("data", value: "甲\t001\t2026-12-31\t8.90\t8.90")
        await model.evaluate()
        precondition(model.output?.report?.periods.count == 5)
        precondition(model.output?.report?.periods.allSatisfy { $0.share == 0 } == true)
        model.select(model.catalog.first { $0.id == "reconcile_report" })
        model.useExample()
        model.form?.edit("filter", value: "netted")
        await model.evaluate()
        precondition(model.output?.report?.rows == [["A01","100.00","100.00","0.00","總額相同但明細不同"]])
        await model.inspectReference("A01")
        precondition(model.output?.report?.rows == [["60.00","1","—"],["40.00","2","—"],["100.00","—","1"]])
        await model.inspectReference("")
        precondition(model.output?.report?.rows.count == 5)
        model.form?.edit("filter", value: "mismatch")
        model.form?.edit("reference", value: "C03")
        precondition(model.form?.values["filter"] == "all")
        await model.evaluate()
        precondition(model.output?.report?.rows == [["50.00","4","3"]])
        model.select(model.catalog.first { $0.id == "output_check" })
        model.useExample()
        await model.evaluate()
        let issues = [["/id","type"],["/orders/1/qty","required"]]
        precondition(model.output?.report?.rows == issues)
        let examples = model.form?.values["examples_jsonl"]
        await model.applySchema()
        precondition(model.output?.report?.rows == issues && model.output?.report?.inferredSchema == nil)
        model.form?.edit("source", value: "examples_jsonl")
        precondition(model.form?.values["examples_jsonl"] == examples)
        model.form?.edit("source", value: "schema")
        model.form?.edit("schema", value: #"{"type":"null"}"#)
        model.form?.edit("value", value: "null")
        await model.evaluate()
        precondition(model.output?.report?.summary.first?.1 == "✓")
        model.form?.edit("value", value: "false")
        await model.evaluate()
        precondition(model.output?.report?.rows == [["\"\"","type"]])
        model.form?.edit("value", value: #"{"a":1,"a":2}"#)
        await model.evaluate()
        precondition(model.message != nil && model.output == nil)
        model.form?.edit("value", value: #"{"k":[9007199254740993,",}:\""]}"#)
        model.switchInput(toForm: false)
        model.switchInput(toForm: true)
        precondition(model.form?.values["value"] == #"{"k":[9007199254740993,",}:\""]}"#)
        model.form?.edit("schema", value: #"{"type":"array","items":{"type":"string"}}"#)
        model.form?.edit("value", value: "[" + Array(repeating: "0", count: 33).joined(separator: ",") + "]")
        await model.evaluate()
        precondition(model.output?.report?.rows.count == 32 && model.output?.report?.truncated == true)
        precondition(model.output?.report?.table(locale: .current) == nil)
        model.select(model.catalog.first { $0.id == "output_eval" })
        model.useExample()
        await model.evaluate()
        precondition(model.output?.report?.rows.first == ["A","退步","低於要求","suite 1","—","—"])
        precondition(model.output?.report?.rows[1] == ["B","修復","—","—","低於要求","suite 1"])
        precondition(model.output?.report?.canSetBaseline == false)
        let old = model.form?.values["baseline"]
        await model.pinOutputs()
        precondition(model.form?.values["baseline"] == old)
        model.form?.edit("filter", value: "regressed")
        model.form?.edit("limit", value: "1")
        await model.evaluate()
        precondition(model.page?.next == 1)
        await model.movePage(to: model.page?.next)
        precondition(model.output?.report?.rows.first?.first == "E")
        model.form?.edit("reason", value: "lower_bound_failed")
        await model.evaluate()
        precondition(model.output?.report?.rows.first?.first == "A" && model.output?.report?.reasonCounts.count == 2)
        model.form?.edit("outputs", value: #"{"A":{"n":1},"B":{"n":2},"C":{"n":1},"D":{},"E":{"n":2}}"#)
        await model.evaluate()
        precondition(model.output?.report?.canSetBaseline == true)
        await model.pinOutputs()
        precondition(model.form?.values["baseline"] == model.form?.values["outputs"])
        precondition(model.form?.values["filter"] == "all" && model.form?.values["reason"] == "")
        model.form?.edit("filter", value: "fixed")
        model.form?.edit("baseline", value: "")
        precondition(model.form?.values["filter"] == "all")
        model.form?.edit("suite", value: #"{"cases":[{"id":"=1+1","expect":[{"pointer":"","each":"","gte":1}]}]}"#)
        model.form?.edit("outputs", value: #"{"=1+1":[3,0,1]}"#)
        await model.evaluate()
        precondition(model.output?.report?.rows.first?[3] == "case 1 [2]")
        precondition(model.output?.report?.table(locale: .current)?.contains("'=1+1") == true)
        model.select(model.catalog.first { $0.id == "storage_report" })
        model.useExample()
        await model.evaluate()
        precondition(model.output?.report?.storage?.total == 250 * 1048576)
        await model.browseStorage("影片")
        precondition(model.output?.report?.storage?.total == 152 * 1048576)
        await model.selectStorageCategory("")
        precondition(model.output?.report?.storage?.byCategory == true)
        precondition(model.output?.report?.rows.first?.first == "video")
        await model.selectStorageCategory("video")
        precondition(model.output?.report?.rows.count == 2 && model.output?.report?.storage?.total == 152 * 1048576)
        precondition(model.output?.report?.storage?.category == "video" && model.form?.values["group"] == "file")
        await model.selectStorageCategory("")
        precondition(model.output?.report?.storage?.total == 250 * 1048576)
        model.form?.edit("group", value: "tree")
        await model.browseStorage("影片/剪輯")
        precondition(model.output?.report?.storage?.parent == "影片")
        model.form?.edit("size", value: ">=40MiB")
        await model.browseStorage("影片")
        precondition(model.output?.report?.storage?.total == 120 * 1048576)
        model.form?.edit("group", value: "file")
        model.form?.edit("size", value: "")
        model.form?.edit("limit", value: "50")
        model.form?.edit("data", value: (1...50).map { "0\t=\($0)" }.joined(separator: "\n"))
        await model.evaluate()
        precondition(model.output?.report?.rows.count == 50 && model.output?.report?.truncated == false)
        precondition(model.output?.report?.table(locale: .current)?.contains("'=1") == true)
        do {
            let fm = FileManager.default
            let root = fm.temporaryDirectory.appendingPathComponent(UUID().uuidString)
            let folder = root.appendingPathComponent("子資料夾")
            try fm.createDirectory(at: folder, withIntermediateDirectories: true)
            defer { try? fm.removeItem(at: root) }
            try Data([1,2,3]).write(to: folder.appendingPathComponent("測試.txt"))
            try fm.createSymbolicLink(at: root.appendingPathComponent("循環"), withDestinationURL: root)
            await model.importFolder(root)
            precondition(model.output?.report?.storage?.total == 3, model.message ?? "匯入失敗")
            model.pinStorage()
            precondition(model.form?.values["data"] == "" && model.form?.values["baseline_format"] == "tsv")
            await model.unpinStorage()
            precondition(model.output?.report?.storage?.total == 3 && model.output?.report?.storage?.peakChange == nil)
            model.pinStorage()
            let baseline = model.form?.values["baseline"]
            await model.importFolder(root.appendingPathComponent("循環"))
            precondition(model.message != nil && model.form?.values["baseline"] == baseline)
            try Data([1]).write(to: folder.appendingPathComponent("測試.txt"))
            try Data([1,2,3,4]).write(to: root.appendingPathComponent("=new.txt"))
            await model.importFolder(root)
            precondition(model.output?.report?.storage?.peakChange == 4, model.message ?? "基準比較失敗")
            precondition(model.output?.report?.rows == [["=new.txt","檔案","0","1","0","4","4"],["子資料夾","資料夾","1","1","3","1","-2"]])
            precondition(model.output?.report?.table(locale: .current)?.contains("'=new.txt") == true)
            await model.browseStorage("子資料夾")
            precondition(model.output?.report?.rows.first?.last == "-2")
            model.switchInput(toForm: false)
            model.switchInput(toForm: true)
            precondition(model.form?.values["baseline"] == baseline)
            await model.unpinStorage()
            precondition(model.output?.report?.storage?.total == 5)
            try fm.removeItem(at: root.appendingPathComponent("=new.txt"))
            print("Mac 表單設為基準、錯誤保留、逐層比較、匯出與解除通過")
            let saved = model.form?.values
            try fm.removeItem(at: folder)
            await model.importFolder(root)
            precondition(model.message != nil && model.form?.values == saved)
            await model.browseStorage("子資料夾")
            precondition(model.output?.report?.rows.first?.first == "測試.txt")
        }
        model.select(model.catalog.first { $0.id == "desktop.calculate_flow" })
        model.useExample()
        await model.evaluate()
        precondition(model.output?.report?.planned == true)
        precondition(model.output?.report?.rows == [["0","calculate","—","0","1"], ["1","text_stats","0","1","1"]])
        model.form?.edit("profile", value: "true")
        await model.evaluate()
        await model.runPlannedFlow()
        precondition(model.output?.report?.planned == false && model.output?.report?.rows.count == 2)
        let finalFlow = try JSONSerialization.jsonObject(with: Data(model.output!.json.utf8)) as! [String: Any]
        let totals = finalFlow["result"] as! [String: Any]
        precondition(totals["digits"] as? Int == 3 && totals["total"] as? String == "288")
        model.form?.edit("plan_only", value: "true")
        model.form?.rows[1].values["arguments"] = "{}"
        await model.evaluate()
        precondition(model.output?.report?.planned == false)
        precondition(model.output?.report?.summary.contains { $0.1 == "invalid_tool_arguments" } == true)
        precondition(model.output?.report?.summary.contains { $0.1 == "text" } == true)
        let rejected = model.output?.json
        await model.runPlannedFlow()
        precondition(model.output?.json == rejected)
        print("流程預檢、依賴順序、執行計時、指定輸出與錯誤攔截通過")
        model.switchInput(toForm: false)
        model.useExample(.batch)
        precondition(model.form == nil && model.arguments["request"]?.contains("/rows") == true)
        model.switchInput(toForm: true)
        let batchExample = try model.resolved()
        model.useExample(.batch)
        let batchForm = try model.resolved()
        precondition(batchForm == batchExample)
        await model.evaluate()
        precondition(model.output?.report?.planned == true)
        precondition(model.output?.report?.summary.contains { $0.0 == "呼叫上限" && $0.1 == "4" } == true)
        await model.runPlannedFlow()
        precondition(model.output?.report?.rows == [
            ["0","第一組",#"{"digits":3,"total":"288"}"#], ["1","第二組",#"{"digits":2,"total":"13"}"#]
        ])
        model.form?.edit("inputs", value: #"{"rows":[{"name":"A","hours":"2"},{"name":"A","hours":"3"}]}"#)
        await model.evaluate()
        precondition(model.output?.report?.summary.contains { $0.0 == "失敗資料索引" && $0.1 == "1" } == true)
        print("批次流程表單、預檢上限、順序、結果及重複識別碼驗證通過")
        model.switchInput(toForm: false)
        model.useExample(.quotes)
        precondition(model.form == nil && model.arguments["request"]?.contains("/rates") == true)
        model.switchInput(toForm: true)
        let quotes = try model.resolved()
        model.useExample(.quotes)
        let quotesForm = try model.resolved()
        precondition(quotesForm == quotes)
        await model.evaluate()
        precondition(model.output?.report?.planned == true && model.output?.report?.header.last == "共用設定")
        precondition(model.output?.report?.rows == [["0","percentage_calc","—","0","1","✓"]])
        await model.runPlannedFlow()
        precondition(model.output?.report?.rows == [
            ["0","A",#"{"total":"108.00"}"#], ["1","B",#"{"total":"270.00"}"#]
        ])
        model.form?.edit("inputs", value: #"{"rates":{},"items":[{"id":"A","amount":"100"}]}"#)
        await model.evaluate()
        precondition(model.output?.report?.summary.contains { $0.1 == "shared_schema_mismatch" } == true)
        precondition(model.output?.report?.summary.contains { $0.0 == "失敗資料索引" } == false)
        print("批次報價、共用設定、預檢欄位及整批拒絕通過")
        try await verifyTables(model, board)
        let mixedRows = #"{"rows":[{"name":"第一組","hours":"1/0"},{"name":"第二組","hours":"36 * 8"},{"name":"第三組","hours":"5 + 8"}]}"#
        model.useExample(.batch)
        model.form?.edit("inputs", value: mixedRows)
        model.form?.edit("continue_on_error", value: "true")
        model.form?.edit("timeout_ms", value: "30000")
        let originalBatch = try model.resolved()
        model.switchInput(toForm: false)
        model.switchInput(toForm: true)
        let restoredBatch = try model.resolved()
        precondition(originalBatch == restoredBatch && model.form?.values["continue_on_error"] == "true")
        precondition(model.form?.values["timeout_ms"] == "30000")
        await model.evaluate()
        precondition(model.output?.report?.planned == true)
        precondition(model.output?.report?.summary.contains { $0.0 == "流程時限（毫秒）" && $0.1 == "30000" } == true)
        await model.runPlannedFlow()
        precondition(model.output?.report?.summary.contains { $0.0 == "流程時限（毫秒）" && $0.1 == "30000" } == true)
        precondition(model.output?.report?.summary.contains { $0.0 == "失敗筆數" && $0.1 == "1" } == true)
        precondition(model.output?.report?.rows == [
            ["0","—","—","invalid_input","0","call"],
            ["1","第二組",#"{"digits":3,"total":"288"}"#,"—","—","—"],
            ["2","第三組",#"{"digits":2,"total":"13"}"#,"—","—","—"]
        ], model.output?.json ?? model.message ?? "批次結果遺失")
        precondition(model.output?.json.contains("第一組") == false && model.copy(.result, to: board))
        precondition(board.string(forType: .string)?.contains("batch_rows_failed") == true)
        model.selectFailedRows()
        precondition(model.form?.values["row_indices"] == "0" && model.form?.values["plan_only"] == "true")
        precondition(model.output == nil)
        model.form?.edit("inputs", value: mixedRows.replacingOccurrences(of: "1/0", with: "6*7"))
        model.switchInput(toForm: false)
        model.switchInput(toForm: true)
        precondition(model.form?.values["row_indices"] == "0")
        await model.evaluate()
        precondition(model.output?.report?.summary.contains { $0.0 == "呼叫上限" && $0.1 == "2" } == true)
        await model.runPlannedFlow()
        precondition(model.output?.report?.rows == [["0","第一組",#"{"digits":2,"total":"42"}"#]])
        precondition(model.output?.report?.failedRows == [])
        model.form?.edit("batch", value: "")
        precondition(model.form?.values["row_indices"] == "")
        print("選取失敗列、表單往返、再預檢和保留原索引重跑通過")
        precondition(model.form?.values["continue_on_error"] == "" && model.form?.activeFields.contains { $0.id == "continue_on_error" } == false)
        print("逐筆結果、失敗列保密、識別碼、表單往返及剪貼簿通過")
        model.useExample(.prices)
        model.updateFlowTable("編號\t原價\t調整率\n001\t100\t5\n002\t錯誤\t10\n003\t250\t8", key: "商品表")
        model.form?.edit("continue_on_error", value: "true")
        model.form?.edit("failures_only", value: "true")
        model.switchInput(toForm: false)
        model.switchInput(toForm: true)
        precondition(model.form?.values["failures_only"] == "true")
        await model.evaluate()
        precondition(model.output?.report?.planned == true && model.output?.report?.failuresOnly == true)
        await model.runPlannedFlow()
        precondition(model.output?.report?.failedRows == [1], model.output?.json ?? model.message ?? "未取得失敗清單")
        precondition(model.output?.report?.header.contains("結果") == false)
        precondition(model.output?.report?.rows.first?.prefix(3) == ["2", "invalid_input", "1"])
        precondition(model.output?.report?.rows.count == 1 && model.output?.json.contains("105.00") == false)
        model.selectFailedRows()
        model.updateFlowTable("編號\t原價\t調整率\n001\t100\t5\n002\t200\t10\n003\t250\t8", key: "商品表")
        precondition(model.form?.values["row_indices"] == "1" && model.form?.values["failures_only"] == "true")
        await model.evaluate()
        await model.runPlannedFlow()
        precondition(model.output?.report?.rows.isEmpty == true && model.output?.report?.allRowsPassed == true)
        precondition(model.output?.report?.summary.contains { $0.0 == "已完成筆數" && $0.1 == "1" } == true)
        model.form?.edit("batch", value: "")
        precondition(model.form?.values["failures_only"] == "" && model.form?.activeFields.contains { $0.id == "failures_only" } == false)
        print("只列失敗、表單往返、原索引重跑與成功統計通過")
        let changes = model.catalog.filter { $0.change != nil }
        precondition(changes.count == LocalTextChange.allCases.count)
        model.select(changes.first { $0.change == .compare })
        model.useExample()
        let comparison = model.arguments
        await model.evaluate()
        let whole = model.output?.text
        await model.previewPatch()
        precondition(model.tool?.change == .apply && model.output?.text == comparison["right"])
        await model.previewPatch()
        precondition(model.tool?.change == .reverse && model.output?.text == comparison["left"])
        await model.restoreComparison()
        precondition(model.arguments == comparison && model.output?.text == whole)
        model.navigate(changes.first { $0.change == .select }!)
        model.arguments["hunks"] = "2"
        await model.evaluate()
        await model.previewPatch()
        precondition(model.output?.text == comparison["left"]?.replacingOccurrences(of: "草稿", with: "定稿"))
        await model.restoreComparison()
        model.navigate(changes.first { $0.change == .ranges }!)
        precondition(model.arguments["hunks"] == nil)
        await model.evaluate()
        precondition(model.output?.preview?.last == ["2","8","1","8","1"])
        model.navigate(changes.first { $0.change == .select }!)
        precondition(model.arguments["hunks"] == "2")
        model.navigate(changes.first { $0.change == .whitespace }!)
        model.arguments = ["left":"甲  \r\n", "right":"甲\n", "context":"0", "whitespace":"trailing"]
        await model.evaluate()
        precondition(model.output?.text == "")
        model.navigate(changes.first { $0.change == .compare }!)
        model.arguments = ["left":"😀\r\n尾", "right":"", "context":"0"]
        await model.evaluate()
        await model.previewPatch()
        precondition(model.output?.text == "")
        await model.previewPatch()
        precondition(model.output?.text?.utf8.elementsEqual("😀\r\n尾".utf8) == true)
        model.arguments["text"] = "原文不符"
        model.navigate(changes.first { $0.change == .apply }!)
        await model.evaluate()
        precondition(model.message != nil && model.output == nil)
        print("文字比對、區塊篩選、行號、空白、空字串、換行與雙向套用通過")
        let forms = model.catalog.filter { $0.spec != nil }
        precondition(Set(forms.map(\.name)) == Set(LocalRequestSpec.all.keys))
        precondition(Set(forms.map(\.name) + LocalSchedule.allCases.map(\.rawValue)) == Set(LocalToolReport.layouts.keys))
        if let path = ProcessInfo.processInfo.environment["AGENTICOS_FORM_FIXTURE"] {
            try JSONSerialization.data(withJSONObject: requests).write(to: URL(fileURLWithPath: path))
        }
        model.select(forms.first { $0.id == "weighted_average" })
        model.useExample()
        let before = try model.resolved()
        board.clearContents()
        board.setString("超出\t可用\t欄位\t數量", forType: .string)
        model.pasteRows(from: board)
        let after = try model.resolved()
        precondition(before == after && model.message != nil)
        board.clearContents()
        board.setString("001\t20\t90\r\n期中\t30\t76\r\n期末\t50\t\r\n", forType: .string)
        model.pasteRows(from: board)
        precondition(model.form?.rows.count == 3 && model.message == nil)
        await model.evaluate()
        precondition(model.output?.json.contains("81.60") == true)
        precondition(model.output?.report?.table(locale: Locale(identifier: "zh-Hant"))?.contains("001") == true)
        model.form?.rows[2].values["score"] = "0"
        precondition(model.output == nil)
        await model.evaluate()
        precondition(model.output?.report?.summary.first?.1 == "40.80")
        let ids = model.form!.rows.map(\.id)
        model.form?.append()
        let last = model.form!.rows.last!.id
        model.form?.remove(last)
        precondition(ids == model.form!.rows.map(\.id))
        let expert = #"{"items":[{"name":"A","weight":"1"}],"extra":0}"#
        for input in [expert, "{", "A\t2\t50"] {
            model.arguments = ["request": input]
            model.switchInput(toForm: true)
            precondition(model.form == nil && model.message != nil && model.arguments["request"] == input)
        }
        model.select(forms.first { $0.id == "raid_capacity" })
        model.useExample()
        await model.evaluate()
        let levels = model.output!.report!.levels
        precondition(levels.count == 5 && levels[2].id == 5 && levels[2].segments == [0.6, 0.2, 0.2, 0])
        model.form?.values["drives"] = "4.5"
        precondition(!model.copy(.request, to: board) && model.message != nil)
        model.select(forms.first { $0.id == "timesheet_total" })
        model.form?.rows[0].values = ["date":"2026-12-18","start":"22:00","end":"06:00","break_minutes":"30"]
        await model.evaluate()
        precondition(model.output?.report?.summary.contains { $0.1 == "450" } == true)
        print("已驗證 \(forms.count) 種 JSON 表單、3 種排程、雙向翻頁、轉換、剪貼簿、空白與零分、跨日班次和磁碟比例")
        model.select(model.catalog.first { $0.id == "text_stats" })
        model.arguments = ["text": String(repeating: "a", count: 32768)]
        await model.evaluate()
        precondition(model.output != nil)
        model.arguments = ["text": String(repeating: "a", count: 256 * 1024)]
        await model.evaluate()
        precondition(model.message != nil && model.output == nil)
        let duplicateModel = LocalDuplicateModel(runner: runner)
        let tmp = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        let docs = tmp.appendingPathComponent("專案資料")
        let archive = docs.appendingPathComponent("封存")
        try FileManager.default.createDirectory(at: archive, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: tmp) }
        for path in ["簡報.pdf", "封存/上季簡報.pdf", "簡報（備份）.pdf"] {
            try Data(repeating: 1, count: 1572864).write(to: docs.appendingPathComponent(path))
        }
        for path in ["年度報表.xlsx", "封存/年度報表.xlsx"] {
            try Data(repeating: 2, count: 327680).write(to: docs.appendingPathComponent(path))
        }
        try FileManager.default.linkItem(at: docs.appendingPathComponent("年度報表.xlsx"),
                                         to: docs.appendingPathComponent("報表硬連結"))
        try FileManager.default.createSymbolicLink(at: docs.appendingPathComponent("回到根目錄"), withDestinationURL: tmp)
        duplicateModel.folder = docs
        duplicateModel.size = ">=1MiB"
        duplicateModel.start()
        await duplicateModel.task?.value
        precondition(duplicateModel.result?.groups_found == 1 && duplicateModel.result?.bytes_hashed == 4718592,
                     duplicateModel.message ?? "未能依大小篩選")
        duplicateModel.size = "2MiB..1MiB"
        precondition(duplicateModel.result == nil)
        duplicateModel.start()
        await duplicateModel.task?.value
        precondition(duplicateModel.message != nil && duplicateModel.result == nil)
        duplicateModel.size = ""
        duplicateModel.start()
        duplicateModel.task?.cancel()
        await duplicateModel.task?.value
        precondition(duplicateModel.task == nil && duplicateModel.message == nil && duplicateModel.result == nil)
        duplicateModel.start()
        await duplicateModel.task?.value
        guard let scan = duplicateModel.result else { throw LocalToolFailure(duplicateModel.message ?? "找不到副本") }
        precondition(scan.groups_found == 2 && scan.duplicate_logical_bytes == 3473408 && !scan.partial)
        precondition(scan.skipped_hard_links == 1 && scan.groups[0].copies == 3 && scan.groups[1].copies == 2)
        precondition(scan.groups.flatMap(\.files).allSatisfy { $0.location(in: docs) != nil })
        for bad in ["../檔案", "/etc/hosts", "回到根目錄/專案資料/簡報.pdf", ""] {
            precondition(LocalDuplicateReport.Member(path: bad, path_hex: nil).location(in: docs) == nil)
        }
        duplicateModel.copy(to: board)
        let saved = try JSONDecoder().decode(LocalDuplicateReport.self, from: board.data(forType: .string)!)
        precondition(saved.groups_found == 2 && board.string(forType: .string)?.contains(tmp.path) == false)
        duplicateModel.copy(to: board, kind: .summary)
        let summary = try JSONDecoder().decode(LocalDuplicateReport.self, from: board.data(forType: .string)!)
        precondition(summary.groups.isEmpty && summary.summary_only == true && summary.offset == nil)
        precondition(summary.duplicate_logical_bytes == saved.duplicate_logical_bytes && summary.groups_found == 2)
        precondition(board.string(forType: .string)?.contains("簡報") == false && duplicateModel.copied == .summary)
        let pages = tmp.appendingPathComponent("月報彙整")
        let copies = pages.appendingPathComponent("封存")
        try FileManager.default.createDirectory(at: copies, withIntermediateDirectories: true)
        for n in 1...18 {
            for folder in [pages, copies] {
                try Data(repeating: UInt8(n), count: 1024 * n).write(to: folder.appendingPathComponent("月報－第\(n)期.csv"))
            }
        }
        duplicateModel.folder = pages
        duplicateModel.start()
        await duplicateModel.task?.value
        precondition(duplicateModel.result?.next_offset == 16 && duplicateModel.result?.groups.count == 16)
        duplicateModel.start(offset: 16)
        duplicateModel.task?.cancel()
        await duplicateModel.task?.value
        precondition(duplicateModel.result?.offset == 0)
        duplicateModel.start(offset: 16)
        await duplicateModel.task?.value
        precondition(duplicateModel.result?.offset == 16 && duplicateModel.result?.next_offset == nil)
        precondition(duplicateModel.result?.groups.map(\.file_bytes) == [2048, 1024])
        duplicateModel.start(offset: 0)
        await duplicateModel.task?.value
        precondition(duplicateModel.result?.groups_found == 18 && duplicateModel.result?.offset == 0)
        print("重複檔案的內容分組、大小範圍、取消、分頁、路徑及 JSON 與摘要剪貼簿通過")
        let package = URL(fileURLWithPath: "../apps/mahjong.aosapp")
        let info = try await model.packageInfo(package)
        let bytes = try Data(contentsOf: package)
        let descriptor = try JSONSerialization.jsonObject(with: bytes) as! [String: Any]
        precondition(info.id == descriptor["id"] as? String && info.revision == descriptor["revision"] as? Int)
        precondition(info.size == bytes.count && info.sha256.count == 64 && info.file == package.lastPathComponent)
        precondition(info.title(AppLanguage.traditionalChinese.locale) == "全民打麻將")
        precondition(info.title(AppLanguage.english.locale) == "Taiwan Mahjong" && info.category == "games")
        print("桌面工具讀取套件摘要及本地化名稱通過")
        let disk = try await verifyDisk(runner, docs, board)
        guard args.count > 2 else { return }
        let id = args.count > 3 ? args[3] : "table_tools"
        let folderComparison = try await verifyFolders(runner, tmp, board)
        let isComparison = id == "compare-folders"
        let isDuplicates = id == "duplicates" || id == "duplicates-space"
        if id == "duplicates-space" { try await verifyDuplicateSpace(duplicateModel, tmp, board) }
        let isDisk = ["footprint", "footprint-filtered", "footprint-shared"].contains(id)
        if id == "footprint-shared" { try await verifyShared(disk, docs, board) }
        if id == "footprint-filtered" {
            disk.filter = LocalDiskFilter(size: ">=256KiB", allocated: ">0", modified: "last30d")
            disk.scan()
            await disk.task?.value
            precondition(disk.report?.summary.files == 4 && disk.report?.excluded?.files == 37)
        }
        let toolID = id == "tool-comparison" ? "tool_profile" : id == "pivot" ? "table_query" : id == "package-info" || isDisk || isComparison || isDuplicates ? "table_tools" : ["flow-collect", "flow-shared", "flow-table", "flow-prices", "flow-failures"].contains(id) ? "desktop.calculate_flow" : id == "storage-category" ? "storage_report" : id
        model.select(model.catalog.first { $0.id == toolID })
        if id == "pivot" { model.pivot.enabled = true }
        model.useExample(id == "flow-shared" ? .quotes : toolID == "desktop.calculate_flow" ? .batch : .single)
        if id == "flow-table" { model.useExample(.itinerary) }
        if id == "flow-prices" { model.useExample(.prices) }
        if id == "flow-failures" {
            model.useExample(.prices)
            model.updateFlowTable("編號\t原價\t調整率\n001\t1200\t-10\n002\t待確認\t8\n003\t1780\t5", key: "商品表")
            model.form?.edit("continue_on_error", value: "true")
            model.form?.edit("failures_only", value: "true")
        }
        if id == "tool-comparison" {
            model.form?.edit("baseline", value: #"[{"namespace":"cli","name":"calculate","status":"returned","duration_ms":7}]"#)
        } else if toolID == "tool_profile" {
            model.form?.edit("stream", value: """
            {"method":"item/started","params":{"threadId":"demo","turnId":"1","item":{"type":"mcpToolCall","server":"files","tool":"search","id":"a","status":"inProgress"}}}
            {"method":"item/completed","params":{"threadId":"demo","turnId":"1","item":{"type":"mcpToolCall","server":"files","tool":"search","id":"a","status":"completed","durationMs":120}}}
            {"method":"item/completed","params":{"threadId":"demo","turnId":"1","item":{"type":"mcpToolCall","server":"files","tool":"read","id":"b","status":"failed","durationMs":30}}}
            """)
        }
        if toolID == "desktop.calculate_flow" { model.form?.edit("timeout_ms", value: "5000") }
        if id == "flow-collect" {
            model.form?.edit("inputs", value: mixedRows)
            model.form?.edit("continue_on_error", value: "true")
        }
        await model.evaluate()
        if toolID == "desktop.calculate_flow" { await model.runPlannedFlow() }
        if toolID == "storage_report" {
            if id == "storage-category" { await model.selectStorageCategory("") }
            model.pinStorage()
            model.form?.edit("data", value: "83886080\t影片/訪談.mov\n33554432\t影片/剪輯/開場.mov\n104857600\t相片/旅行.jpg\n16777216\t下載/素材.zip\n2097152\t封面.png")
            await model.evaluate()
            precondition(model.output?.report?.storage?.peakChange == 40 * 1048576)
            if id == "storage-category" {
                await model.selectStorageCategory("documents")
                precondition(model.output?.report?.rows.count == 2 && model.output?.report?.storage?.total == 0)
                await model.selectStorageCategory("")
                precondition(model.output?.report?.rows.count == 4)
            }
        }
        let suite = UUID().uuidString
        let preferences = UserDefaults(suiteName: suite)!
        defer { preferences.removePersistentDomain(forName: suite) }
        preferences.set("zh-Hant", forKey: "appLanguage")
        preferences.set(args.count > 4 ? args[4] : "bright", forKey: "appPalette")
        let content = Group {
            if isComparison {
                LocalFolderComparison(model: folderComparison)
                    .environment(\.locale, Locale(identifier: "zh-Hant"))
                    .defaultAppStorage(preferences)
            } else if isDisk {
                LocalDiskUsage(model: disk)
                    .environment(\.locale, Locale(identifier: "zh-Hant"))
                    .defaultAppStorage(preferences)
            } else if id == "package-info" {
                LocalPackageDetails(info: info)
                    .background(.background)
                    .environment(\.locale, Locale(identifier: "zh-Hant"))
                    .environment(\.colorScheme, args.count > 4 && args[4] == "dark" ? .dark : .light)
            } else if isDuplicates {
                LocalDuplicateFiles(model: duplicateModel)
                    .environment(\.locale, Locale(identifier: "zh-Hant"))
                    .defaultAppStorage(preferences)
            } else {
                LocalToolsWindow(model: model, catalogQuery: args.count > 6 ? args[6] : nil)
                    .defaultAppStorage(preferences)
            }
        }
        let view = NSHostingView(rootView: content)
        let height = args.count > 5 ? min(1600, max(480, Int(args[5]) ?? 680)) : 680
        let frame = id == "package-info" || isDisk ? CGRect(origin: .zero, size: view.fittingSize)
            : isDuplicates || isComparison ? CGRect(origin: .zero, size: view.fittingSize)
            : CGRect(x: 0, y: 0, width: 960, height: CGFloat(height))
        let window = NSWindow(contentRect: frame, styleMask: [.borderless], backing: .buffered, defer: false)
        window.contentView = view
        window.setContentSize(frame.size)
        window.setFrameOrigin(NSPoint(x: -9000, y: -9000))
        window.orderFrontRegardless()
        try await Task.sleep(for: .milliseconds(550))
        if args.count > 6 {
            for _ in 0..<100 where model.catalogResult?.query != args[6] {
                try await Task.sleep(for: .milliseconds(50))
            }
            precondition(model.catalogResult?.query == args[6] && model.catalogResult?.failure == nil)
            precondition(model.catalogResult?.matches.isEmpty == false)
            try await Task.sleep(for: .milliseconds(120))
        }
        view.layoutSubtreeIfNeeded()
        let image = view.bitmapImageRepForCachingDisplay(in: view.bounds)!
        view.cacheDisplay(in: view.bounds, to: image)
        try image.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: args[2]))
        print("已繪製 \(image.pixelsWide) × \(image.pixelsHigh)")
        if id == "flow-prices" || id == "flow-table" {
            func findTable(_ view: NSView) -> NSTextView? {
                if view.identifier?.rawValue == "local-table-text" { return view as? NSTextView }
                for child in view.subviews {
                    if let found = findTable(child) { return found }
                }
                return nil
            }
            guard let editor = findTable(view) else { preconditionFailure("找不到表格編輯區") }
            precondition(editor.defaultParagraphStyle?.defaultTabInterval == 112)
            precondition(!editor.isAutomaticQuoteSubstitutionEnabled && !editor.isAutomaticDashSubstitutionEnabled)
            precondition(editor.string == model.form?.flowTable?.text)
            let sample = "編號\t備註\n001\t\"保留--原文\""
            editor.insertText(sample, replacementRange: NSRange(location: 0, length: (editor.string as NSString).length))
            precondition(model.form?.flowTable?.text == sample)
            print("表格編輯、引號與定位字元保留通過")
        }
        window.orderOut(nil)
    }
}
