#if os(macOS)
import SwiftUI

// 摘要與表格都讀取工具結果。精度、金額和日期保留計算引擎輸出的原值。
struct LocalToolReport {
    struct Layout {
        let summary: [String]
        let rows: String
        let columns: [String]
        init(_ summary: String, _ rows: String = "", _ columns: String = "") {
            self.summary = summary.split(separator: " ").map(String.init)
            self.rows = rows
            self.columns = columns.split(separator: " ").map(String.init)
        }
    }

    static let layouts: [String: Layout] = [
        "env_compare": .init("summary.total summary.review summary.missing summary.extra summary.changed summary.duplicates summary.empty matched",
                             "items", "name status base_lines target_lines"),
        "table_profile": .init("valid summary.rows summary.columns summary.blank summary.duplicate summary.invalid_rows issue_count range_count",
                               "items", "column name distinct blank duplicate invalid wrong_type first_rows"),
        "table_stack": .init("summary.sources summary.total summary.kept summary.columns summary.duplicates summary.filled", "items"),
        "trace_report": .init("summary.total summary.threads summary.span_us summary.busy_us summary.thread_us summary.slow summary.regressed summary.missing summary.ambiguous_threads summary.unpaired summary.ignored matched",
                              "items", "name category group track index depth start_us duration_us self_us parent"),
        "har_report": .init("summary.total summary.timed summary.failed summary.slow summary.ai summary.p95_ms summary.span_ms summary.regressed summary.missing matched",
                            "items", "endpoint method kind status start_ms ms timings.wait timings.receive body_bytes target"),
        "coverage_report": .init("summary.percent summary.minimum summary.covered summary.total summary.uncovered summary.regressed summary.gained summary.new_uncovered summary.missing summary.changed matched",
                                 "items", "path baseline_percent percent covered total uncovered regressed new_uncovered"),
        "test_stability": .init("summary.runs summary.total summary.unstable summary.streak summary.failed summary.regressed summary.recovered summary.missing summary.skipped summary.insufficient matched",
                                "items", "name suite class occurrence history switches streak failed executed failure_rate_bps"),
        "junit_report": .init("summary.total summary.passed summary.failed summary.errors summary.skipped summary.regressed summary.fixed summary.added summary.missing summary.slower matched",
                              "items", "name suite class before status change before_ms ms delta_ms message"),
        "schema_migration": .init("summary.total summary.before_passed summary.after_passed summary.regressed summary.accepted summary.passed summary.rejected matched",
                                  "items", "line status before.pointer before.keyword after.pointer after.keyword"),
        "output_check": .init("valid count example_count", "issues", "pointer keyword"),
        "output_eval": .init("summary.total summary.passed summary.pass_rate_bps summary.failed summary.missing_outputs matched comparison.baseline_passed comparison.regressions comparison.fixes",
                             "items", "id status issue.reason issue.rule baseline_issue.reason baseline_issue.rule"),
        "storage_report": .init("summary.count summary.bytes summary.largest_bytes excluded.count excluded.bytes groups", "items", "name kind count bytes largest_bytes"),
        "cashflow_report": .init("summary.income summary.expense summary.net", "items", "name count income expense net"),
        "budget_report": .init("summary.budget summary.actual summary.committed summary.remaining summary.over_count summary.over_amount",
                               "items", "name budget actual committed remaining utilization status"),
        "aging_report": .init("summary.billed summary.paid summary.outstanding summary.open_count summary.overdue summary.max_days_overdue",
                              "items", "name open_count earliest_due outstanding overdue max_days_overdue"),
        "reconcile_report": .init("summary.ledger_total summary.statement_total summary.difference summary.references summary.review summary.absolute_difference",
                                  "items", "reference ledger statement difference status"),
        "weighted_average": .init("average completed_percent target minimum maximum required_average", "items", "name weight score contribution"),
        "raid_capacity": .init("raw active_drives reserved", "levels", "level usable usable_tib redundancy"),
        "percentage_calc": .init("value unit digits"),
        "cron_preview": .init("matches after complete", "scheduleRows", "number run"),
        "cron_overlap": .init("matches after complete", "scheduleRows", "number run"),
        "cron_windows": .init("matches longest complete", "scheduleRows", "first second run overlap_minutes"),
        "meeting_windows": .init("participants minutes total", "items", "start latest_start available_minutes local"),
        "meeting_poll": .init("participants minimum ready", "items", "slot yes maybe no pending status"),
        "project_schedule": .init("days finish critical_count", "tasks", "name start finish slack"),
        "workday_calc": .init("calendar_days working_days days_off", "by_weekday", "weekday scheduled_days working_days days_off"),
        "timesheet_total": .init("duration work_minutes break_minutes", "shifts", "date start end break_minutes duration"),
        "print_plan": .init("pages sheets saved_sheets", "items"),
        "disk_allocation": .init("logical_bytes allocated_bytes slack_bytes", "items"),
        "expense_claim": .init("claimant project currency total company personal pending eligible advance due refund missing", "items", "date name amount payer receipt status"),
        "sales_quote": .init("customer reference currency subtotal discount net tax total", "items", "name quantity unit_price discount_rate discount amount"),
        "team_plan": .init("included excluded teams smallest largest seed", "items", "team row name tag"),
        "decision_matrix": .init("winner best_score leaders total eligible rejected", "items", "rank name score blocked points"),
        "shift_plan": .init("staffed_person_minutes short_minutes missing_person_minutes conflict_minutes", "items", "start end present missing rows conflicts"),
        "purchase_plan": .init("orders boxes order_units subtotal", "items", "supplier sku shortfall boxes order_units projected_units unit_price amount"),
        "restock": .init("shortfall boxes order_units", "items"),
        "compare_versions": .init("latest excluded", "items", "version relation"),
        "subscription_calendar": .init("annual_total subtotal groups", "items", "date name amount"),
        "energy_cost": .init("total.kwh total.standby_kwh total.cost", "items", "name quantity kwh cost"),
        "meal_plan": .init("meal_count ingredient_count buy_count taste_count unpriced subtotal total", "items",
                            "name unit required stock buy packs cost left meals"),
        "recipe_scale": .init("from to factor", "items", "name amount scaled unit"),
        "split_bill": .init("total", "people", "name paid owed balance"),
        "compare_unit_prices": .init("target unit basket.cost", "items", "name quantity price unit_price"),
        "trip_cost": .init("distance_km vehicle.total vehicle.per_km vehicle.energy vehicle.energy_cost fees"),
        "mail_merge": .init("total blank_rows", "items", "row text"),
        "table_mask": .init("rows removed masked aliases guarded"),
        "table_compare": .init("summary.added summary.changed summary.removed", "changes", "key kind fields before after"),
        "compare_lists": .init("both different duplicates", "items", "value counts"),
        "xml_inspect": .init("root elements attributes depth matches", "items", "path attributes children preview"),
        "batch_plan": .init("capacity reserve usable count complete", "batches", "items used remaining"),
        "url_inspect": .init("origin path", "parameters", "key value removed"),
        "log_query": .init("total matched counts.error hours.skipped hours.time_zone hours.utc_offset hours.unix_unit", "rows", "line level text"),
        "frame_report": .init("p50_us p95_us p99_us count over_budget longest_run"),
        "inference_report": .init("runs generated_tokens generation_tokens_per_second first_text_ms.p50 elapsed_ms.p50 elapsed_ms.p95 first_text_ms.p95 end_to_end_tokens_per_second checks.passed comparison.workload_verified",
                                   "checks.metrics", "metric actual limit passed"),
        "tool_profile": .init("stream.source stream.events total timed duration_sum_ms p95_ms partial", "tools",
                              "name total timed status_counts.failed status_counts.running status_counts.requested p50_ms p95_ms duration_sum_ms"),
        "usage_report": .init("input_tokens output_tokens total_tokens cached_tokens records cache_hit_ratio reasoning_tokens reasoning_ratio context.minimum_remaining",
                              "items", "model records total_tokens cache_hit_ratio reasoning_ratio context.minimum_remaining context.exceeded"),
        "desktop.calculate_flow": .init("completed ok dispatched")
    ]

    static let labels: [String: String] = [
        "model":"模型", "reasoning_tokens":"推理 Token", "reasoning_ratio":"推理占輸出",
        "context.minimum_remaining":"最小餘量", "context.exceeded":"超額索引",
        "root":"根元素", "elements":"元素總數", "attributes":"屬性數", "depth":"最大深度",
        "matches":"符合筆數", "children":"子元素數", "preview":"文字預覽", "capacity":"每批上限",
        "reserve":"每批預留", "used":"已使用", "remaining":"剩餘", "complete":"全部排入", "items":"項目",
        "average":"目前平均", "completed_percent":"已完成權重（%）", "target":"目標分數",
        "minimum":"最低分", "maximum":"最高分", "required_average":"待評所需平均",
        "name":"名稱", "weight":"權重", "score":"分數", "contribution":"貢獻分數",
        "raw":"原始容量", "active_drives":"參與顆數", "reserved":"預留容量", "level":"層級",
        "usable":"可用容量", "usable_tib":"可用 TiB", "redundancy":"備援容量",
        "value":"數值", "unit":"單位", "digits":"小數位數", "days":"天數", "finish":"完成日期",
        "critical_count":"關鍵工作數", "start":"開始", "slack":"寬裕天數", "weekday":"星期",
        "calendar_days":"日曆天數", "working_days":"工作日", "scheduled_days":"排班日", "days_off":"休假天數",
        "duration":"總工時", "work_minutes":"工作分鐘", "break_minutes":"休息分鐘", "date":"日期", "end":"結束",
        "pages":"頁數", "printed_sides":"印面數", "sheets":"紙張數", "saved_sheets":"節省張數",
        "logical_bytes":"原始位元組", "allocated_bytes":"配置位元組", "slack_bytes":"未用位元組", "files":"檔案數",
        "shortfall":"缺口", "boxes":"箱數", "order_units":"採購件數", "projected_units":"預計庫存",
        "latest":"最新版本", "excluded":"已排除", "version":"版本", "relation":"比較結果",
        "total.kwh":"總用電量（度）", "total.standby_kwh":"待機用電（度）", "total.cost":"預估電費",
        "quantity":"數量", "kwh":"度數", "cost":"費用", "from":"原始份數", "to":"目標份數",
        "factor":"倍數", "amount":"用量", "scaled":"換算後", "total":"合計", "paid":"已付金額",
        "owed":"應付金額", "balance":"應收差額", "basket.cost":"採購金額", "price":"價格", "unit_price":"單價",
        "distance_km":"公里數", "vehicle.total":"總旅費", "vehicle.per_km":"每公里費用", "vehicle.energy":"能源用量",
        "vehicle.energy_cost":"能源費用", "fees":"其他費用", "blank_rows":"空白列數", "row":"列號", "text":"內容",
        "summary.added":"新增", "summary.changed":"變更", "summary.removed":"移除", "key":"識別欄",
        "kind":"類型", "fields":"欄位", "before":"變更前", "after":"變更後", "both":"兩邊都有",
        "different":"次數不同", "duplicates":"重複項目", "counts":"出現次數", "origin":"來源", "path":"路徑",
        "hours.skipped":"時間不明", "hours.unix_unit":"Unix 時間戳", "hours.time_zone":"地區時區 (IANA)", "hours.utc_offset":"目標偏移 (±HH:MM)",
        "matched":"符合筆數", "counts.error":"錯誤筆數", "line":"行號", "count":"樣本數", "over_budget":"超時畫格",
        "longest_run":"最長連續超時", "p50_us":"P50 (µs)", "p95_us":"P95 (µs)", "p99_us":"P99 (µs)",
        "runs":"測試次數", "generated_tokens":"生成 Token", "generation_tokens_per_second":"Token/s",
        "first_text_ms.p50":"首字 P50 (ms)", "elapsed_ms.p50":"總計 P50 (ms)", "elapsed_ms.p95":"總計 P95 (ms)",
        "duration_sum_ms":"總耗時（ms）", "p50_ms":"P50 (ms)", "p95_ms":"P95 (ms)",
        "input_tokens":"輸入 Token", "output_tokens":"輸出 Token", "cached_tokens":"快取 Token",
        "total_tokens":"總 Token", "records":"紀錄數", "cache_hit_ratio":"快取命中率",
        "completed":"已完成步驟", "ok":"成功", "dispatched":"已派送"
    ]

    struct Capacity: Identifiable {
        let id: Int
        let usable: String
        let tib: String
        let segments: [Double]
    }

    let summary: [(String, String)]
    let header: [String]
    let rows: [[String]]
    let truncated: Bool
    let levels: [Capacity]
    let unit: String
    let showPayload: Bool
    let planned: Bool
    let failuresOnly: Bool
    let allRowsPassed: Bool
    let pageSize: Int?
    let nextOffset: Int?
    let nextScheduleTime: String?
    let oversized: [String]
    let exceeded: [Int]
    private let textColumns: Set<Int>
    let fullSummary: Bool
    struct Storage {
        let byCategory: Bool
        let category: String?
        let scope: String?
        let total: Double
        let peakChange: Double?
        var parent: String {
            guard var path = scope, path != "/" else { return "" }
            while path.hasSuffix("/") { path.removeLast() }
            guard let slash = path.lastIndex(of: "/") else { return "" }
            return slash == path.startIndex ? "/" : String(path[..<slash])
        }
        func child(_ name: String) -> String {
            guard let path = scope, !path.isEmpty else { return name }
            return path + (path.hasSuffix("/") ? "" : "/") + name
        }
        static func size(_ raw: String, signed: Bool = false) -> String {
            let prefix = signed && !raw.hasPrefix("-") && raw != "0" ? "+" : ""
            guard var n = Double(raw), abs(n) >= 1024 else { return prefix + raw + " B" }
            for unit in ["KiB","MiB","GiB","TiB","PiB","EiB"] {
                n /= 1024
                if abs(n) < 1024 || unit == "EiB" { return prefix + String(format: "%.2f ", n) + unit }
            }
            return raw + " B"
        }
    }
    let storage: Storage?
    struct Period: Identifiable {
        let id: String
        let label: String
        let outstanding: String
        let share: Double
    }
    let periods: [Period]
    struct LogHour: Identifiable {
        let id: Int
        let count: Int
    }
    let logHours: [LogHour]
    let monthlyTotals: [String]
    let selectedMonth: Int?
    private static let accounts: [String: String] = [
        "income":"收入", "expense":"支出", "net":"淨額", "count":"筆數", "budget":"預算", "actual":"實支",
        "committed":"已承諾未付", "remaining":"餘額", "utilization":"使用率 (%)", "over_count":"超支項目",
        "over_amount":"超支合計", "status":"狀態", "billed":"原額", "paid":"已結清額",
        "outstanding":"未結清額", "open_count":"未結清筆數", "overdue":"逾期金額", "max_days_overdue":"最長逾期天數",
        "earliest_due":"最早到期日", "invoice":"單號", "reference":"單號",
        "ledger_total":"帳本合計", "statement_total":"對帳單合計", "difference":"差額",
        "references":"單號數", "review":"待核對", "absolute_difference":"絕對差額合計",
        "ledger":"帳本", "statement":"對帳單", "amount":"金額", "matched_pairs":"配對筆數",
        "ledger_unmatched":"帳本未配對", "statement_unmatched":"對帳單未配對",
        "ledger_row":"帳本列號", "statement_row":"對帳單列號"
    ]
    let localizedColumns: Set<Int>
    // 採買清單的五欄貼上格式。為清單識別碼與版本預留空間。
    private(set) var shoppingBatches: [String] = []
    private static func shoppingTables(_ items: [[String: Any]]) -> [String] {
        func cell(_ value: String) -> String {
            value.first.map { "=+-@".contains($0) } == true ? "'" + value : value
        }
        var batches = [String](), lines = [String](), size = 0
        for item in items {
            guard let name = item["name"] as? String, let count = item["quantity"] as? Int,
                  let unit = item["unit"] as? String, let price = item["price"] as? String,
                  let note = item["note"] as? String, let bytes = try? JSONSerialization.data(withJSONObject: item).count else { return [] }
            if !lines.isEmpty && (lines.count == 24 || size + bytes > 3500) {
                batches.append(lines.joined(separator: "\n"))
                lines = []
                size = 0
            }
            lines.append([cell(name), String(count), cell(unit), price, cell(note)].joined(separator: "\t"))
            size += bytes + 1
        }
        if !lines.isEmpty { batches.append(lines.joined(separator: "\n")) }
        return batches
    }
    let inferredSchema: String?
    let schemaTruncated: Bool
    let canSetBaseline: Bool
    let reasonCounts: [(String, Int)]
    private(set) var failedRows: [Int] = []

    init?(_ id: String, object source: [String: Any]) {
        var object = source
        if id == "meal_plan", let purchases = source["shopping"] as? [[String: Any]] {
            shoppingBatches = Self.shoppingTables(purchases)
        }
        if id == "log_query", let hours = source["hours"] as? [String: Any],
           let bins = hours["bins"] as? [[String: Int]], bins.count == 24 {
            logHours = bins.enumerated().map { LogHour(id: $0.offset, count: $0.element["count"] ?? 0) }
        } else { logHours = [] }
        planned = id == "desktop.calculate_flow" && source["plan"] is [[String: Any]]
        failuresOnly = id == "desktop.calculate_flow" && (source["batch"] as? [String: Any])?["failures_only"] as? Bool == true
        allRowsPassed = failuresOnly && source["plan"] == nil && source["ok"] as? Bool == true
        if id == "storage_report", let summary = source["summary"] as? [String: Any],
           let total = Double(summary["bytes"] as? String ?? "") {
            storage = Storage(byCategory: source["group"] as? String == "category",
                              category: source["category"] as? String,
                              scope: source["scope"] as? String, total: total,
                              peakChange: Double(summary["max_abs_delta_bytes"] as? String ?? ""))
        } else { storage = nil }
        schemaTruncated = id == "output_check" && source["truncated"] as? Bool == true
        canSetBaseline = id == "output_eval" && (source["summary"] as? [String: Any])?["missing_outputs"] as? Int == 0
        reasonCounts = (source["reason_counts"] as? [String: Int] ?? [:]).sorted { $0.key < $1.key }
        if id == "output_check", let schema = source["inferred_schema"],
           let data = try? JSONSerialization.data(withJSONObject: schema, options: [.sortedKeys, .withoutEscapingSlashes, .fragmentsAllowed]) {
            inferredSchema = String(decoding: data, as: UTF8.self)
        } else { inferredSchema = nil }
        let schedule = LocalSchedule(rawValue: id)
        nextScheduleTime = schedule != nil && source["complete"] as? Bool == true
            ? (source["runs"] as? [String])?.last : nil
        if let schedule, let runs = source["runs"] as? [String] {
            let conflicts = source["conflicts"] as? [[String: Any]] ?? []
            guard schedule != .windows || conflicts.count == runs.count else { return nil }
            object["matches"] = runs.count
            object["longest"] = conflicts.compactMap { $0["overlap_minutes"] as? Int }.max()
            object["scheduleRows"] = runs.enumerated().map { index, time -> [String: Any] in
                var row = schedule == .windows ? conflicts[index] : [:]
                row["number"] = index + 1
                row["run"] = time
                return row
            }
        }
        guard let base = Self.layouts[id] else { return nil }
        let accounting = ["subscription_calendar","budget_report","aging_report","cashflow_report","reconcile_report"].contains(id)
        fullSummary = accounting && object["summary"] != nil && id != "cashflow_report"
        var layout = id == "xml_inspect" && object["path"] != nil
            ? Layout("root elements attributes depth path namespace", "properties", "name value namespace") : base
        if id == "tool_profile", object["format"] as? String == "agenticos.tool-comparison.v1" {
            let column = ["duration":"duration_sum_ms", "p95":"p95_ms", "calls":"total", "failures":"failed"][object["rank_by"] as? String ?? ""] ?? "duration_sum_ms"
            layout = Layout("both current_only baseline_only baseline.total current.total delta.failed delta.p95_ms partial",
                            "tools", "name presence baseline.\(column) current.\(column) delta.\(column) baseline.timed current.timed")
        }
        if id == "table_profile", let view = object["view"] as? String {
            let fields = base.summary.joined(separator: " ")
            switch view {
            case "issues": layout = Layout(fields, "items", "row column name required_missing duplicate_of expected_kind")
            case "ranges": layout = Layout(fields, "items", "first_row last_row rows")
            case "summary": layout = Layout(fields)
            default: break
            }
        }
        if id == "usage_report", source["preflight"] != nil {
            let fields = "preflight.checked preflight.underestimated preflight.overestimated preflight.delta preflight.max_absolute_delta "
            let summary = fields + base.summary.joined(separator: " ")
            if source["comparison_rows"] != nil {
                layout = Layout(summary, "comparison_rows", "record_index expected_input actual_input preflight.delta")
            } else {
                layout = Layout(summary, "items", "model preflight.checked preflight.estimated preflight.actual preflight.delta preflight.underestimated preflight.overestimated context.minimum_remaining context.exceeded")
            }
        } else if id == "storage_report", storage?.peakChange != nil {
            layout = Layout("summary.baseline_bytes summary.bytes summary.delta_bytes summary.added_groups summary.removed_groups summary.changed_groups baseline_excluded.count excluded.count",
                            "items", "name kind baseline_count count baseline_bytes bytes delta_bytes")
        } else if planned {
            let shared = (source["batch"] as? [String: Any])?["shared"] as? Bool == true
            layout = Layout("batch.rows planned max_calls completed", "plan",
                            "index tool depends_on deferred max_calls" + (shared ? " shared" : ""))
        } else if id == "desktop.calculate_flow", object["error"] as? String == "batch_rows_failed",
                  let results = source["result"] as? [[String: Any]] {
            failedRows = results.compactMap { $0["error"] == nil ? nil : $0["index"] as? Int }
            // 首筆可能失敗，不應因此隱藏其餘成功資料的識別碼。
            var columns = [failuresOnly ? "row_number" : "index"]
            if results.contains(where: { $0["id"] != nil }) { columns.append("id") }
            if !failuresOnly { columns.append("result") }
            columns += ["error", failuresOnly ? "step_number" : "failed_index"]
            if results.contains(where: { $0["stopped"] != nil }) { columns.append("stopped.stage") }
            layout = Layout("batch.rows batch.completed batch.failed", "result", columns.joined(separator: " "))
        } else if id == "desktop.calculate_flow", object["ok"] as? Bool == false {
            layout = Layout("failed_row failed_index error stopped.stage batch.completed diagnostic.argument_issues.missing")
        } else if id == "desktop.calculate_flow", object["batch"] != nil,
                  let results = source["result"] as? [[String: Any]] {
            let hasID = results.first?["id"] != nil
            layout = failuresOnly ? Layout("batch.rows batch.completed batch.failed") :
                Layout("batch.completed completed", "result", hasID ? "index id result" : "index result")
        } else if id == "desktop.calculate_flow", let stats = source["profile"] as? [[String: Any]],
                  let bytes = source["result_bytes"] as? [Int], stats.count == bytes.count {
            object["timings"] = stats.enumerated().map { index, stat in
                stat.merging(["index":index, "bytes":bytes[index]]) { _, new in new }
            }
            layout = Layout("completed ok", "timings", "index calls elapsed_us bytes")
        } else if id == "reconcile_report", object["detail"] != nil {
            layout = Layout("detail.ledger_total detail.statement_total detail.difference detail.matched_pairs detail.ledger_unmatched detail.statement_unmatched",
                            "items", "amount ledger_row statement_row")
        } else if id == "aging_report", object["group"] as? String == "invoice" {
            layout = Layout(base.summary.joined(separator: " "), "items", "name invoice earliest_due outstanding overdue max_days_overdue")
        }
        monthlyTotals = id == "subscription_calendar" ?
            (object["months"] as? [[String: Any]] ?? []).compactMap { $0["amount"] as? String } : []
        selectedMonth = object["month"] as? Int
        pageSize = object["page_size"] as? Int
        nextOffset = object["next_offset"] as? Int
        let context = object["context"] as? [String: Any]
        exceeded = context?["exceeded"] as? [Int] ?? []
        func itemLabel(_ item: [String: Any]) -> String? {
            guard let name = item["name"] as? String, let size = item["size"] as? NSNumber else { return nil }
            return name + " (" + size.stringValue + ")"
        }
        oversized = (object["oversized"] as? [[String: Any]] ?? []).compactMap(itemLabel)
        let storageUnit = object["unit"] as? String ?? ""
        unit = storageUnit
        if id == "usage_report", source["cost"] != nil {
            let fields = "cost.minimum cost.maximum cost.priced cost.budget cost.status cost.unpriced cost.unknown_cache "
            let extra = layout.rows == "items" ? " cost.minimum cost.maximum" : ""
            layout = Layout(fields + layout.summary.joined(separator: " "), layout.rows,
                            layout.columns.joined(separator: " ") + extra)
        }
        if id == "usage_report", source["stream"] != nil {
            let keys = ["cost.unpriced":"cost.unpriced_count", "cost.unknown_cache":"cost.unknown_cache_count",
                        "context.exceeded":"context.exceeded_count"]
            let fields = layout.summary.map { keys[$0] ?? $0 } + ["stream.events", "stream.skipped", "stream.duplicates", "stream.failed_turns", "context.exceeded_count"]
            layout = Layout(fields.joined(separator: " "), layout.rows,
                            layout.columns.map { keys[$0] ?? $0 }.joined(separator: " "))
        }
        func label(_ key: String) -> String {
            if id == "desktop.calculate_flow" {
                return ["planned":"檢查步數", "max_calls":"呼叫上限", "timeout_ms":"流程時限（毫秒）", "index":"索引", "tool":"工具名稱",
                        "batch.rows":"資料筆數", "batch.completed":"已完成筆數", "batch.failed":"失敗筆數", "failed_row":"失敗資料索引",
                        "id":"識別碼", "result":"結果", "row_number":"資料筆次", "step_number":"失敗步驟",
                        "depends_on":"依賴步驟", "deferred":"待驗參數", "shared":"共用設定", "failed_index":"失敗索引",
                        "error":"錯誤代碼", "stopped.stage":"失敗階段", "diagnostic.argument_issues.missing":"缺少參數",
                        "calls":"呼叫次數", "elapsed_us":"耗時（微秒）", "bytes":"結果位元組"][key] ?? Self.labels[key] ?? key
            }
            if id == "storage_report" {
                return ["summary.count":"檔案數","summary.bytes":"合計大小","summary.largest_bytes":"最大檔案",
                        "summary.baseline_bytes":"基準容量","summary.delta_bytes":"淨增減",
                        "summary.added_groups":"新增組數","summary.removed_groups":"移除組數","summary.changed_groups":"容量或筆數變動",
                        "baseline_excluded.count":"基準排除筆數","baseline_count":"基準檔案數",
                        "baseline_bytes":"基準位元組","delta_bytes":"增減位元組",
                        "excluded.count":"已排除檔案數","excluded.bytes":"排除容量","groups":"分組數",
                        "name":"名稱","kind":"類型","count":"檔案數","bytes":"位元組","largest_bytes":"最大檔案位元組"][key] ?? key
            }
            if id == "env_compare" {
                return ["summary.total":"變數數量", "summary.review":"待檢查", "summary.missing":"缺少",
                        "summary.extra":"多出", "summary.changed":"值不同", "summary.duplicates":"重複定義",
                        "summary.empty":"目標空值", "matched":"符合篩選", "name":"變數", "status":"狀態",
                        "base_lines":"基準行號", "target_lines":"目標行號"][key] ?? key
            }
            if id == "table_profile" {
                return ["valid":"通過檢查","summary.rows":"資料列","summary.columns":"欄數","summary.blank":"空白格",
                        "summary.duplicate":"重複格","summary.invalid_rows":"問題列","issue_count":"違規格","range_count":"區間數",
                        "column":"欄號","name":"欄名","distinct":"相異值","blank":"空白格","duplicate":"重複格","invalid":"違規格",
                        "wrong_type":"格式錯誤","first_rows":"問題列號","row":"資料列","required_missing":"必填未填",
                        "duplicate_of":"首次出現列","expected_kind":"應有格式","first_row":"起始列","last_row":"結束列","rows":"列數"][key] ?? key
            }
            if id == "table_stack" {
                return ["summary.sources":"來源表格","summary.total":"原始筆數","summary.kept":"保留筆數",
                        "summary.columns":"輸出欄數","summary.duplicates":"重複列","summary.filled":"補空格數"][key] ?? key
            }
            if id == "trace_report" {
                let field = key.hasPrefix("summary.") ? String(key.dropFirst(8)) : key
                return ["total":"事件數","threads":"執行緒數","span_us":"時間跨度（微秒）","busy_us":"活動微秒","thread_us":"執行緒合計微秒",
                        "slow":"長事件","regressed":"P95 變慢","missing":"本次缺少","unpaired":"未配對","ambiguous_threads":"有交錯的執行緒",
                        "ignored":"已略過","matched":"符合篩選","name":"事件名稱","category":"分類","group":"群組","track":"執行緒","index":"序號",
                        "depth":"深度","start_us":"起始微秒","duration_us":"耗時微秒","self_us":"自身微秒","parent":"父事件",
                        "p95_us":"本次 P95 微秒","baseline_total":"基準筆數","baseline_p95_us":"基準 P95 微秒","delta_us":"增減微秒",
                        "pid":"PID","tid":"TID","ambiguous":"有交錯"][field] ?? key
            }
            if id == "har_report" {
                return ["summary.total":"請求數","summary.timed":"有計時","summary.failed":"失敗","summary.slow":"慢請求","summary.ai":"AI 與 MCP",
                        "summary.regressed":"P95 變慢","summary.missing":"缺少端點","summary.p95_ms":"P95 毫秒","summary.span_ms":"時間跨度（毫秒）",
                        "endpoint":"端點","method":"方法","kind":"類型","status":"狀態","start_ms":"開始毫秒","ms":"耗時毫秒","timings.wait":"等待毫秒",
                        "timings.receive":"接收毫秒","body_bytes":"回應本文位元組","target":"主機與路徑","matched":"符合篩選","total":"筆數","failed":"失敗",
                        "p95_ms":"本次 P95 毫秒","baseline_total":"基準筆數","baseline_p95_ms":"基準 P95 毫秒","delta_ms":"增減毫秒"][key] ?? key
            }
            if id == "coverage_report" {
                let short = key.hasPrefix("summary.") ? String(key.dropFirst(8)) : key
                return ["percent":"行覆蓋率（%）","minimum":"門檻（%）","baseline_percent":"基準（%）","total":"計入行數",
                        "covered":"已覆蓋","uncovered":"未覆蓋","regressed":"失去覆蓋","gained":"恢復覆蓋","new_uncovered":"新增未覆蓋",
                        "missing":"本次缺少","changed":"內容變更","path":"來源路徑","line":"行號","before_hits":"基準次數",
                        "hits":"本次次數","change":"變化","matched":"符合篩選"][short] ?? key
            }
            if id == "test_stability" {
                return ["summary.runs":"輪數","summary.total":"案例數","summary.unstable":"反覆變化","summary.streak":"連續失敗",
                        "summary.failed":"本次失敗","summary.regressed":"新失敗","summary.recovered":"恢復通過","summary.missing":"本次缺少",
                        "summary.skipped":"本次略過","summary.insufficient":"有效結果不足兩輪","matched":"符合篩選",
                        "name":"案例","suite":"套件","class":"類別","occurrence":"同名序號","history":"由舊到新","switches":"切換次數",
                        "streak":"目前連敗","failed":"失敗輪數","executed":"實測輪數","failure_rate_bps":"失敗率"][key] ?? key
            }
            if id == "junit_report" {
                return ["summary.total":"案例數", "summary.passed":"通過", "summary.failed":"失敗", "summary.errors":"其中錯誤",
                        "summary.skipped":"略過", "summary.regressed":"新失敗", "summary.fixed":"已修復", "summary.added":"新增",
                        "summary.missing":"缺少", "summary.slower":"變慢", "matched":"符合篩選", "name":"案例", "suite":"套件",
                        "class":"類別", "before":"基準", "status":"本次", "change":"變化", "before_ms":"基準毫秒",
                        "ms":"本次毫秒", "delta_ms":"耗時差", "message":"診斷訊息"][key] ?? key
            }
            if id == "schema_migration" {
                return ["summary.total":"樣本數", "summary.before_passed":"原通過數", "summary.after_passed":"現通過數",
                        "summary.regressed":"新拒絕", "summary.accepted":"新通過", "summary.passed":"皆通過",
                        "summary.rejected":"皆拒絕", "matched":"符合篩選", "line":"行號", "status":"狀態",
                        "before.pointer":"原路徑", "before.keyword":"原規則", "after.pointer":"新路徑", "after.keyword":"新規則"][key] ?? key
            }
            if id == "output_eval" || id == "output_check" {
                return ["valid":"符合規格", "count":"問題數", "example_count":"參考樣本數", "pointer":"JSON 路徑",
                        "keyword":"規格關鍵字", "summary.total":"案例數", "summary.passed":"通過",
                        "summary.pass_rate_bps":"通過率", "summary.failed":"未通過", "summary.missing_outputs":"缺少整筆輸出",
                        "matched":"符合篩選", "comparison.baseline_passed":"基準通過數", "comparison.regressions":"退步",
                        "comparison.fixes":"修復", "id":"案例 ID", "status":"狀態", "issue.reason":"本次問題",
                        "issue.rule":"本次條件", "baseline_issue.rule":"基準條件", "baseline_issue.reason":"基準問題"][key] ?? key
            }
            if id == "expense_claim" {
                return ["claimant":"申請人","project":"專案","currency":"幣別","total":"費用總額","company":"公司已付",
                        "personal":"個人代墊","pending":"待補代墊款","eligible":"可核銷","advance":"預支款","due":"應補給個人",
                        "refund":"應繳回公司","missing":"缺憑證筆數","date":"日期","name":"用途","amount":"金額",
                        "payer":"付款人","receipt":"憑證編號","status":"狀態"][key] ?? key
            }
            if id == "sales_quote" {
                return ["customer":"客戶","reference":"報價編號","currency":"幣別","subtotal":"原價合計","discount":"折扣金額",
                        "net":"未稅額","tax":"稅額","total":"含稅總價","name":"品項","quantity":"數量",
                        "unit_price":"單價","discount_rate":"減價 %","amount":"折後金額"][key] ?? key
            }
            if id == "team_plan" {
                return ["included":"出席","excluded":"缺席","teams":"組數","smallest":"最少組員","largest":"最多組員",
                        "seed":"洗牌編號","team":"組別","row":"原行號","name":"姓名","tag":"類別"][key] ?? key
            }
            if id == "decision_matrix" {
                return ["winner":"首選方案", "best_score":"最高合格分數", "leaders":"並列第一人數",
                        "total":"方案數", "eligible":"合格數", "rejected":"未達標數", "rank":"名次",
                        "name":"方案", "score":"總分", "blocked":"未達標指標", "points":"各指標加權得分"][key] ?? key
            }
            if id == "shift_plan" {
                return ["staffed_person_minutes":"值班人分", "short_minutes":"缺人分鐘", "missing_person_minutes":"尚缺人分",
                        "conflict_minutes":"重疊分鐘", "start":"開始", "end":"結束", "present":"人數", "missing":"缺額",
                        "rows":"當班行號", "conflicts":"重疊行號"][key] ?? key
            }
            if id == "purchase_plan" {
                return ["orders":"需採購品項","boxes":"箱數","order_units":"採購件數","subtotal":"預估金額",
                        "supplier":"供應商","sku":"品號","shortfall":"缺口","projected_units":"到貨可用",
                        "unit_price":"單價","amount":"金額"][key] ?? key
            }
            if id == "subscription_calendar" {
                return ["annual_total":"全年合計", "subtotal":"所選期間合計", "groups":"扣款筆數",
                        "date":"扣款日", "name":"服務名稱", "amount":"金額"][key] ?? key
            }
            if accounting {
                if key == "name" {
                    if id == "aging_report" { return "往來對象" }
                    if id == "budget_report" { return "項目名稱" }
                    return object["group"] as? String == "month" ? "月份" : "分類"
                }
                return Self.accounts[String(key.split(separator: ".").last!)] ?? key
            }
            if let schedule {
                return ["matches":"符合筆數", "complete":"已取得指定筆數", "after":"基準時間",
                        "longest":"最長重疊（分鐘）", "number":"序號",
                        "run":schedule == .windows ? "重疊起點" : "啟動時刻",
                        "first":"A 啟動", "second":"B 啟動", "overlap_minutes":"重疊分鐘"][key] ?? key
            }
            if id == "inference_report" {
                let titles = ["previous":"基準", "change":"變化 (%)", "metric":"檢查項目", "actual":"實測", "limit":"門檻", "passed":"達標",
                              "checks.passed":"全部達標", "first_text_ms.p95":"首字 P95 (ms)",
                              "end_to_end_tokens_per_second":"端到端 Token/s",
                              "comparison.workload_verified":"負載已核對"]
                return titles[key] ?? Self.labels[key] ?? key
            }
            if id == "table_mask" {
                return ["rows":"資料列數","removed":"移除欄數","masked":"遮蔽格數","aliases":"不同代號數","guarded":"文字前綴格數"][key] ?? key
            }
            if id == "meeting_windows" {
                return ["participants":"成員人數", "minutes":"會議分鐘", "total":"共同時段數", "start":"最早開始（UTC）",
                        "latest_start":"最晚開始（UTC）", "available_minutes":"重疊分鐘", "local":"各地開始時間"][key] ?? key
            }
            if id == "meeting_poll" {
                return ["participants":"成員人數", "minimum":"最低人數", "ready":"可行時段", "slot":"候選時段",
                        "yes":"可出席", "maybe":"待定", "no":"不可出席", "pending":"未回覆", "status":"狀態"][key] ?? key
            }
            if id == "usage_report" {
                return ["stream.events":"事件數", "stream.skipped":"略過事件", "stream.duplicates":"重複快照", "stream.failed_turns":"略過的失敗回合",
                        "cost.unpriced_count":"缺費率筆數", "cost.unknown_cache_count":"快取待確認筆數",
                        "context.exceeded_count":"超額筆數", "cost.minimum":"費用下限", "cost.maximum":"費用上限", "cost.priced":"計價筆數",
                        "cost.budget":"總預算", "cost.status":"預算判定", "cost.unpriced":"缺費率筆數",
                        "cost.unknown_cache":"快取待確認筆數", "preflight.checked":"核對筆數", "preflight.underestimated":"低估筆數",
                        "preflight.overestimated":"高估筆數", "preflight.delta":"實際減預檢",
                        "preflight.max_absolute_delta":"最大絕對差額", "record_index":"紀錄索引",
                        "expected_input":"預檢輸入", "actual_input":"實際輸入",
                        "preflight.estimated":"預檢", "preflight.actual":"實際"][key] ?? Self.labels[key] ?? key
            }
            if id == "meal_plan" {
                return ["meal_count":"餐數", "ingredient_count":"食材種類", "buy_count":"需採買", "taste_count":"含適量",
                        "subtotal":"已計價小計", "total":"採買總額", "unpriced":"尚未計價", "name":"食材",
                        "unit":"單位", "stock":"庫存", "required":"總用量", "buy":"缺額", "packs":"包數",
                        "cost":"採買金額", "left":"備料後剩餘", "meals":"使用餐點"][key] ?? key
            }
            if id == "tool_profile" {
                let parts = key.split(separator: ".").map(String.init)
                if parts.count == 2, let period = ["baseline":"基準", "current":"本次", "delta":"增減"][parts[0]],
                   let metric = ["total":"呼叫數", "timed":"計時筆數", "failed":"失敗數", "p95_ms":"P95 (ms)", "duration_sum_ms":"累計 (ms)"][parts[1]] {
                    return period + " · " + metric
                }
                return ["presence":"出現範圍", "both":"兩組皆有", "current_only":"僅本次", "baseline_only":"僅基準",
                        "stream.source":"串流來源", "stream.events":"事件數", "total":"呼叫次數", "timed":"已計時",
                        "status_counts.failed":"失敗", "status_counts.running":"未完成", "status_counts.requested":"僅要求",
                        "partial":"部分紀錄", "name":"工具", "duration_sum_ms":"累計耗時 (ms)", "p95_ms":"P95 (ms)",
                        "p50_ms":"中位數 (ms)"][key] ?? key
            }
            if id == "batch_plan" && key == "count" { return "批次數" }
            if key == "namespace" { return "命名空間" }
            if id == "compare_unit_prices" && key == "target" { return "需求量" }
            if id == "url_inspect" && key == "removed" { return "已移除" }
            return Self.labels[key] ?? key
        }
        func display(_ value: Any?) -> String? {
            if let text = value as? String { return text }
            if let values = value as? [String] { return values.joined(separator: " · ") }
            if let values = value as? [Int] { return values.map(String.init).joined(separator: " · ") }
            guard let number = value as? NSNumber else { return nil }
            if CFGetTypeID(number) == CFBooleanGetTypeID() { return number.boolValue ? "✓" : "✗" }
            return number.stringValue
        }
        func field(_ key: String, in object: [String: Any]) -> Any? {
            if !key.contains(".") { return object[key] }
            return key.split(separator: ".").reduce(object as Any?) { parent, key in
                (parent as? [String: Any])?[String(key)]
            }
        }
        func formatted(_ key: String, in object: [String: Any]) -> String? {
            let value = field(key, in: object)
            if id == "meal_plan" {
                if key == "meals", let names = value as? [String] { return names.joined(separator: "、") }
                if key == "required", object["to_taste"] as? Bool == true {
                    return (value as? String).map { $0 + " ＋ 適量" } ?? "適量"
                }
                if key == "total", value is NSNull { return "待計價" }
            }
            if id == "table_profile", object["valid"] is NSNull {
                if key == "valid" { return String(localized: "未檢查") }
                if key == "summary.invalid_rows" || key == "issue_count" { return nil }
            }
            if id == "usage_report" {
                if key == "cost.maximum", value is NSNull { return String(localized: "費率不全") }
                if key == "cost.unpriced" || key == "cost.unknown_cache", let indices = value as? [Int] {
                    return String(indices.count)
                }
                if key == "cost.status", let status = value as? String {
                    switch status {
                    case "within": return String(localized: "預算內")
                    case "over": return String(localized: "已超支")
                    case "uncertain": return String(localized: "尚無法判定")
                    default: break
                    }
                }
            }
            if id == "tool_profile" {
                if key == "presence" { return ["both":"兩組皆有", "current_only":"僅本次", "baseline_only":"僅基準"][value as? String ?? ""] }
                if key.hasPrefix("delta."), let n = value as? Int, n > 0 { return "+\(n)" }
                if key == "stream.source" { return ["codex_jsonl":"Codex JSONL", "localai_sse":"LocalAI SSE"][value as? String ?? ""] }
                if key.hasPrefix("status_counts.") && value == nil { return "0" }
                if key == "name" {
                    return ["namespace", "server", "name"].compactMap { object[$0] as? String }.joined(separator: " / ")
                }
            }
            guard var text = display(value), !text.isEmpty else { return nil }
            if id == "storage_report", key.hasSuffix("bytes") { return Storage.size(text, signed: key == "summary.delta_bytes") }
            if key == "summary.pass_rate_bps", let n = value as? Int {
                text = String(format: "%.2f%%", Double(n) / 100)
            }
            if id == "raid_capacity" && key != "active_drives" { text += " " + storageUnit }
            if ["cache_hit_ratio", "reasoning_ratio"].contains(key), let n = value as? Double { text = String(format: "%.2f%%", n * 100) }
            if ["generation_tokens_per_second", "end_to_end_tokens_per_second"].contains(key), let n = value as? Double { text = String(format: "%.2f", n) }
            return text
        }
        // 長條只表示比例，顯示與匯出金額一律保留運算結果的十進位字串。
        if id == "aging_report", let buckets = object["buckets"] as? [[String: Any]],
           let totalText = field("summary.outstanding", in: object) as? String, let total = Double(totalText) {
            periods = buckets.compactMap { bucket in
                guard let id = bucket["id"] as? String, let title = LocalRequestSpec.periods[id],
                      let amount = bucket["outstanding"] as? String, let value = Double(amount) else { return nil }
                return Period(id: id, label: title, outstanding: amount, share: total > 0 ? value / total : 0)
            }
        } else { periods = [] }
        let limits = id == "desktop.calculate_flow" && source["timeout_ms"] != nil ? ["timeout_ms"] : []
        summary = (layout.summary + limits).compactMap { key -> (String, String)? in
            guard let text = formatted(key, in: object), text.count <= 45 else { return nil }
            return (label(key), text)
        }
        let compareOnly = id == "inference_report" && object["comparison"] != nil && object["checks"] == nil
        let coverageLines = id == "coverage_report" && object["view"] as? String == "lines"
        let endpoints = id == "har_report" && object["view"] as? String == "endpoints"
        let traceView = id == "trace_report" ? object["view"] as? String : nil
        let traceColumns: [String]?
        switch traceView {
        case "groups": traceColumns = ["name","category","group","total","duration_us","self_us","p95_us","baseline_total","baseline_p95_us","delta_us"]
        case "threads": traceColumns = ["track","pid","tid","total","busy_us","p95_us","slow","ambiguous"]
        default: traceColumns = nil
        }
        // 表格流程只展開結構一致的純量。結果欄名可以包含句點、空白或與索引同名。
        var tableFields = [String: String]()
        if id == "desktop.calculate_flow", !planned, object["ok"] as? Bool == true,
           let format = field("batch.format", in: object) as? String, ["csv", "tsv"].contains(format),
           let records = object["result"] as? [[String: Any]],
           let first = records.first?["result"] as? [String: Any], (1...16).contains(first.count),
           records.allSatisfy({ record in
               guard let values = record["result"] as? [String: Any], values.keys == first.keys else { return false }
               return values.values.allSatisfy { $0 is String || $0 is NSNumber }
           }) {
            let keys = first.keys.sorted()
            let names = keys.indices.map { "field-\($0)" }
            tableFields = Dictionary(uniqueKeysWithValues: zip(names, keys))
            layout = Layout("batch.completed completed", "result",
                            (records.first?["id"] == nil ? "index " : "index id ") + names.joined(separator: " "))
        }
        let columns = traceColumns ?? (endpoints ? ["endpoint","method","kind","total","failed","p95_ms","baseline_total","baseline_p95_ms","delta_ms","target"] :
            coverageLines ? ["path", "line", "before_hits", "hits", "change"] :
            compareOnly ? ["metric", "previous", "actual", "change"] : layout.columns.isEmpty ? object["columns"] as? [String] ?? [] :
            layout.columns.filter {
                (context != nil || !$0.hasPrefix("context.")) &&
                (id != "storage_report" || $0 != "kind" || object["group"] as? String == "tree")
            })
        let untrusted = (accounting || id == "storage_report") ? ["reference", "name", "invoice"] : ["model", "slot", "id", "pointer", "local", "before.pointer", "after.pointer"]
        textColumns = Set(columns.indices.filter { id == "table_stack" || tableFields[columns[$0]] != nil || untrusted.contains(columns[$0]) ||
            (id == "trace_report" && ["name", "category"].contains(columns[$0])) ||
            (id == "har_report" && columns[$0] == "target") ||
            (id == "coverage_report" && columns[$0] == "path") ||
            (["tool_profile", "table_profile"].contains(id) && columns[$0] == "name") ||
            (id == "meal_plan" && ["name", "unit", "meals"].contains(columns[$0])) ||
            (id == "expense_claim" && ["name", "receipt"].contains(columns[$0])) ||
            (id == "desktop.calculate_flow" && columns[$0] == "result") })
        let translated: [String]
        if id == "table_profile" { translated = ["expected_kind", "required_missing"] }
        else if id == "storage_report" { translated = ["kind"] }
        else if id == "expense_claim" { translated = ["payer", "status"] }
        else if id == "coverage_report" { translated = ["change"] }
        else if id == "junit_report" { translated = ["before","status","change"] }
        else if id == "schema_migration" || id == "env_compare" { translated = ["status"] }
        else if id == "output_eval" { translated = ["status", "issue.reason", "baseline_issue.reason"] }
        else if id == "inference_report" { translated = ["metric"] }
        else if accounting || id == "meeting_poll" { translated = ["status"] }
        else { translated = [] }
        localizedColumns = Set(columns.indices.filter { translated.contains(columns[$0]) })
        let recommended = Set(object["recommended"] as? [Int] ?? [])
        header = id == "table_stack" ? columns : columns.map { tableFields[$0] ?? label($0) }
        let items: [Any]
        if compareOnly {
            let metrics = ["first_text_ms.p50", "first_text_ms.p95", "elapsed_ms.p50", "elapsed_ms.p95",
                           "generation_tokens_per_second", "end_to_end_tokens_per_second"]
            items = metrics.map { key -> [String: Any] in
                ["metric": label(key), "previous": field("comparison.baseline." + key, in: object) ?? NSNull(),
                 "actual": field(key, in: object) ?? NSNull(),
                 "change": field("comparison." + key + ".change_pct", in: object) ?? NSNull()]
            }
        } else if id == "inference_report", let checks = field(layout.rows, in: object) as? [String: [String: Any]] {
            items = (LocalRequestSpec.all[id]?.fields ?? []).compactMap { spec -> [String: Any]? in
                guard spec.id.hasPrefix("limits."),
                      var metric = checks[String(spec.id.dropFirst("limits.".count))] else { return nil }
                metric["metric"] = spec.label
                return metric
            }
        } else {
            items = object[layout.rows] as? [Any] ?? []
        }
        let maxRows = id == "table_profile" ? 50 : (id == "table_stack" || id == "meal_plan") ? 100 : id == "usage_report" ? 128 : (accounting || id == "storage_report") ? 50 : (schedule != nil || id == "output_eval" || id == "output_check" ? 32 : 24)
        let table = items.prefix(maxRows).compactMap { item -> [String]? in
            let row: [String]
            if let record = item as? [String: Any] {
                row = columns.map { key in
                    if let name = tableFields[key], let values = record["result"] as? [String: Any] {
                        return display(values[name]) ?? "—"
                    }
                    if id == "table_profile" {
                        if key == "expected_kind", let kind = record[key] as? String {
                            return ["integer":"整數", "decimal":"十進位數", "date":"日期", "boolean":"布林值"][kind] ?? kind
                        }
                        if key == "required_missing" { return record[key] as? Bool == true ? "✓" : "—" }
                        if key == "first_rows", let first = record[key] as? [Int] {
                            guard !first.isEmpty else { return "—" }
                            let more = (record["invalid"] as? Int ?? 0) > first.count
                            return first.map(String.init).joined(separator: " · ") + (more ? "…" : "")
                        }
                        if object["valid"] is NSNull && (key == "invalid" || key == "wrong_type") { return "—" }
                    }
                    if id == "decision_matrix", key == "points", let terms = object["criteria"] as? [String],
                       let scores = record[key] as? [String] {
                        return zip(terms, scores).map { $0 + " " + $1 }.joined(separator: " · ")
                    }
                    if id == "expense_claim" {
                        if key == "payer" { return record[key] as? String == "company" ? "公司已付" : "個人代墊" }
                        if key == "status" {
                            if (record["receipt"] as? String)?.isEmpty == true { return "待補憑證" }
                            return record[key] as? String == "eligible" ? "可核銷" : "已付清"
                        }
                    }
                    // 失敗清單以筆次和步驟數對照原始表格。JSON 和重跑沿用原始零起算索引。
                    if id == "desktop.calculate_flow", key == "row_number" || key == "step_number" {
                        guard let index = record[key == "row_number" ? "index" : "failed_index"] as? Int,
                              (0..<16).contains(index) else { return "—" }
                        return String(index + 1)
                    }
                    if id == "desktop.calculate_flow", key == "depends_on",
                       let steps = record[key] as? [Int], steps.isEmpty { return "—" }
                    if id == "desktop.calculate_flow", key == "result", let value = record[key],
                       let data = try? JSONSerialization.data(withJSONObject: value,
                                                             options: [.sortedKeys, .withoutEscapingSlashes, .fragmentsAllowed]) {
                        return String(decoding: data, as: UTF8.self)
                    }
                    if id == "storage_report", key == "kind" {
                        return record[key] as? String == "folder" ? "資料夾" : "檔案"
                    }
                    if id == "output_eval", key.hasSuffix(".rule") {
                        let issue = record[String(key.dropLast(5))] as? [String: Any]
                        guard let scope = issue?["scope"] as? String, let index = issue?["index"] as? Int else { return "—" }
                        let item = (issue?["item_index"] as? Int).map { " [\($0 + 1)]" } ?? ""
                        return "\(scope) \(index + 1)" + item
                    }
                    if id == "env_compare" {
                        if key == "status", let state = record[key] as? String {
                            var states = [LocalRequestSpec.envStates[state] ?? state]
                            if record["duplicate"] as? Bool == true { states.append("重複定義") }
                            if record["target_empty"] as? Bool == true { states.append("目標空值") }
                            return states.joined(separator: " · ")
                        }
                        if let lines = record[key] as? [Int], lines.isEmpty { return "—" }
                    }
                    if id == "coverage_report", key == "change", let change = record[key] as? String {
                        return LocalRequestSpec.coverageStates[change] ?? change
                    }
                    if id == "test_stability" {
                        if key == "suite", let path = record[key] as? [String] { return path.joined(separator: " / ") }
                        if key == "history", let states = record[key] as? [String] {
                            return states.map { LocalRequestSpec.testStates[$0] ?? $0 }.joined(separator: " → ")
                        }
                        if key == "failure_rate_bps", let rate = record[key] as? Int {
                            return String(format: "%.2f%%", Double(rate) / 100)
                        }
                    }
                    if id == "junit_report" {
                        if key == "suite", let path = record[key] as? [String] { return path.joined(separator: " / ") }
                        if key == "change", record["slower"] as? Bool == true { return "變慢" }
                        if ["before", "status", "change"].contains(key), let state = record[key] as? String {
                            return LocalRequestSpec.testStates[state] ?? state
                        }
                    }
                    if id == "schema_migration" {
                        if key == "status", let state = record[key] as? String { return LocalRequestSpec.migrationStates[state] ?? state }
                        if key.hasSuffix(".pointer"), let problem = record[String(key.prefix(while: { $0 != "." }))] as? [String: Any] {
                            guard let path = problem["pointer"] as? String else { return "路徑過長" }
                            return path.isEmpty ? "根節點" : path
                        }
                    }
                    if id == "output_eval", let value = field(key, in: record) as? String {
                        if key == "status" { return LocalRequestSpec.evalStatus[value] ?? value }
                        if key.hasSuffix(".reason") { return LocalRequestSpec.evalReasons[value] ?? value }
                    }
                    if id == "output_check" && key == "pointer" && record[key] as? String == "" { return "\"\"" }
                    if id == "inference_report", ["previous", "actual", "change"].contains(key), let n = record[key] as? Double {
                        return String(format: "%.2f", n)
                    }
                    if accounting, key == "status", let state = record[key] as? String {
                        let names = id == "budget_report" ? LocalRequestSpec.budgetStates : LocalRequestSpec.ledgerStates
                        return names[state] ?? state
                    }
                    if id == "meeting_windows" {
                        if key == "local", let people = object["people"] as? [[String: String]],
                           let times = record[key] as? [[String: String]] {
                            return zip(people, times).map { person, time in
                                let stamp = time["start"] ?? ""
                                let sameDay = stamp.prefix(10) == (record["start"] as? String ?? "").prefix(10)
                                let local = sameDay ? String(stamp.dropFirst(11)) : stamp.replacingOccurrences(of: "T", with: " ")
                                return (person["name"] ?? "") + "  " + local
                            }.joined(separator: "\n")
                        }
                        if let stamp = record[key] as? String {
                            return String(stamp.prefix(16)).replacingOccurrences(of: "T", with: " ")
                        }
                    }
                    if id == "meeting_poll" && key == "status" {
                        if recommended.contains(record["index"] as? Int ?? -1) { return "推薦" }
                        if record["required_blocked"] as? Bool == true { return "必到成員缺席" }
                        switch record[key] as? String {
                        case "ready": return "可行"
                        case "waiting": return "待確認"
                        default: return "不可行"
                        }
                    }
                    if key == "items", let members = record[key] as? [[String: Any]] {
                        return members.compactMap(itemLabel).joined(separator: "、")
                    }
                    if key == "context.exceeded", let indices = field(key, in: record) as? [Int] {
                        return indices.isEmpty ? "—" : indices.map(String.init).joined(separator: ", ")
                    }
                    if id == "tool_profile" || id == "meal_plan" || key == "cache_hit_ratio" || key == "reasoning_ratio" {
                        return formatted(key, in: record) ?? "—"
                    }
                    return display(field(key, in: record)) ?? "—"
                }
            } else if let cells = item as? [Any], cells.count == columns.count {
                row = cells.map { display($0) ?? "—" }
            } else {
                return nil
            }
            let cellLimit = id == "table_stack" ? 32 * 1024 : id == "meeting_windows" ? 2048 : 1024
            return row.allSatisfy { $0.utf8.count <= cellLimit } ? row : nil
        }
        rows = table
        truncated = schemaTruncated || table.count != items.count ||
            (nextOffset != nil && LocalRequestSpec.all[id]?.defaultPageSize == nil)
        showPayload = id == "table_mask" || (id == "desktop.calculate_flow" && !planned && !failuresOnly) || truncated || (summary.isEmpty && table.isEmpty)
            || (id == "xml_inspect" && object["path"] != nil)
        if id == "raid_capacity", let total = Double(object["raw"] as? String ?? ""), total > 0,
           let reserved = Double(object["reserved"] as? String ?? "") {
            levels = items.compactMap { item -> Capacity? in
                guard let row = item as? [String: Any], let level = row["level"] as? Int,
                      let text = row["usable"] as? String, let usable = Double(text),
                      let tib = row["usable_tib"] as? String,
                      let parity = Double(row["redundancy"] as? String ?? "") else { return nil }
                return Capacity(id: level, usable: text, tib: tib,
                    segments: [usable, parity, reserved, max(0, total - usable - parity - reserved)].map { $0 / total })
            }
        } else {
            levels = []
        }
    }

    func table(locale: Locale) -> String? {
        guard !rows.isEmpty, !truncated else { return nil }
        let titles = header.map { String(localized: String.LocalizationValue(stringLiteral: $0), locale: locale) }
        return ([titles] + rows).map { row in
            row.enumerated().map { index, raw in
                if index == 0, storage?.byCategory == true, let title = LocalRequestSpec.storageCategories[raw] {
                    return String(localized: String.LocalizationValue(stringLiteral: title), locale: locale)
                }
                if localizedColumns.contains(index) {
                    return String(localized: String.LocalizationValue(stringLiteral: raw), locale: locale)
                }
                let protect = textColumns.contains(index) && raw.trimmingCharacters(in: .whitespacesAndNewlines).first.map { "=+-@".contains($0) } == true
                let value = protect ? "'" + raw : raw
                if value.contains("\t") || value.contains("\"") || value.contains(where: \.isNewline) {
                    return "\"" + value.replacingOccurrences(of: "\"", with: "\"\"") + "\""
                }
                return value
            }.joined(separator: "\t")
        }.joined(separator: "\n")
    }
}

struct LocalReportView: View {
    let report: LocalToolReport
    var browse: ((String) -> Void)? = nil
    var filterCategory: ((String) -> Void)? = nil
    var filterMonth: ((String) -> Void)? = nil

    var filterHour: ((Int?) -> Void)? = nil

    private var logChart: some View {
        let maximum = max(1, report.logHours.map(\.count).max() ?? 0)
        return VStack(alignment: .leading, spacing: 6) {
            HStack {
                Text("每日時段").font(.headline)
                Text("篩選時段前的筆數").font(.caption).foregroundStyle(.secondary)
                Spacer()
                if let filterHour {
                    Button("清除時段") { filterHour(nil) }
                }
            }
            LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 4), count: 12), spacing: 8) {
                ForEach(report.logHours) { hour in
                    let time = String(format: "%02d:00", hour.id)
                    Button {
                        filterHour?(hour.id)
                    } label: {
                        VStack(spacing: 2) {
                            Text(verbatim: String(hour.count)).fontWeight(.medium).lineLimit(1).minimumScaleFactor(0.7)
                            RoundedRectangle(cornerRadius: 3).fill(Color.secondary.opacity(0.08))
                                .frame(height: 30)
                                .overlay(alignment: .bottom) {
                                    if hour.count > 0 {
                                        RoundedRectangle(cornerRadius: 3).fill(Color.accentColor)
                                            .frame(height: max(2, 30 * CGFloat(hour.count) / CGFloat(maximum)))
                                    }
                                }
                            Text(verbatim: String(time.prefix(2))).foregroundStyle(.secondary)
                        }.monospacedDigit().font(.caption)
                    }.buttonStyle(.plain).disabled(filterHour == nil || hour.count == 0)
                        .accessibilityLabel(Text(verbatim: time))
                        .accessibilityValue(Text(verbatim: String(hour.count)))
                }
            }
        }.padding(.vertical, 6)
    }

    private var calendarChart: some View {
        let peak = report.monthlyTotals.compactMap { Double($0) }.max() ?? 0
        return VStack(alignment: .leading, spacing: 8) {
            HStack {
                Text("扣款月份").font(.headline)
                Spacer()
                if let filterMonth {
                    Button("全年") { filterMonth("") }.disabled(report.selectedMonth == nil)
                }
            }
            LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 8), count: 6), spacing: 8) {
                ForEach(report.monthlyTotals.indices, id: \.self) { i in
                    let amount = report.monthlyTotals[i]
                    let share = peak > 0 ? (Double(amount) ?? 0) / peak : 0
                    let month = String(i + 1)
                    Button { filterMonth?(month) } label: {
                        VStack(spacing: 3) {
                            Text(verbatim: month).font(.caption).bold()
                            GeometryReader { proxy in
                                Capsule().fill(.quaternary).overlay(alignment: .leading) {
                                    Capsule().fill(Color.teal).frame(width: proxy.size.width * share)
                                }
                            }.frame(height: 5).accessibilityHidden(true)
                            Text(verbatim: amount).font(.caption).monospacedDigit().minimumScaleFactor(0.65).lineLimit(1)
                        }.padding(6).background(Color.accentColor.opacity(report.selectedMonth == i + 1 ? 0.20 : 0.05),
                                                 in: RoundedRectangle(cornerRadius: 8))
                    }.buttonStyle(.plain).disabled(filterMonth == nil)
                        .accessibilityAddTraits(report.selectedMonth == i + 1 ? .isSelected : [])
                }
            }
        }
    }
    private let colors: [Color] = [.blue, .teal, .gray, .orange]

    @ViewBuilder
    private func storageChart(_ storage: LocalToolReport.Storage) -> some View {
        if let key = storage.category, let title = LocalRequestSpec.storageCategories[key] {
            HStack {
                if let filterCategory {
                    Button("回類別總覽", systemImage: "arrow.backward") { filterCategory("") }
                }
                Text(LocalizedStringKey(title)).font(.headline)
            }
        }
        if let path = storage.scope, !path.isEmpty {
            HStack {
                if let browse {
                    Button("上一層", systemImage: "arrow.up") { browse(storage.parent) }
                    Button("回到頂層") { browse("") }
                }
                Text(verbatim: path).lineLimit(1).truncationMode(.middle).help(path)
            }
        }
        if report.rows.isEmpty { Text("此頁沒有符合的檔案").foregroundStyle(.secondary) }
        ForEach(report.rows.indices, id: \.self) { i in
            let row = report.rows[i]
            let folder = storage.scope != nil && row[1] == "資料夾"
            let comparison = storage.peakChange != nil
            let bytes = row[row.count - 2]
            let value = Double(comparison ? row[row.count - 1] : bytes) ?? 0
            let maximum = storage.peakChange ?? storage.total
            let fraction = maximum > 0 ? min(1, abs(value) / maximum) : 0
            VStack(spacing: 5) {
                HStack {
                    if storage.byCategory, let title = LocalRequestSpec.storageCategories[row[0]] {
                        if let filterCategory {
                            Button { filterCategory(row[0]) } label: {
                                Label(LocalizedStringKey(title), systemImage: "square.stack")
                            }.buttonStyle(.link).help("查看此類別的檔案排行")
                        } else {
                            Text(LocalizedStringKey(title))
                        }
                    } else if folder, let browse {
                        Button { browse(storage.child(row[0])) } label: {
                            Label { Text(verbatim: row[0]) } icon: { Image(systemName: "folder") }
                        }.buttonStyle(.link).help(row[0])
                    } else {
                        Image(systemName: folder ? "folder" : "doc").foregroundStyle(.secondary)
                        if row[0].isEmpty { Text("無副檔名") } else { Text(verbatim: row[0]).help(row[0]) }
                    }
                    Spacer()
                    if comparison {
                        let previous = row[row.count - 3]
                        let delta = row[row.count - 1]
                        let oldCount = row[row.count - 5], count = row[row.count - 4]
                        if oldCount == "0" { Text("新增").font(.caption) }
                        if count == "0" { Text("已移除").font(.caption) }
                        Text(verbatim: (oldCount == "0" ? "—" : LocalToolReport.Storage.size(previous)) + " → " +
                            (count == "0" ? "—" : LocalToolReport.Storage.size(bytes)))
                            .foregroundStyle(.secondary).monospacedDigit()
                            .help(previous + " B → " + bytes + " B")
                        Text(verbatim: LocalToolReport.Storage.size(delta, signed: true)).monospacedDigit()
                            .frame(minWidth: 100, alignment: .trailing).help(delta + " B")
                    } else {
                        Text("檔案數").foregroundStyle(.secondary).font(.caption)
                        Text(verbatim: row[row.count - 3]).monospacedDigit()
                        Text(verbatim: LocalToolReport.Storage.size(bytes)).monospacedDigit()
                            .frame(minWidth: 100, alignment: .trailing).help(bytes + " B")
                    }
                }.lineLimit(1).truncationMode(.middle)
                GeometryReader { proxy in
                    Capsule().fill(.quaternary).overlay(alignment: .leading) {
                        Capsule().fill(comparison ? (value < 0 ? Color.secondary : Color.accentColor) :
                            (folder ? Color.blue : Color.teal)).frame(width: proxy.size.width * fraction)
                    }
                }.frame(height: 6)
            }
        }
    }

    var body: some View {
        if report.fullSummary {
            Text("摘要涵蓋全表，篩選只影響明細。").font(.caption).foregroundStyle(.secondary)
        }
        if !report.summary.isEmpty {
            LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 10),
                                     count: min(3, report.summary.count)), spacing: 10) {
                ForEach(report.summary, id: \.0) { key, value in
                    VStack(alignment: .leading, spacing: 5) {
                        Text(LocalizedStringKey(key)).font(.caption).foregroundStyle(.secondary)
                        Text(verbatim: value).font(.title3.weight(.semibold)).monospacedDigit()
                            .foregroundStyle(Color.accentColor).textSelection(.enabled)
                    }.frame(maxWidth: .infinity, alignment: .leading)
                        .padding(11).background(Color.accentColor.opacity(0.07), in: RoundedRectangle(cornerRadius: 9))
                }
            }
        }
        if !report.logHours.isEmpty { logChart }
        if report.monthlyTotals.count == 12 { calendarChart }
        if !report.periods.isEmpty {
            Grid(alignment: .leading, horizontalSpacing: 12, verticalSpacing: 6) {
                ForEach(report.periods) { period in
                    GridRow {
                        Text(LocalizedStringKey(period.label)).font(.callout)
                        GeometryReader { proxy in
                            Capsule().fill(Color.secondary.opacity(0.14))
                                .overlay(alignment: .leading) {
                                    if period.share > 0 {
                                        Capsule().fill(period.id == "current" ? Color.teal : Color.orange)
                                            .frame(width: proxy.size.width * period.share)
                                    }
                                }
                        }.frame(height: 8).accessibilityHidden(true)
                        Text(verbatim: period.outstanding).monospacedDigit()
                            .gridColumnAlignment(.trailing).textSelection(.enabled)
                    }
                }
            }.padding(.vertical, 6)
        }
        if !report.exceeded.isEmpty {
            HStack(alignment: .top) {
                Label("超額索引", systemImage: "exclamationmark.triangle").foregroundStyle(.orange)
                Text(verbatim: report.exceeded.map(String.init).joined(separator: ", ")).textSelection(.enabled)
            }
        }
        if !report.oversized.isEmpty {
            Label("超過每批可用量", systemImage: "exclamationmark.triangle").foregroundStyle(.orange)
            Text(verbatim: report.oversized.joined(separator: "、")).textSelection(.enabled)
        }
        if let storage = report.storage {
            storageChart(storage)
        } else if !report.levels.isEmpty {
            capacity
        } else if !report.rows.isEmpty {
            LocalResultGrid(rows: [report.header] + report.rows, localized: true, localizedColumns: report.localizedColumns)
        }
        if !report.reasonCounts.isEmpty && !report.rows.isEmpty {
            Text("suite 為共用條件，case 為個別條件。序號從 1 起算，方括號標示陣列中的項次。")
                .font(.caption).foregroundStyle(.secondary)
        }
        if report.truncated {
            Text(report.schemaTruncated ? LocalizedStringKey("僅列出前 32 個問題，請修正後重新檢查。") : LocalizedStringKey("僅顯示部分明細，請檢視原始 JSON。"))
                .font(.caption).foregroundStyle(.secondary)
        }
    }

    private var capacity: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 16) {
                key("可用", 0)
                key("備援", 1)
                key("預留", 2)
                if report.levels.contains(where: { $0.segments[3] > 0.00001 }) { key("未利用", 3) }
            }.padding(.bottom, 7)
            ForEach(report.levels) { level in
                Divider()
                HStack(spacing: 12) {
                    Text(verbatim: "RAID \(level.id)").fontWeight(.medium).frame(width: 62, alignment: .leading)
                    Canvas { context, size in
                        let slots = max(1, Int(size.width / 6))
                        let width = size.width / Double(slots)
                        for slot in 0..<slots {
                            let midpoint = (Double(slot) + 0.5) / Double(slots)
                            var end = 0.0
                            for (index, share) in level.segments.enumerated() {
                                end += share
                                if midpoint <= end {
                                    let rect = CGRect(x: Double(slot) * width, y: 0, width: max(1, width - 1.4), height: size.height)
                                    context.fill(Path(roundedRect: rect, cornerRadius: 1.5), with: .color(colors[index]))
                                    break
                                }
                            }
                        }
                    }.frame(height: 11)
                    VStack(alignment: .trailing, spacing: 1) {
                        Text(verbatim: level.usable + " " + report.unit).fontWeight(.semibold)
                        Text(verbatim: level.tib + " TiB · " + String(format: "%.1f%%", level.segments[0] * 100))
                            .foregroundStyle(.secondary).font(.caption)
                    }.monospacedDigit().frame(minWidth: 124, alignment: .trailing)
                }.padding(.vertical, 6).textSelection(.enabled)
            }
        }
    }

    private func key(_ label: LocalizedStringKey, _ index: Int) -> some View {
        HStack(spacing: 5) {
            Circle().fill(colors[index]).frame(width: 8, height: 8)
            Text(label).font(.caption)
        }
    }
}

struct LocalResultGrid: View {
    let rows: [[String]]
    let localized: Bool
    var localizedColumns: Set<Int> = []
    var footer = false
    var body: some View {
        Grid(alignment: .leading, horizontalSpacing: 0, verticalSpacing: 0) {
            ForEach(rows.indices, id: \.self) { row in
                let highlighted = row == 0 || (footer && row == rows.count - 1)
                GridRow {
                    ForEach(rows[row].indices, id: \.self) { column in
                        (localized && (row == 0 || localizedColumns.contains(column)) ? Text(LocalizedStringKey(rows[row][column])) : Text(verbatim: rows[row][column]))
                            .fontWeight(highlighted ? .semibold : .regular).monospacedDigit()
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(.horizontal, 12).padding(.vertical, 8)
                    }
                }
                .background(highlighted ? Color.accentColor.opacity(0.11) :
                    Color.secondary.opacity(row.isMultiple(of: 2) ? 0.06 : 0))
            }
        }
        .textSelection(.enabled)
        .clipShape(RoundedRectangle(cornerRadius: 8))
        .overlay(RoundedRectangle(cornerRadius: 8).stroke(.quaternary))
    }
}
#endif
