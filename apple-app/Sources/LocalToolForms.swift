#if os(macOS)
import SwiftUI

// 表單只負責編碼。金額、比例和容量都保留十進位原文，交由原有工具計算和驗證。
struct LocalRequestSpec {
    static let storageCategories = [
        "":"所有類別", "images":"圖片", "audio":"音訊", "video":"影片", "documents":"文件",
        "archives":"壓縮檔", "packages":"安裝套件", "disk-images":"磁碟映像", "models":"模型權重",
        "code":"程式碼與設定", "other":"其他檔案"
    ]

    struct Field: Identifiable {
        enum Kind {
            case text, decimal, integer, integerOrAuto, toggle, paragraph, jsonValue, selector, lines, numbers, integers, object, tool
        }
        let id: String
        let requestKey: String
        let label: String
        let kind: Kind
        let initial: String
        let minWidth: CGFloat
        let choices: [String]
        let titles: [String: String]
        let available: ([String: String]) -> [String]?
        let visible: ([String: String]) -> Bool

        init(_ id: String, _ label: String, _ kind: Kind = .text,
             _ initial: String = "", requestKey: String? = nil, minWidth: CGFloat = 0, choices: [String] = [], titles: [String: String] = [:],
             available: @escaping ([String: String]) -> [String]? = { _ in nil },
             visible: @escaping ([String: String]) -> Bool = { _ in true }) {
            self.available = available
            self.visible = visible
            self.titles = titles
            self.id = id
            self.requestKey = requestKey ?? id
            self.label = label
            self.kind = kind
            self.initial = initial
            self.minWidth = minWidth
            self.choices = choices
        }
    }

    struct GridSpec {
        let key: String
        let columns: [Field]
        let minRows: Int
        let maxRows: Int
        let tsv: Bool
        let alternative: String?
        init(_ key: String, _ columns: [Field], min: Int = 1, max: Int = 128, tsv: Bool = false, alternative: String? = nil) {
            self.alternative = alternative
            self.key = key
            self.columns = columns
            minRows = min
            maxRows = max
            self.tsv = tsv
        }
    }

    let fields: [Field]
    let grid: GridSpec?
    let example: String
    let defaultPageSize: Int?
    init(_ fields: [Field], _ grid: GridSpec? = nil, defaultPageSize: Int? = nil, example: String) {
        self.defaultPageSize = defaultPageSize
        self.fields = fields
        self.grid = grid
        self.example = example
    }

    private static func listing(_ values: [String: String]) -> Bool {
        let mode = values["format"] ?? ""
        return mode == "list" || (mode.isEmpty && (values["path"] ?? "").isEmpty)
    }

    static let pageFields: [Field] = [
        .init("limit", "每頁筆數", .integer, "20"), .init("offset", "起始索引", .integer, "0")
    ]

    static let reportFormat = Field("format", "資料格式", .text, "tsv", choices: ["csv","tsv"],
                                    titles: ["csv":"CSV","tsv":"TSV"])
    static let budgetStates = ["":"全部", "over":"超支", "under":"有餘額", "exact":"剛好用完"]
    static let ledgerStates = ["all":"全部", "review":"待核對", "matched":"相符", "mismatch":"金額不符",
                               "ledger_only":"僅帳本", "statement_only":"僅對帳單", "netted":"總額相同但明細不同"]
    static let periods = ["":"全部", "current":"未逾期", "d1_30":"逾期 1–30 天", "d31_60":"逾期 31–60 天",
                          "d61_90":"逾期 61–90 天", "d91_plus":"逾期 91 天以上"]

    static let migrationStates = ["all":"全部","passed":"皆通過","rejected":"皆拒絕","accepted":"新通過","regressed":"新拒絕"]
    static let evalStatus = ["all":"全部","passed":"通過","failed":"未通過","fixed":"修復",
                             "persistent":"持續未通過","regressed":"退步"]
    static let evalReasons = ["":"全部","missing_output":"缺少整筆輸出","missing":"缺少欄位","unexpected":"多出欄位",
        "type_mismatch":"型別不符","schema_mismatch":"結構不符","value_mismatch":"值不符",
        "not_contained":"不含指定值","not_searchable":"無法搜尋","not_number":"不是數字",
        "lower_bound_failed":"低於要求","upper_bound_failed":"超過限制","no_length":"沒有長度",
        "length_mismatch":"長度不符","not_array":"並非陣列","empty_array":"空陣列","too_many_items":"項目過多"]

    static let coverageStates = ["all":"全部", "uncovered":"未覆蓋", "regressed":"失去覆蓋", "gained":"恢復覆蓋",
        "new_uncovered":"新增未覆蓋", "changed":"內容變更", "missing":"本次缺少", "unchanged":"相同", "added":"新增", "uncompared":"無基準"]

    static let testStates = ["all":"全部","passed":"通過","error":"錯誤","failed":"失敗","skipped":"略過",
        "regressed":"新失敗","fixed":"已修復","added":"新增","missing":"缺少","slower":"變慢",
        "changed":"已變更","unchanged":"相同","uncompared":"無基準"]

    static let envStates = ["all":"全部", "review":"待檢查", "missing":"缺少", "extra":"多出",
                            "changed":"值不同", "same":"相同", "duplicates":"重複定義", "empty":"目標空值"]

    static let all: [String: LocalRequestSpec] = [
        "table_profile": .init([
            .init("format", "資料格式", .text, "csv", choices: ["csv","tsv","json","records","jsonl"],
                  titles: ["csv":"CSV","tsv":"TSV","json":"二維字串陣列","records":"JSON 物件陣列","jsonl":"JSONL"]),
            .init("view", "報表內容", .text, "columns", choices: ["columns","issues","ranges","summary"],
                  titles: ["columns":"欄位摘要","issues":"問題明細","ranges":"問題列範圍","summary":"僅統計"]),
            .init("header", "首列為欄名", .toggle, "true", visible: { !["records","jsonl"].contains($0["format"] ?? "") }),
            .init("limit", "每頁筆數", .integer, "12", visible: { $0["view"] != "summary" }),
            .init("offset", "起始索引", .integer, "0", visible: { $0["view"] != "summary" }),
            .init("data", "原始表格", .paragraph)
        ], .init("rules", [
            .init("column", "欄號", .integer),
            .init("required", "必填", .toggle), .init("unique", "不可重複", .toggle),
            .init("kind", "格式檢查", choices: ["","integer","decimal","date","boolean"],
                  titles: ["":"不限格式","integer":"整數","decimal":"十進位數","date":"日期","boolean":"布林值"])
        ], min: 0, max: 128), defaultPageSize: 12,
        example: #"{"data":"訂單,交貨日期,數量\nA01,2026-12-05,12\nA02,2026-12-06,4\nA02,2026-12-07,4\nA04,2026-02-29,2\nA05,2026-12-09,8\nA06,2026-12-10,","format":"csv","header":true,"view":"columns","rules":[{"column":1,"required":true,"unique":true},{"column":2,"required":true,"kind":"date"},{"column":3,"required":true,"kind":"integer"}],"limit":12,"offset":0}"#),
        "table_stack": .init([
            .init("mode", "欄位", .text, "union", choices: ["union","common","strict"],
                  titles: ["union":"保留全部","common":"只留共用欄","strict":"欄名須一致"]),
            .init("source_column", "來源欄名（選填）"),
            .init("dedup", "移除重複列", .toggle, "false"),
            .init("limit", "每頁筆數", .integer, "20"), .init("offset", "起始索引", .integer, "0"),
        ], .init("tables", [
            .init("name", "來源名稱"),
            .init("format", "資料格式", .text, "csv", choices: ["csv","tsv","json","records","jsonl"],
                  titles: ["csv":"CSV","tsv":"TSV","json":"JSON","records":"JSON Objects","jsonl":"JSONL"]),
            .init("text", "表格內容", .paragraph, minWidth: 200)
        ], min: 2, max: 16), defaultPageSize: 20, example: #"{"tables":[{"name":"台北","text":"料號,數量\n01,2\n02,5"},{"name":"台中","text":"數量,料號,倉位\n3,03,A1"}],"mode":"union","source_column":"來源","dedup":false,"limit":20,"offset":0}"#),
        "trace_report": .init([
            .init("view", "顯示方式", .text, "events", choices: ["events","groups","threads"],
                  titles: ["events":"事件","groups":"群組比較","threads":"執行緒"]),
            .init("filter", "篩選", .text, "all", choices: ["all","slow","regressed","missing"],
                  titles: ["all":"全部","slow":"長事件","regressed":"P95 變慢","missing":"本次缺少（群組）"]),
            .init("query", "搜尋事件或分類"), .init("group", "群組編號（事件）", .integer),
            .init("track", "執行緒編號（事件）", .integer),
            .init("slow_us", "長事件門檻（微秒）", .integer, "16000"),
            .init("increase_us", "P95 增幅門檻（微秒）", .integer, "1000"),
            .init("redact", "隱藏名稱與分類", .toggle, "false"),
            .init("limit", "每頁筆數", .integer, "12"), .init("offset", "起始索引", .integer, "0"),
            .init("current", "本次追蹤 JSON", .paragraph), .init("baseline", "基準追蹤 JSON（選填）", .paragraph)
        ], defaultPageSize: 12, example: #"{"current":"[{\"ph\":\"B\",\"pid\":1,\"tid\":2,\"name\":\"Frame\",\"ts\":0},{\"ph\":\"X\",\"pid\":1,\"tid\":2,\"name\":\"Paint\",\"ts\":2000,\"dur\":13000},{\"ph\":\"E\",\"pid\":1,\"tid\":2,\"ts\":20000}]","baseline":"[{\"ph\":\"X\",\"pid\":1,\"tid\":2,\"name\":\"Frame\",\"ts\":0,\"dur\":14000}]","limit":12,"offset":0,"view":"events","filter":"all","redact":false,"slow_us":16000,"increase_us":1000}"#),
        "har_report": .init([
            .init("view", "顯示方式", .text, "requests", choices: ["requests","endpoints"], titles: ["requests":"個別請求","endpoints":"端點比對"]),
            .init("filter", "篩選", .text, "all", choices: ["all","failed","slow","ai","regressed","missing"],
                  titles: ["all":"全部","failed":"失敗","slow":"慢請求","ai":"AI 與 MCP","regressed":"P95 變慢","missing":"本次缺少（端點）"]),
            .init("query", "搜尋方法與類型"), .init("endpoint", "端點編號（選填）", .integer),
            .init("slow_ms", "慢請求門檻（毫秒）", .integer, "1000"), .init("increase_ms", "P95 增幅門檻（毫秒）", .integer, "100"),
            .init("show_paths", "顯示主機與路徑（可能含敏感資料）", .toggle, "false"),
            .init("limit", "每頁筆數", .integer, "10"), .init("offset", "起始索引", .integer, "0"),
            .init("current", "本次 HAR", .paragraph), .init("baseline", "基準 HAR（選填）", .paragraph)
        ], defaultPageSize: 10, example: #"{"current":"{\"log\":{\"entries\":[{\"startedDateTime\":\"2026-01-01T00:00:00Z\",\"time\":1450,\"request\":{\"method\":\"POST\",\"url\":\"https://demo.test/v1/responses\"},\"response\":{\"status\":200,\"bodySize\":2850},\"timings\":{\"wait\":1350,\"receive\":100}}]}}","baseline":"{\"log\":{\"entries\":[{\"startedDateTime\":\"2026-01-01T00:00:00Z\",\"time\":640,\"request\":{\"method\":\"POST\",\"url\":\"https://demo.test/v1/responses\"},\"response\":{\"status\":200,\"bodySize\":2850},\"timings\":{\"wait\":540,\"receive\":100}}]}}","limit":10,"offset":0,"view":"endpoints","filter":"all","show_paths":false,"slow_ms":1000,"increase_ms":100}"#),
        "coverage_report": .init([
            .init("view", "顯示方式", .text, "files", choices: ["files","lines"], titles: ["files":"依檔案","lines":"逐行"]),
            .init("filter", "篩選", .text, "all",
                  choices: ["all","uncovered","regressed","gained","new_uncovered","changed","missing"], titles: coverageStates),
            .init("query", "搜尋檔案路徑"), .init("file", "精確路徑（選填）"),
            .init("minimum", "最低行覆蓋率（%）", .integer, "80"),
            .init("limit", "每頁筆數", .integer, "12"), .init("offset", "起始索引", .integer, "0"),
            .init("current", "本次 LCOV", .paragraph), .init("baseline", "基準 LCOV（選填）", .paragraph)
        ], defaultPageSize: 12, example: #"{"current":"SF:cart.ts\nDA:7,0\nDA:8,2\nend_of_record\nSF:login.ts\nDA:5,0\nend_of_record","baseline":"SF:cart.ts\nDA:7,1\nDA:8,0\nend_of_record","filter":"all","view":"files","minimum":80,"limit":12,"offset":0}"#),
        "test_stability": .init([
            .init("filter", "篩選", .text, "all",
                  choices: ["all","unstable","streak","failed","regressed","recovered","missing","skipped","insufficient"],
                  titles: ["all":"全部","unstable":"反覆變化","streak":"連續失敗","failed":"本次失敗","regressed":"新失敗",
                           "recovered":"恢復通過","missing":"本次缺少","skipped":"本次略過","insufficient":"有效結果不足兩輪"]),
            .init("query", "搜尋案例、類別或套件"),
            .init("limit", "每頁筆數", .integer, "12"), .init("offset", "起始索引", .integer, "0"),
            .init("runs", "各輪 JUnit XML（由舊到新的 JSON 字串陣列）", .jsonValue)
        ], defaultPageSize: 12, example: #"{"runs":["<testsuite><testcase name='cart'/><testcase name='refund'/></testsuite>","<testsuite><testcase name='cart'><error/></testcase><testcase name='refund'><failure/></testcase></testsuite>","<testsuite><testcase name='cart'/><testcase name='refund'><error/></testcase></testsuite>"],"filter":"all","limit":12,"offset":0}"#),
        "junit_report": .init([
            .init("filter", "篩選", .text, "all",
                  choices: ["all","failed","regressed","fixed","added","missing","slower","skipped"], titles: testStates),
            .init("query", "搜尋案例、類別或套件"), .init("slow_ms", "變慢門檻（毫秒）", .integer, "100"),
            .init("details", "顯示診斷訊息", .toggle, "false"),
            .init("limit", "每頁筆數", .integer, "12"), .init("offset", "起始索引", .integer, "0"),
            .init("current", "本次 JUnit XML", .paragraph), .init("baseline", "基準 JUnit XML（選填）", .paragraph)
        ], defaultPageSize: 12, example: #"{"current":"<testsuite name=\"Store\"><testcase name=\"checkout\" time=\"0.21\"><failure message=\"Expected 201\"/></testcase><testcase name=\"search\" time=\"0.28\"/></testsuite>","baseline":"<testsuite name=\"Store\"><testcase name=\"checkout\" time=\"0.15\"/><testcase name=\"search\" time=\"0.04\"/></testsuite>","filter":"all","slow_ms":100,"limit":12,"offset":0}"#),
        "env_compare": .init([
            .init("filter", "比對結果", .text, "all",
                  choices: ["all", "review", "missing", "extra", "changed", "same", "duplicates", "empty"],
                  titles: envStates),
            .init("base", "基準 .env", .paragraph), .init("target", "目標 .env", .paragraph)
        ] + pageFields, defaultPageSize: 20, example: #"{"base":"MODE=dev\nPORT=3000\nREGION=west\nCACHE=on","target":"MODE=prod\nPORT=8000\nPORT=3000\nCACHE=\nTRACE=1","filter":"all","limit":20,"offset":0}"#),
        "schema_migration": .init([
            .init("filter", "樣本狀態", .text, "all", choices: ["all","regressed","accepted","passed","rejected"],
                  titles: migrationStates),
            .init("limit", "每頁筆數", .integer, "12"), .init("offset", "起始索引", .integer, "0"),
            .init("before", "原規格", .jsonValue), .init("after", "新規格", .jsonValue),
            .init("samples_jsonl", "樣本 JSONL（每行一筆）", .paragraph)
        ], defaultPageSize: 12, example: #"{"before":{"type":"object","required":["qty"],"properties":{"qty":{"type":"integer","minimum":0,"maximum":10}}},"after":{"type":"object","required":["qty"],"properties":{"qty":{"type":"integer","minimum":1,"maximum":20}}},"samples_jsonl":"{\"qty\":5}\n{\"qty\":0}\n{\"qty\":12}\n{\"qty\":\"1\"}\n{}\n{\"qty\":10}","filter":"all","limit":12,"offset":0}"#),
        "output_check": .init([
            .init("source", "規格來源", .selector, "schema", choices: ["schema","examples_jsonl"],
                  titles: ["schema":"指定規格","examples_jsonl":"參考樣本"]),
            .init("value", "待檢查的 JSON", .jsonValue),
            .init("schema", "JSON Schema", .jsonValue, visible: { $0["source"] != "examples_jsonl" }),
            .init("examples_jsonl", "參考樣本（每行一份 JSON）", .paragraph, visible: { $0["source"] == "examples_jsonl" })
        ], example: #"{"examples_jsonl":"{\"id\":1,\"orders\":[{\"qty\":2}]}\n{\"id\":2,\"orders\":[{\"qty\":3}]}","value":{"id":"A","orders":[{"qty":1},{}]}}"#),
        "output_eval": .init([
            .init("filter", "案例狀態", .text, "all", choices: ["all","failed","regressed","fixed","persistent"],
                  titles: evalStatus, available: { ($0["baseline"] ?? "").isEmpty ? ["all","failed"] : nil }),
            .init("reason", "失敗原因", choices: evalReasons.keys.sorted(), titles: evalReasons),
            .init("limit", "每頁筆數", .integer, "16"), .init("offset", "起始索引", .integer, "0"),
            .init("suite", "測試集（JSON）", .jsonValue),
            .init("outputs", "本次輸出（依案例 ID）", .jsonValue),
            .init("baseline", "基準輸出（選填）", .jsonValue)
        ], defaultPageSize: 16, example: #"{"baseline":{"A":{"n":1},"B":{"n":0},"C":{"n":1},"D":{},"E":{"n":2}},"filter":"all","limit":16,"offset":0,"outputs":{"A":{"n":0},"B":{"n":2},"C":{"n":1},"D":{}},"suite":{"cases":[{"id":"A"},{"id":"B"},{"id":"C"},{"id":"D"},{"id":"E"}],"expect":[{"gte":1,"pointer":"/n"}]}}"#),
        "storage_report": .init([
            reportFormat,
            .init("group", "分組方式", .text, "tree", choices: ["tree","category","extension","folder","file"],
                  titles: ["tree":"逐層瀏覽","category":"檔案類別","extension":"副檔名","folder":"直屬資料夾","file":"檔案排行"]),
            .init("category", "類別篩選", choices: storageCategories.keys.sorted(), titles: storageCategories),
            .init("size", "單檔大小篩選"),
            .init("scope", "目錄範圍", visible: { $0["group"] == "tree" }),
            .init("baseline_format", "基準格式", choices: ["","csv","tsv"],
                  titles: ["":"同目前格式","csv":"CSV","tsv":"TSV"],
                  visible: { $0["baseline"]?.isEmpty == false }),
            .init("baseline", "基準清單", .paragraph, visible: { $0["baseline"]?.isEmpty == false }),
            .init("data", "位元組、路徑｜無標題列", .paragraph)
        ] + pageFields, defaultPageSize: 20, example: #"{"format":"tsv","group":"tree","limit":20,"offset":0,"data":"125829120\t影片/訪談.mov\n33554432\t影片/剪輯/開場.mov\n94371840\t相片/旅行.jpg\n5242880\t文件/提案.pdf\n1048576\t文件/會議.txt\n2097152\t封面.png"}"#),
        "cashflow_report": .init([
            reportFormat, .init("group", "分組方式", .text, "category", choices: ["category","month"],
                                titles: ["category":"依分類", "month":"依月份"]),
            .init("from", "起始日期"), .init("to", "結束日期"),
            .init("data", "日期、分類、金額、備註（選填）｜收入為正，支出為負，無標題列", .paragraph)
        ] + pageFields, defaultPageSize: 20, example: #"{"limit":20,"offset":0,"format":"tsv","group":"category","data":"2026-12-01\t文具\t-25.50\n2026-12-02\t銷售\t90\n2026-12-03\t交通\t-12.30"}"#),
        "budget_report": .init([
            reportFormat, .init("status", "預算狀態", choices: ["","over","exact","under"], titles: budgetStates),
            .init("data", "項目、預算、實支、已承諾未付（選填）｜無標題列", .paragraph)
        ] + pageFields, defaultPageSize: 20, example: #"{"limit":20,"offset":0,"format":"tsv","data":"設備\t12000\t8900\t4100\n活動\t5000\t3200\n文具\t1500\t1500"}"#),
        "aging_report": .init([
            reportFormat, .init("as_of", "基準日期"),
            .init("group", "分組方式", .text, "party", choices: ["party","invoice"],
                  titles: ["party":"依往來對象", "invoice":"依單號"]),
            .init("bucket", "帳齡區間", choices: ["","current","d1_30","d31_60","d61_90","d91_plus"], titles: periods),
            .init("data", "往來對象、單號、到期日、原額、已結清額（選填）｜無標題列", .paragraph)
        ] + pageFields, defaultPageSize: 20, example: #"{"limit":20,"offset":0,"format":"tsv","as_of":"2026-12-31","group":"party","data":"甲公司\tA01\t2026-12-10\t900\t200\n乙公司\tB01\t2027-01-31\t500\n甲公司\tA02\t2026-10-01\t300"}"#),
        "reconcile_report": .init([
            reportFormat, .init("reference", "查詢單號（選填）"),
            .init("filter", "對帳狀態", .text, "all",
                  choices: ["all","review","mismatch","ledger_only","statement_only","netted","matched"],
                  titles: ledgerStates, available: { values in
                      (values["reference"] ?? "").isEmpty ? nil : ["all","review","matched"]
                  }),
            .init("ledger", "帳本｜單號、金額，無標題列", .paragraph),
            .init("statement", "對帳單｜單號、金額，無標題列", .paragraph)
        ] + pageFields, defaultPageSize: 20, example: #"{"limit":20,"offset":0,"format":"tsv","filter":"all","ledger":"A01\t60\nA01\t40\nB02\t-20\nC03\t50\nD04\t70","statement":"A01\t100\nB02\t-10\nC03\t50\nE05\t90"}"#),
        "weighted_average": .init([
            .init("target", "目標分數"), .init("scenarios", "預估分數（逗號分隔）", .numbers)
        ], .init("items", [
            .init("name", "項目名稱"), .init("weight", "權重"), .init("score", "分數（空白待評）")
        ], max: 100), example: #"{"items":[{"name":"作業","weight":"20","score":"90"},{"name":"期中","weight":"30","score":"76"},{"name":"期末","weight":"50"}],"target":"80"}"#),
        "raid_capacity": .init([
            .init("size", "單碟容量"), .init("unit", "單位", .text, "TB", choices: ["TB", "GB", "TiB", "GiB"]),
            .init("drives", "總顆數", .integer), .init("spares", "預留顆數", .integer, "0"),
            .init("parity_groups", "同位元群組數", .integer)
        ], .init("additional", [
            .init("size", "單碟容量"), .init("drives", "總顆數", .integer), .init("spares", "預留顆數", .integer, "0")
        ], min: 0, max: 15), example: #"{"size":"4","unit":"TB","drives":5,"spares":1}"#),
        "percentage_calc": .init([
            .init("mode", "操作", .text, "change", choices: ["share","change","adjust","reverse"]),
            .init("a", "數值 A"), .init("b", "數值 B"),
            .init("digits", "小數位數", .integer, "2", choices: ["0","1","2","3","4"])
        ], example: #"{"mode":"change","a":"80","b":"100","digits":2}"#),
        "project_schedule": .init([
            .init("start", "起始日期"), .init("weekdays", "只計工作日", .toggle, "true")
        ], .init("rows", [
            .init("id", "識別碼"), .init("name", "工作名稱"), .init("days", "天數"), .init("depends", "前置工作")
        ], tsv: true), example: #"{"start":"2026-12-18","rows":"A\t規劃\t2\nB\t測試\t3\tA","weekdays":true}"#),
        "compare_versions": .init([
            .init("current", "目前版本"), .init("stable_only", "只列穩定版", .toggle, "true"),
            .init("versions", "版本（每行一個）", .lines)
        ], example: #"{"versions":["v1.9.0","1.10.0","2.0.0-rc.1"],"current":"1.9.0","stable_only":true}"#),
        "workday_calc": .init([
            .init("start", "起始日期"), .init("end", "結束日期"), .init("by_weekday", "依星期彙整", .toggle),
            .init("holidays", "休假日（每行一日）", .lines), .init("workdays", "補班日（每行一日）", .lines)
        ], example: #"{"start":"2026-12-01","end":"2026-12-31","holidays":["2026-12-25"],"by_weekday":true}"#),
        "timesheet_total": .init([
            .init("group_by", "彙整週期", .text, "week", choices: ["day","week","month","quarter","year"]),
            .init("split_at_midnight", "跨夜拆分", .toggle), .init("target_minutes", "目標分鐘", .integer)
        ], .init("shifts", [
            .init("date", "日期"), .init("start", "上班"), .init("end", "下班"), .init("break_minutes", "休息分鐘", .integer)
        ]), example: #"{"group_by":"week","shifts":[{"date":"2026-12-14","start":"09:00","end":"18:00","break_minutes":60},{"date":"2026-12-15","start":"09:00","end":"12:00"}]}"#),
        "disk_allocation": .init([
            .init("block", "區塊大小（位元組）", .integer, "4096")
        ], .init("rows", [.init("bytes", "檔案大小（位元組）"), .init("copies", "份數")], tsv: true),
            example: #"{"rows":"1\t3\n4097\t2","block":4096}"#),
        "print_plan": .init([
            .init("per_side", "每面頁數", .integer, "1", choices: ["1","2","4","6","9","16"]),
            .init("duplex", "雙面列印", .toggle)
        ], .init("rows", [.init("pages", "頁數"), .init("copies", "份數"), .init("range", "頁碼範圍")], tsv: true),
            example: #"{"rows":"5\t3\n12\t2","per_side":2,"duplex":true}"#),
        "expense_claim": .init([
            .init("claimant", "申請人"), .init("project", "專案"), .init("currency", "幣別（英文字母三碼）"),
            .init("advance", "預支款", .text, "0")
        ] + pageFields, .init("rows", [
            .init("date", "日期", minWidth: 120), .init("name", "用途", minWidth: 120), .init("amount", "金額"),
            .init("payer", "付款人", .text, "personal", choices: ["personal","company"],
                  titles: ["personal":"個人代墊","company":"公司已付"]), .init("receipt", "憑證編號")
        ], tsv: true), defaultPageSize: 20, example: #"{"advance":"500","claimant":"小林","currency":"TWD","limit":20,"offset":0,"project":"展場勘查","rows":"2028-02-29\t高鐵車票\t650\tpersonal\tA-001\n2028-02-29\t住宿\t1800\tcompany\tH-007\n2028-03-01\t計程車\t180\tpersonal"}"#),
        "sales_quote": .init([
            .init("customer", "客戶"), .init("reference", "報價編號"), .init("currency", "幣別（英文字母三碼）"),
            .init("tax_rate", "稅率 %", .text, "0"), .init("inclusive", "單價已含稅", .toggle, "false")
        ] + pageFields, .init("rows", [
            .init("name", "品項", minWidth: 130), .init("quantity", "數量"), .init("unit_price", "單價"), .init("discount_rate", "減價 %")
        ], tsv: true), defaultPageSize: 20, example: #"{"currency":"TWD","customer":"杉林工作室","inclusive":false,"limit":20,"offset":0,"reference":"Q-001","rows":"排版設計\t2.5\t800\t10\n手冊印刷\t100\t3\t0\n裝訂\t1\t420\t0","tax_rate":"5"}"#),
        "team_plan": .init([
            .init("mode", "分組方式", .text, "teams", choices: ["teams","capacity"],
                  titles: ["teams":"指定組數","capacity":"每組人數上限"]),
            .init("size", "組數或人數上限", .integer, "2"), .init("spread", "分散同類成員", .toggle, "true"),
            .init("seed", "洗牌編號（0 依序）", .integer, "0")
        ] + pageFields, .init("rows", [
            .init("name", "姓名", minWidth: 100), .init("tag", "類別", minWidth: 100),
            .init("attendance", "出席狀態", .text, "in", choices: ["in","out"], titles: ["in":"出席","out":"缺席"])
        ], max: 256, tsv: true), defaultPageSize: 20, example: #"{"limit":20,"mode":"teams","offset":0,"rows":"小林\t設計\tin\n小安\t設計\tin\n阿杰\t研發\tin\n小雨\t研發\tin\n小明\t行銷\tin\n阿文\t行銷\tout","seed":0,"size":2,"spread":true}"#),
        "decision_matrix": .init([
            .init("rows", "每行輸入方案名稱，依指標順序用 Tab 分隔數值", .paragraph),
            .init("eligible_only", "只看合格方案", .toggle, "false")
        ] + pageFields, .init("criteria", [
            .init("metric", "指標", minWidth: 105), .init("weight", "權重"),
            .init("zero", "零分值"), .init("full", "滿分值"), .init("threshold", "必要門檻（選填）", minWidth: 120)
        ], max: 10, tsv: true), defaultPageSize: 20, example: #"{"criteria":"含稅價\t45\t90000\t50000\t80000\n交期（天）\t25\t30\t5\t21\n保固（月）\t30\t6\t36\t12","eligible_only":false,"limit":20,"offset":0,"rows":"松林\t62000\t12\t24\n海灣\t72000\t8\t36\n晴川\t52000\t22\t36"}"#),
        "shift_plan": .init([
            .init("start", "檢查開始（YYYY-MM-DDTHH:MM）"), .init("end", "檢查結束（YYYY-MM-DDTHH:MM）"),
            .init("minimum", "最少人數", .integer, "2"), .init("issues_only", "只看異常", .toggle, "false")
        ] + pageFields, .init("rows", [
            .init("person", "姓名", minWidth: 100), .init("from", "開始", minWidth: 160), .init("until", "結束", minWidth: 160)
        ], tsv: true), defaultPageSize: 20, example: #"{"end":"2028-03-01T06:00","issues_only":false,"limit":20,"minimum":2,"offset":0,"rows":"阿辰\t2028-02-29T22:00\t2028-03-01T02:00\n小林\t2028-02-29T22:00\t2028-03-01T00:00\n阿辰\t2028-03-01T01:00\t2028-03-01T03:00\n美玲\t2028-03-01T02:00\t2028-03-01T06:00\n文杰\t2028-03-01T03:00\t2028-03-01T06:00","start":"2028-02-29T22:00"}"#),
        "purchase_plan": .init([
            .init("supplier", "篩選供應商（選填）"), .init("orders_only", "只看需採購", .toggle, "true")
        ] + pageFields, .init("rows", [
            .init("supplier", "供應商", minWidth: 105), .init("sku", "品號", minWidth: 90),
            .init("current", "現有"), .init("incoming", "在途"), .init("reserved", "預留"),
            .init("target", "目標"), .init("pack", "每箱件數"), .init("minimum", "最低箱數"), .init("price", "單價")
        ], tsv: true), defaultPageSize: 20, example: #"{"limit":20,"offset":0,"orders_only":true,"rows":"信和文具\tA4-80\t5\t2\t3\t20\t6\t4\t1.25\n信和文具\tPEN-05\t28\t12\t0\t40\t10\t2\t2.50\n大森包材\tBOX-M\t7\t0\t5\t25\t10\t1\t8.40\n大森包材\tTAPE-48\t3\t5\t2\t16\t6\t1\t3.20"}"#),
        "restock": .init([], .init("rows", [
            .init("stock", "現有"), .init("incoming", "在途"), .init("target", "目標數量"), .init("pack", "每箱件數")
        ], tsv: true), example: #"{"rows":"5\t2\t20\t6\n10\t0\t8\t4"}"#),
        "subscription_calendar": .init([
            .init("year", "年度", .integer),
            .init("month", "扣款月份", .integer, choices: [""] + (1...12).map { String($0) }, titles: ["":"全年"])
        ] + pageFields, .init("items", [
            .init("name", "服務名稱"), .init("amount", "金額"),
            .init("cycle", "週期", .text, "monthly", choices: ["weekly","monthly","quarterly","yearly"],
                  titles: ["weekly":"每週","monthly":"每月","quarterly":"每季","yearly":"每年"]),
            .init("start", "首次扣款", minWidth: 112), .init("through", "截止日（選填）", minWidth: 112)
        ], max: 24), defaultPageSize: 20, example: #"{"year":2028,"offset":0,"limit":20,"items":[{"name":"雲端空間","amount":"90","cycle":"monthly","start":"2028-01-31"},{"name":"音樂","amount":"149","cycle":"monthly","start":"2028-01-05"},{"name":"雜誌","amount":"320","cycle":"quarterly","start":"2028-03-12"}]}"#),
        "energy_cost": .init([
            .init("days", "天數", .integer, "30"), .init("rate", "每度電價")
        ], .init("items", [
            .init("name", "電器"), .init("watts", "瓦數"), .init("hours", "每日小時"),
            .init("standby", "待機瓦數"), .init("quantity", "數量", .integer)
        ]), example: #"{"days":30,"rate":"3.25","items":[{"name":"螢幕","watts":"40","hours":"8","standby":"0.5","quantity":2}]}"#),
        "meal_plan": .init([], .init("items", [
            .init("meal", "餐名"), .init("from", "原份數", .integer, "1"), .init("to", "目標份數", .integer, "1"),
            .init("name", "食材"), .init("amount", "原用量"), .init("unit", "單位"),
            .init("stock", "共用庫存"), .init("pack_size", "每包用量"), .init("pack_price", "每包價格")
        ], max: 100), example: #"{"items":[{"meal":"午餐","from":2,"to":3,"name":"白米","amount":"200","unit":"g","stock":"100","pack_size":"500","pack_price":"48"},{"meal":"午餐","from":2,"to":3,"name":"雞蛋","amount":"2","unit":"顆","stock":"1","pack_size":"6","pack_price":"60"},{"meal":"晚餐","from":1,"to":1,"name":"白米","amount":"1/4","unit":"kg"},{"meal":"晚餐","from":1,"to":1,"name":"蔥"}]}"#),
        "recipe_scale": .init([
            .init("from", "原始份數", .integer), .init("to", "目標份數", .integer)
        ], .init("items", [.init("name", "食材"), .init("amount", "用量"), .init("unit", "單位")], max: 100),
            example: #"{"from":2,"to":3,"items":[{"name":"麵粉","amount":"1 1/2","unit":"杯"},{"name":"牛奶","amount":"200","unit":"ml"}]}"#),
        "split_bill": .init([
            .init("decimals", "小數位數", .integer, "0", choices: ["0","2"]),
            .init("reduce_transfers", "減少轉帳次數", .toggle), .init("include_tsv", "附上試算表", .toggle, "true")
        ], .init("people", [
            .init("name", "姓名"), .init("paid", "已付金額"), .init("shares", "份數", .integer), .init("personal", "個人費用")
        ], min: 2, max: 32), example: #"{"decimals":0,"include_tsv":true,"people":[{"name":"小周","paid":"600"},{"name":"小林","paid":"0","shares":2}]}"#),
        "compare_unit_prices": .init([
            .init("target", "需求量"), .init("budget", "預算")
        ], .init("items", [
            .init("name", "商品"), .init("price", "價格"), .init("quantity", "數量"), .init("unit", "單位"),
            .init("packs", "包數", .integer), .init("discount", "折扣（%）")
        ], min: 2, max: 20), example: #"{"items":[{"name":"A","price":"90","quantity":"500","unit":"g","packs":2,"discount":"10"},{"name":"B","price":"119","quantity":"1.5","unit":"kg"}],"target":"900"}"#),
        "trip_cost": .init([
            .init("km", "單程公里"), .init("people", "人數", .integer, "1"), .init("round_trip", "來回", .toggle),
            .init("tolls", "過路費"), .init("parking", "停車費"),
            .init("vehicle.unit", "能耗單位", .text, "km_per_l", choices: ["km_per_l","l_per_100km","km_per_kwh","kwh_per_100km"]),
            .init("vehicle.rate", "能耗數值"), .init("vehicle.price", "油價或電價")
        ], example: #"{"km":"150","round_trip":true,"people":3,"tolls":"50","parking":"20","vehicle":{"unit":"km_per_l","rate":"12","price":"31.5"}}"#),
        "mail_merge": .init([
            .init("format", "來源格式", .text, "csv", choices: ["csv","tsv"]),
            .init("template", "範本", .paragraph), .init("data", "合併資料", .paragraph)
        ], example: #"{"template":"{{姓名}} 您好，編號 {{編號}}","data":"姓名,編號\n小美,001\n建明,002","format":"csv"}"#),
        "table_mask": .init([
            .init("format", "來源格式", .text, "csv", choices: ["csv","tsv","records","jsonl","json"],
                  titles: ["csv":"CSV","tsv":"TSV","records":"JSON 物件陣列","jsonl":"JSONL","json":"二維字串陣列"]),
            .init("to", "輸出格式", .text, "csv", choices: ["csv","tsv"], titles: ["csv":"CSV","tsv":"TSV"]),
            .init("data", "原始表格", .paragraph)
        ], .init("columns", [
            .init("name", "欄名"),
            .init("action", "處理方式", .text, "mask", choices: ["mask","alias","drop","keep"],
                  titles: ["mask":"遮蔽","alias":"改用代號","drop":"移除","keep":"保留"])
        ], min: 0, max: 128), example: #"{"format":"csv","to":"csv","data":"客戶,電話,地區,金額,備註\n小安,分機 101,北區,280,自取\n小晴,分機 103,中區,450,宅配\n小安,分機 101,北區,120,自取","columns":[{"name":"客戶","action":"alias"},{"name":"電話","action":"mask"},{"name":"地區","action":"keep"},{"name":"金額","action":"keep"},{"name":"備註","action":"drop"}]}"#),
        "table_compare": .init([
            .init("format", "來源格式", .text, "csv", choices: ["csv","tsv"]),
            .init("keys", "識別欄（每行一欄）", .lines), .init("before", "原始表格", .paragraph),
            .init("after", "更新表格", .paragraph)
        ], example: #"{"before":"ID,qty\n01,2","after":"qty,ID\n3,01","keys":["ID"],"format":"csv"}"#),
        "compare_lists": .init(Self.pageFields + [
            .init("filter", "篩選", .text, "different", choices: ["all","different","left_only","right_only","both","duplicates","left_more","right_more"]),
            .init("ignore_case", "忽略英文大小寫", .toggle), .init("trim", "修剪空白", .toggle, "true"),
            .init("left", "左側清單", .paragraph), .init("right", "右側清單", .paragraph)
        ], defaultPageSize: 50, example: #"{"left":"A\nA\nB","right":"A\nC","filter":"different","trim":true}"#),
        "url_inspect": .init([
            .init("url", "網址"), .init("base", "基底網址"), .init("remove_tracking", "移除追蹤參數", .toggle, "true")
        ], example: #"{"url":"https://example.org/?a=1&utm_source=test","remove_tracking":true}"#),
        "batch_plan": .init([
            .init("capacity", "每批上限", .integer), .init("reserve", "每批預留", .integer, "0"),
            .init("strategy", "分批方式", .text, "ordered", choices: ["ordered", "compact"],
                  titles: ["ordered":"依原順序", "compact":"緊密分裝"])
        ], .init("items", [
            .init("name", "項目名稱"), .init("size", "用量", .integer)
        ], max: 256), example: #"{"capacity":60,"reserve":5,"strategy":"ordered","items":[{"name":"進度報告","size":20},{"name":"預算討論","size":30},{"name":"排程確認","size":15}]}"#),
        "xml_inspect": .init([
            .init("format", "輸出格式", .text, "list", choices: ["list","text","xml","json"],
                  titles: ["list":"元素清單", "text":"節點文字", "xml":"XML", "json":"JSON"]),
            .init("query", "搜尋元素、屬性或文字", visible: listing),
            .init("limit", "每頁筆數", .integer, "20", visible: listing),
            .init("offset", "起始索引", .integer, "0", visible: listing),
            .init("path", "元素路徑（留空讀取根元素）", visible: { $0["format"] != "list" }),
            .init("xml", "XML 內容", .paragraph)
        ], defaultPageSize: 20, example: #"{"xml":"<orders>\n  <item id=\"A\">鍵盤</item>\n  <item id=\"B\">滑鼠</item>\n</orders>","format":"list","query":"item","limit":20,"offset":0}"#),
        "log_query": .init(Self.pageFields + [
            .init("level", "層級", .text, "all", choices: ["all","error","warn","info","debug","other"]),
            .init("query", "包含文字"), .init("exclude", "排除文字"), .init("context", "前後行數", .integer, "0"),
            .init("hours.unix_unit", "Unix 時間戳", choices: ["","s","ms","us","ns"],
                  titles: ["":"不解析","s":"秒 (s)","ms":"毫秒 (ms)","us":"微秒 (µs)","ns":"奈秒 (ns)"]),
            .init("hours.pointer", "JSON 時間欄位", minWidth: 150),
            .init("hours.from", "開始時分 (HH:MM)"), .init("hours.until", "結束時分（不含）"),
            .init("hours.time_zone", "地區時區 (IANA)", minWidth: 158, visible: { ($0["hours.utc_offset"] ?? "").isEmpty }),
            .init("hours.utc_offset", "目標偏移 (±HH:MM)", visible: { ($0["hours.time_zone"] ?? "").isEmpty }),
            .init("hours.assume_offset", "缺少來源偏移時採用", visible: {
                !($0["hours.time_zone"] ?? "").isEmpty || !($0["hours.utc_offset"] ?? "").isEmpty
            }),
            .init("text", "日誌內容", .paragraph)
        ], defaultPageSize: 20, example: #"{"text":"[1772953199] INFO ready\n[1772953200] ERROR timeout A\n[1772953210] WARN retry\n[1772960400] ERROR timeout B\n[1772960402] INFO done","hours":{"unix_unit":"s","time_zone":"Asia/Taipei"},"level":"all","context":0}"#),
        "frame_report": .init([
            .init("source", "來源", .text, "webview_interval", choices: ["webview_interval","desktop_submit"]),
            .init("refresh_millihertz", "更新率（mHz）", .integer, "60000"),
            .init("samples_us", "畫格耗時（微秒）", .integers)
        ], example: #"{"source":"webview_interval","refresh_millihertz":60000,"samples_us":[16600,33120,20100]}"#),
        "inference_report": .init([
            .init("workload", "工作負載"), .init("max_output_tokens", "輸出上限", .integer),
            .init("limits.min_runs", "最少樣本數", .integer),
            .init("limits.max_first_text_p95_ms", "首字 P95 上限 (ms)", .decimal),
            .init("limits.max_elapsed_p95_ms", "總計 P95 上限 (ms)", .decimal),
            .init("limits.min_generation_tps", "最低生成 Token/s", .decimal),
            .init("limits.min_end_to_end_tps", "最低端到端 Token/s", .decimal),
            .init("limits.max_first_text_p95_rise_pct", "首字 P95 增幅 ≤ %", .decimal),
            .init("limits.max_elapsed_p95_rise_pct", "總計 P95 增幅 ≤ %", .decimal),
            .init("limits.max_generation_drop_pct", "生成速度降幅 ≤ %", .decimal),
            .init("limits.max_end_to_end_drop_pct", "端到端降幅 ≤ %", .decimal),
            .init("baseline", "基準測速 JSON（比較時填寫）", .object)
        ], .init("samples", [
            .init("model", "模型"), .init("backend", "後端"), .init("first_text_ms", "首字（ms）", .integer),
            .init("elapsed_ms", "總計（ms）", .integer), .init("generated_tokens", "生成數", .integer),
            .init("generation_ms", "生成（ms）", .decimal)
        ]), example: #"{"workload":"demo-v1","max_output_tokens":64,"limits":{"max_first_text_p95_rise_pct":10,"max_elapsed_p95_rise_pct":5,"max_generation_drop_pct":2.5,"max_end_to_end_drop_pct":5},"samples":[{"model":"demo","backend":"metal","first_text_ms":130,"elapsed_ms":980,"generated_tokens":30,"generation_ms":800}],"baseline":{"workload":"demo-v1","max_output_tokens":64,"samples":[{"model":"demo","backend":"cpu","first_text_ms":150,"elapsed_ms":1000,"generated_tokens":30,"generation_ms":850}]}}"#),
        "tool_profile": .init([
            .init("rank_by", "工具排行", choices: ["", "duration", "failures", "calls", "p95"],
                  titles: ["":"預設（累計耗時）", "duration":"累計耗時", "failures":"失敗次數", "calls":"呼叫次數", "p95":"P95 耗時"]),
            .init("stream", "本次 Codex JSONL 或 LocalAI SSE，留空則使用項目明細", .paragraph),
            .init("baseline", "比較基準（選填，貼上原始 JSON、Codex JSONL 或 LocalAI SSE）", .paragraph),
            .init("offset", "差異排行起點", .integer, "0", requestKey: "comparison_offset", visible: { $0["baseline"]?.isEmpty == false })
        ], .init("entries", [
            .init("namespace", "類別", .text, "cli", choices: ["cli","desktop","system"]),
            .init("name", "工具名稱"), .init("status", "狀態", .text, "returned",
                choices: ["returned","state_verified","failed","outcome_unknown","not_dispatched","running"]),
            .init("duration_ms", "耗時（ms）", .integer)
        ], max: 512, alternative: "stream"), defaultPageSize: 12, example: #"{"entries":[{"namespace":"cli","name":"calculate","status":"returned","duration_ms":12},{"namespace":"cli","name":"calculate","status":"failed","duration_ms":6}]}"#),
        "meeting_windows": .init([
            .init("at", "搜尋起點（含 UTC 時差）"),
            .init("days", "搜尋天數", .integer, "7"), .init("minutes", "會議分鐘", .integer, "45"),
            .init("limit", "每頁筆數", .integer, "6"), .init("offset", "起始索引", .integer, "0")
        ], .init("people", [
            .init("name", "成員名稱"), .init("zone", "城市或 IANA 時區"),
            .init("weekdays", "工作日（週一至日為 1–7）", .text, "12345"),
            .init("hours", "當地時段（逗號分隔）", .text, "09:00-18:00", minWidth: 202)
        ], max: 12), defaultPageSize: 6, example: #"{"at":"2026-03-09T00:00:00Z","minutes":45,"days":7,"limit":6,"offset":0,"people":[{"name":"小安","zone":"台北","weekdays":"12345","hours":"09:00-12:00,13:00-19:00"},{"name":"Sam","zone":"Europe/London","weekdays":"12345","hours":"08:30-17:30"},{"name":"葵","zone":"東京","weekdays":"12345","hours":"10:00-20:00"}]}"#),
        "meeting_poll": .init([
            .init("minimum", "最低人數", .integer, "1"), .init("slots", "候選時段（每行一項）", .lines)
        ], .init("people", [
            .init("name", "成員名稱"), .init("votes", "回覆（Y 可、? 待定、N 不可、- 未回覆）"),
            .init("required", "必到", .toggle)
        ], max: 64), example: #"{"slots":["週一 10:00","週二 14:00","週三 16:00"],"minimum":3,"people":[{"name":"小安","votes":"YY?","required":true},{"name":"小敏","votes":"Y?Y"},{"name":"志明","votes":"NY-"},{"name":"怡君","votes":"?YY"}]}"#),
        "usage_report": .init([
            .init("rates", "每百萬 Token 費率（選填 JSON 陣列）", .jsonValue),
            .init("budget", "總預算（選填）", visible: { !($0["rates"] ?? "").isEmpty }),
            .init("context_window", "視窗大小或 auto", .integerOrAuto),
            .init("reserve_output", "預留輸出", .integer, visible: { !($0["context_window"] ?? "").isEmpty }),
            .init("group_by", "分組方式", choices: ["","model"], titles: ["":"不分組","model":"按模型分組"]),
            .init("limit", "每頁筆數", .integer, "20", visible: { $0["group_by"] == "model" }),
            .init("offset", "起始索引", .integer, "0", visible: { $0["group_by"] == "model" })
        ], .init("records", [
            .init("input_tokens", "輸入 Token", .integer), .init("cached_input_tokens", "快取 Token", .integer),
            .init("output_tokens", "輸出 Token", .integer), .init("reasoning_output_tokens", "推理 Token", .integer),
            .init("model", "模型"), .init("context_size", "視窗大小", .integer),
            .init("preflight_tokens", "預檢輸入 Token", .integer)
        ]), defaultPageSize: 20, example: #"{"context_window":"auto","reserve_output":256,"group_by":"model","limit":20,"offset":0,"records":[{"model":"agent-a","context_size":4096,"input_tokens":3900,"preflight_tokens":3850,"cached_input_tokens":1950,"output_tokens":180,"reasoning_output_tokens":90},{"model":"local-b","context_size":2048,"input_tokens":1200,"preflight_tokens":1210,"output_tokens":320}]}"#),
        "desktop.calculate_flow": .init([
            .init("plan_only", "只檢查流程", .toggle, "true"),
            .init("profile", "執行時計時", .toggle),
            .init("timeout_ms", "流程時限（毫秒）", .integer),
            .init("failure_context", "顯示失敗階段", .toggle, "true"),
            .init("inputs", "共用輸入（JSON 物件）", .object),
            .init("batch", "批次設定（JSON 物件）", .object),
            .init("row_indices", "只處理這些索引（從 0 起算，逗號分隔）", .integers,
                  visible: { $0["batch"]?.isEmpty == false }),
            .init("continue_on_error", "單筆出錯時繼續", .toggle,
                  visible: { $0["batch"]?.isEmpty == false }),
            .init("failures_only", "只列失敗", .toggle,
                  visible: { $0["batch"]?.isEmpty == false }),
            .init("input_schema", "輸入規格（JSON 物件）", .object),
            .init("output_schema", "輸出規格（JSON 物件）", .object),
            .init("outputs", "選取輸出（JSON 物件）", .object)
        ], .init("calls", [
            .init("name", "工具名稱", .tool, "calculate"), .init("arguments", "參數（JSON 物件）", .object, "{}")
        ], max: 16), example: #"{"plan_only":true,"failure_context":true,"inputs":{"hours":"36 * 8"},"calls":[{"name":"calculate","arguments":{"expression":{"from":"inputs","pointer":"/hours"}}},{"name":"text_stats","arguments":{"text":{"from":0,"pointer":"/result"}}}],"outputs":{"total":{"from":0,"pointer":"/result"},"digits":{"from":1,"pointer":"/characters"}}}"#)
    ]
}

struct LocalRequestDraft {
    typealias Values = [String: String]
    typealias Field = LocalRequestSpec.Field

    struct Row: Identifiable {
        let id = UUID()
        var values: Values
    }

    let spec: LocalRequestSpec
    var values: Values
    var rows = [Row]()

    init(_ spec: LocalRequestSpec) {
        self.spec = spec
        values = Self.initial(spec.fields)
        if let grid = spec.grid {
            rows = (0..<grid.minRows).map { _ in Row(values: Self.initial(grid.columns)) }
        }
    }

    private static func initial(_ fields: [Field]) -> Values {
        Dictionary(uniqueKeysWithValues: fields.map { ($0.id, $0.initial) })
    }

    mutating func append() {
        guard let grid = spec.grid, rows.count < grid.maxRows else { return }
        rows.append(Row(values: Self.initial(grid.columns)))
        resetPage()
    }

    mutating func remove(_ id: UUID) {
        guard let grid = spec.grid, rows.count > grid.minRows else { return }
        rows.removeAll { $0.id == id }
        resetPage()
    }

    mutating func resetPage() {
        if spec.defaultPageSize != nil { values["offset"] = "0" }
    }

    // 只有單一頂層文字欄位才提供表格編輯器，避免重寫其他輸入或共用設定。
    var flowTable: (key: String, format: String, text: String)? {
        guard spec.grid?.key == "calls", let batch = values["batch"], let inputs = values["inputs"],
              let spec = try? JSONSerialization.jsonObject(with: Data(batch.utf8)) as? [String: Any],
              let format = spec["format"] as? String, ["csv", "tsv"].contains(format),
              let table = try? JSONDecoder().decode(Values.self, from: Data(inputs.utf8)),
              table.count == 1, let (name, text) = table.first,
              (try? Self.fragments(inputs).count) == 1,
              spec["pointer"] as? String == "/" + name.replacingOccurrences(of: "~", with: "~0")
                  .replacingOccurrences(of: "/", with: "~1") else { return nil }
        return (name, format, text)
    }

    mutating func replaceFlowTable(_ text: String, key: String, resetSelection: Bool) throws {
        guard flowTable?.key == key else { throw Self.invalidTable }
        let updated = try Self.json([key: text])
        if resetSelection {
            guard !text.isEmpty, updated.utf8.count <= 65536 else { throw Self.invalidTable }
            values["row_indices"] = ""
        }
        edit("inputs", value: updated)
    }

    // 從剪貼簿明確匯入純文字。先檢查全部欄數與列數，成功後才一次替換。
    mutating func paste(_ text: String) throws {
        guard let grid = spec.grid, !text.isEmpty, text.utf8.count <= 256 * 1024 else {
            throw Self.invalidTable
        }
        var lines = text.split(omittingEmptySubsequences: false, whereSeparator: \.isNewline)
        if lines.last?.isEmpty == true { lines.removeLast() }
        guard (grid.minRows...grid.maxRows).contains(lines.count), !lines.isEmpty else { throw Self.invalidTable }
        let imported = try lines.map { line -> Row in
            let cells = line.split(separator: "\t", omittingEmptySubsequences: false)
            guard !line.isEmpty, cells.count <= grid.columns.count else { throw Self.invalidTable }
            var record = Self.initial(grid.columns)
            for (column, cell) in zip(grid.columns, cells) {
                let value = String(cell)
                guard column.choices.isEmpty || column.choices.contains(value) else { throw Self.invalidTable }
                if column.kind == .toggle {
                    guard ["", "true", "false"].contains(value.lowercased()) else { throw Self.invalidTable }
                    record[column.id] = value.lowercased()
                } else {
                    record[column.id] = value
                }
            }
            return Row(values: record)
        }
        rows = imported
        resetPage()
    }

    private static var invalidTable: LocalToolFailure {
        LocalToolFailure(String(localized: "請確認列數、欄位順序與選項，使用 Tab 分欄。"))
    }
    private static var unsupported: LocalToolFailure {
        LocalToolFailure(String(localized: "表單無法完整呈現這筆資料，已保留原始輸入。"))
    }
    private static func integer(_ value: String, _ key: String) throws -> Int {
        guard let n = Int(value) else {
            throw LocalToolFailure(key + " · " + String(localized: "請輸入整數"))
        }
        return n
    }

    private func object(_ fields: [Field], _ data: Values) throws -> [String: Any] {
        var result: [String: Any] = [:]
        for field in fields {
            guard let value = data[field.id], !value.isEmpty else { continue }
            let encoded: Any
            switch field.kind {
            case .selector, .jsonValue: continue
            case .text, .tool, .paragraph: encoded = value
            case .integerOrAuto:
                if value == "auto" { encoded = value }
                else { encoded = try Self.integer(value, field.id) }
            case .decimal:
                guard let number = Double(value), number.isFinite else {
                    throw LocalToolFailure(field.id + " · " + String(localized: "請輸入數值"))
                }
                encoded = number
            case .integer: encoded = try Self.integer(value, field.id)
            case .toggle: encoded = value == "true"
            case .lines: encoded = value.split(whereSeparator: \.isNewline).map(String.init)
            case .numbers:
                encoded = value.split { $0.isWhitespace || $0 == "," || $0 == "，" }.map(String.init)
            case .integers:
                encoded = try value.split { $0.isWhitespace || $0 == "," || $0 == "，" }.map { try Self.integer(String($0), field.id) }
            case .object:
                guard let attributes = try JSONSerialization.jsonObject(with: Data(value.utf8)) as? [String: Any] else {
                    throw LocalToolFailure(String(localized: "參數必須是 JSON 物件"))
                }
                encoded = attributes
            }
            let path = field.requestKey.split(separator: ".", maxSplits: 1).map(String.init)
            if path.count == 2 {
                var nested = result[path[0]] as? [String: Any] ?? [:]
                nested[path[1]] = encoded
                result[path[0]] = nested
            } else {
                result[field.requestKey] = encoded
            }
        }
        return result
    }

    // 編輯查詢條件後從第一頁開始，並清除依賴條件已不適用的選項。
    mutating func edit(_ key: String, value: String) {
        if spec.grid?.key == "columns", key == "format" || key == "data", values[key] != value {
            rows.removeAll()
        }
        if key == "filter", values[key] != value, spec.fields.contains(where: { $0.id == "reason" }) {
            values["reason"] = ""
        }
        if key == "group", value == "category", values["category"] != nil {
            values["category"] = ""
        }
        if key == "batch" && value.isEmpty {
            values["continue_on_error"] = ""
            values["failures_only"] = ""
            values["row_indices"] = ""
        }
        values[key] = value
        if key != "offset", spec.defaultPageSize != nil { values["offset"] = "0" }
        for field in spec.fields {
            if let options = field.available(values), !options.contains(values[field.id] ?? "") {
                values[field.id] = field.initial
            }
        }
    }

    var activeFields: [Field] {
        spec.fields.filter { $0.visible(values) }
    }

    var activeGrid: LocalRequestSpec.GridSpec? {
        if let other = spec.grid?.alternative, values[other]?.isEmpty == false { return nil }
        return spec.grid
    }

    func request() throws -> String {
        var result = try object(activeFields, values)
        if let grid = activeGrid, !rows.isEmpty {
            if grid.tsv {
                result[grid.key] = try rows.map { row in
                    var cells = grid.columns.map { row.values[$0.id] ?? "" }
                    guard !cells.contains(where: { $0.contains("\t") || $0.contains(where: \.isNewline) }) else {
                        throw Self.invalidTable
                    }
                    while cells.count > 1 && cells.last == "" { cells.removeLast() }
                    return cells.joined(separator: "\t")
                }.joined(separator: "\n")
            } else {
                result[grid.key] = try rows.map { try object(grid.columns, $0.values) }
            }
        }
        let fragments = activeFields.filter { $0.kind == .jsonValue }
        guard !fragments.isEmpty else { return try Self.json(result) }
        var entries = try result.mapValues { try Self.json($0) }
        for field in fragments {
            guard let text = values[field.id], !text.isEmpty else { continue }
            guard text.utf8.count <= 65536,
                  (try? JSONSerialization.jsonObject(with: Data(text.utf8), options: .fragmentsAllowed)) != nil else {
                throw LocalToolFailure(field.id + " · " + String(localized: "請確認 JSON 格式與大小"))
            }
            entries[field.requestKey] = text
        }
        let pairs = try entries.keys.sorted().map { try Self.json($0) + ":" + entries[$0]! }
        return "{" + pairs.joined(separator: ",") + "}"
    }

    // 保留 JSON 欄位的原始字面值。數值精度、重複鍵與規格驗證交給共用引擎。
    // 只切開已驗證的最外層物件，字串內及巢狀物件中的逗號不分欄。
    private static func fragments(_ request: String) throws -> Values {
        let bytes = Array(request.utf8)
        var depth = 0, start = 0
        var quoted = false, escaped = false
        var key: String?
        var parts = Values()
        func slice(_ end: Int) -> String {
            String(decoding: bytes[start..<end], as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines)
        }
        for (i, byte) in bytes.enumerated() {
            if quoted {
                if escaped { escaped = false }
                else if byte == 92 { escaped = true }
                else if byte == 34 { quoted = false }
                continue
            }
            if byte == 34 { quoted = true; continue }
            if byte == 123 || byte == 91 {
                depth += 1
                if depth == 1 { start = i + 1 }
            } else if depth == 1 && byte == 58 {
                key = try JSONDecoder().decode(String.self, from: Data(slice(i).utf8))
                start = i + 1
            } else if depth == 1 && (byte == 44 || byte == 125) {
                if let name = key {
                    guard parts[name] == nil else { throw unsupported }
                    parts[name] = slice(i)
                }
                key = nil
                start = i + 1
            }
            if byte == 125 || byte == 93 { depth -= 1 }
        }
        return parts
    }



    private static func json(_ value: Any) throws -> String {
        let data = try JSONSerialization.data(withJSONObject: value, options: [.sortedKeys, .withoutEscapingSlashes, .fragmentsAllowed])
        return String(decoding: data, as: UTF8.self)
    }

    private static func decode(_ fields: [Field], _ raw: [String: Any]) throws -> Values {
        var result = Values()
        for field in fields {
            let value = field.requestKey.split(separator: ".").reduce(raw as Any?) { parent, key in
                (parent as? [String: Any])?[String(key)]
            }
            guard let value else { continue }
            let text: String
            switch field.kind {
            case .selector: throw unsupported
            case .jsonValue: continue
            case .text, .paragraph, .tool: text = value as? String ?? ""
            case .integerOrAuto:
                text = (value as? String) ?? (value as? NSNumber)?.stringValue ?? ""
            case .integer, .decimal: text = (value as? NSNumber)?.stringValue ?? ""
            case .toggle: text = (value as? Bool) == true ? "true" : "false"
            case .lines: text = (value as? [String] ?? []).joined(separator: "\n")
            case .numbers: text = (value as? [String] ?? []).joined(separator: ", ")
            case .integers: text = (value as? [Int] ?? []).map(String.init).joined(separator: ", ")
            case .object:
                guard let item = value as? [String: Any] else { throw unsupported }
                text = try json(item)
            }
            guard field.choices.isEmpty || field.choices.contains(text) else { throw unsupported }
            result[field.id] = text
        }
        return result
    }

    init(_ spec: LocalRequestSpec, request: String) throws {
        self.init(spec)
        guard request.utf8.count <= 256 * 1024,
              let raw = try? JSONSerialization.jsonObject(with: Data(request.utf8)) as? [String: Any] else {
            throw Self.unsupported
        }
        values = try Self.decode(spec.fields, raw)
        if let grid = spec.grid {
            if grid.tsv, let table = raw[grid.key] as? String {
                let offset = values["offset"]
                try paste(table)
                values["offset"] = offset
            } else if let records = raw[grid.key] as? [[String: Any]] {
                guard (grid.minRows...grid.maxRows).contains(records.count) else { throw Self.unsupported }
                rows = try records.map { Row(values: try Self.decode(grid.columns, $0)) }
            }
        }
        if spec.fields.contains(where: { $0.kind == .jsonValue }) {
            let parts = try Self.fragments(request)
            for field in spec.fields where field.kind == .jsonValue { values[field.id] = parts[field.requestKey] }
            for field in spec.fields where field.kind == .selector {
                let selected = field.choices.filter { parts[$0] != nil }
                guard selected.count == 1 else { throw Self.unsupported }
                values[field.id] = selected[0]
            }
            var keys = Set(activeFields.filter { $0.kind != .selector }.map(\.requestKey))
            if let grid = activeGrid { keys.insert(grid.key) }
            guard Set(parts.keys).isSubset(of: keys) else { throw Self.unsupported }
            let restored = try JSONSerialization.jsonObject(with: Data(self.request().utf8))
            guard try Self.json(restored) == Self.json(raw) else { throw Self.unsupported }
            return
        }
        // 額外欄位、未支援的型別與進階用法繼續在原文模式編輯，不能靜默遺失。
        guard try self.request() == Self.json(raw) else { throw Self.unsupported }
    }
}

// 表格須保留原始引號、Tab 和換行，寬列可水平捲動。
private struct LocalTableText: NSViewRepresentable {
    @Binding var text: String
    @Environment(\.isEnabled) private var enabled

    @MainActor final class Coordinator: NSObject, NSTextViewDelegate {
        var text: Binding<String>
        init(_ text: Binding<String>) { self.text = text }
        func textDidChange(_ notification: Notification) {
            guard let editor = notification.object as? NSTextView else { return }
            text.wrappedValue = editor.string
        }
    }

    func makeCoordinator() -> Coordinator { Coordinator($text) }

    func makeNSView(context: Context) -> NSScrollView {
        let scroll = NSTextView.scrollableTextView()
        scroll.drawsBackground = false
        scroll.hasHorizontalScroller = true
        scroll.autohidesScrollers = true
        let editor = scroll.documentView as! NSTextView
        editor.identifier = NSUserInterfaceItemIdentifier("local-table-text")
        editor.isRichText = false
        editor.allowsUndo = true
        editor.drawsBackground = false
        editor.isAutomaticQuoteSubstitutionEnabled = false
        editor.isAutomaticDashSubstitutionEnabled = false
        editor.isAutomaticTextReplacementEnabled = false
        editor.isAutomaticSpellingCorrectionEnabled = false
        editor.isContinuousSpellCheckingEnabled = false
        editor.font = .monospacedSystemFont(ofSize: NSFont.systemFontSize, weight: .regular)
        editor.isHorizontallyResizable = true
        editor.textContainer?.widthTracksTextView = false
        editor.textContainer?.containerSize = NSSize(width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude)
        let style = NSMutableParagraphStyle()
        style.tabStops = []
        style.defaultTabInterval = 112
        editor.defaultParagraphStyle = style
        editor.typingAttributes[.paragraphStyle] = style
        editor.delegate = context.coordinator
        return scroll
    }

    func updateNSView(_ scroll: NSScrollView, context: Context) {
        guard let editor = scroll.documentView as? NSTextView else { return }
        context.coordinator.text = $text
        editor.isEditable = enabled
        guard !editor.hasMarkedText(), !editor.string.utf8.elementsEqual(text.utf8) else { return }
        editor.string = text
        if let style = editor.defaultParagraphStyle, let storage = editor.textStorage {
            storage.addAttribute(.paragraphStyle, value: style, range: NSRange(location: 0, length: storage.length))
        }
    }
}

struct LocalFormEditor: View {
    @ObservedObject var model: LocalToolsModel
    let draft: LocalRequestDraft
    typealias Field = LocalRequestSpec.Field

    private func binding(_ field: Field, row: UUID?) -> Binding<String> {
        let id = model.tool?.id
        return Binding(get: {
            guard let row else {
                return model.form?.values[field.id] ?? (id == "table_profile" ? field.initial : "")
            }
            return model.form?.rows.first { $0.id == row }?.values[field.id] ?? ""
        }, set: { value in
            guard model.tool?.id == id else { return }
            if let row {
                guard let index = model.form?.rows.firstIndex(where: { $0.id == row }) else { return }
                model.form?.rows[index].values[field.id] = value
                model.form?.resetPage()
            } else {
                model.form?.edit(field.id, value: value)
            }
        })
    }

    private func label(_ field: Field) -> Text { Text(LocalizedStringKey(field.label)) }

    @ViewBuilder private func input(_ field: Field, row: UUID? = nil) -> some View {
        let value = binding(field, row: row)
        let choices = field.kind == .tool
            ? model.flowTools
            : field.available(draft.values) ?? field.choices
        if field.kind == .toggle {
            let toggle = Toggle(isOn: Binding(get: { value.wrappedValue == "true" },
                                              set: { value.wrappedValue = $0 ? "true" : "false" })) { label(field) }
            if row != nil {
                toggle.toggleStyle(.checkbox).labelsHidden()
            } else if field.id == "continue_on_error" {
                toggle.toggleStyle(.switch).controlSize(.small)
                    .help("單筆資料錯誤時繼續檢查其他列。超過用量上限時，整批停止。")
            } else if field.id == "failures_only" {
                toggle.toggleStyle(.switch).controlSize(.small)
                    .help("成功列只保留統計。若要檢查所有列，請同時開啟「單筆出錯時繼續」。")
            } else {
                toggle.toggleStyle(.switch).controlSize(.small)
            }
        } else if !choices.isEmpty {
            Picker(selection: value) {
                if !choices.contains(value.wrappedValue) {
                    Text(verbatim: value.wrappedValue.isEmpty ? "—" : value.wrappedValue).tag(value.wrappedValue)
                }
                ForEach(choices, id: \.self) { option in
                    Text(LocalizedStringKey(field.titles[option] ?? option)).tag(option)
                }
            } label: { label(field) }
                .labelsHidden().frame(maxWidth: .infinity)
        } else if field.id == "row_indices" {
            TextField("", text: value, prompt: Text(verbatim: "0, 2, 3")).labelsHidden()
        } else if [.paragraph, .jsonValue, .lines, .integers].contains(field.kind) || field.id == "baseline" {
            TextEditor(text: value)
                .font(.system(.body, design: .monospaced))
                .scrollContentBackground(.hidden)
                .frame(height: field.kind == .lines ? 52 : 96).padding(7)
                .background(.background, in: RoundedRectangle(cornerRadius: 8))
                .overlay(RoundedRectangle(cornerRadius: 8).stroke(.quaternary))
                .accessibilityLabel(label(field))
        } else {
            TextField("", text: value, prompt: prompt(field))
                .textFieldStyle(.roundedBorder)
                .controlSize(row == nil ? .large : .regular)
                .accessibilityLabel(label(field))
        }
    }

    private func prompt(_ field: Field) -> Text? {
        switch field.id {
        case "timeout_ms": return Text(verbatim: "1–600000")
        case "at": return Text(verbatim: "2026-03-09T08:00:00+08:00")
        case "date", "as_of": return Text(verbatim: "2026-12-18")
        case "from", "to": return field.kind == .text ? Text(verbatim: "YYYY-MM-DD") : nil
        case "start", "end": return Text(verbatim: draft.spec.grid?.key == "shifts" ? "09:00" : "2026-12-18")
        case "score": return Text("待評")
        case "scenarios": return Text(verbatim: "70, 80, 90")
        case "size": return Text(verbatim: model.tool?.id == "storage_report" ? ">=10MiB" : "4")
        case "weight": return Text(verbatim: "20")
        case "url": return Text(verbatim: "https://example.org/")
        default: return nil
        }
    }

    private func block(_ field: Field) -> some View {
        VStack(alignment: .leading, spacing: 5) {
            if field.kind != .toggle { label(field).font(.callout.weight(.medium)) }
            input(field)
                .accessibilityIdentifier("local-form-" + field.id)
        }.frame(maxWidth: .infinity, alignment: .leading)
    }

    private func tableEditor(_ table: (key: String, format: String, text: String)) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                Text("表格資料（含表頭）").font(.callout.weight(.medium))
                Text(verbatim: table.key + " · " + table.format.uppercased()).foregroundStyle(.secondary).lineLimit(1)
                Spacer()
                Button("貼上試算表", systemImage: "doc.on.clipboard") { model.pasteFlowTable(from: .general) }
            }
            LocalTableText(text: Binding(get: { table.text }, set: { value in
                model.updateFlowTable(value, key: table.key)
            }))
            .frame(maxWidth: .infinity).frame(height: 98).padding(7)
            .background(.background, in: RoundedRectangle(cornerRadius: 8))
            .overlay(RoundedRectangle(cornerRadius: 8).stroke(.quaternary))
            .accessibilityLabel("表格資料（含表頭）")
            .accessibilityIdentifier("local-form-inputs")
        }
    }

    var body: some View {
        let table = draft.flowTable
        let fields = draft.activeFields.filter { table == nil || $0.id != "inputs" }
        let wide = fields.filter { [.paragraph, .jsonValue, .lines, .integers, .object].contains($0.kind) || ["url", "base", "baseline", "at"].contains($0.id) }
        let compact = fields.filter { field in !wide.contains { $0.id == field.id } }
        if !fields.isEmpty {
            VStack(alignment: .leading, spacing: 12) {
                if let table { tableEditor(table) }
                if !compact.isEmpty {
                    let columns = compact.contains { $0.id == "failures_only" } ? 3 : (compact.count == 5 ? 5 : 4)
                    let count = min(compact.count, columns)
                    LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 12), count: count),
                              alignment: .leading, spacing: 12) {
                        ForEach(compact) { field in block(field) }
                    }
                }
                if table != nil {
                    if let selection = wide.first(where: { $0.id == "row_indices" }) {
                        HStack {
                            label(selection).font(.callout)
                            input(selection).frame(maxWidth: 170).accessibilityLabel(label(selection))
                        }
                    }
                    DisclosureGroup("批次設定與計算步驟") {
                        VStack(alignment: .leading, spacing: 10) {
                            wideFields(wide.filter { $0.id != "row_indices" })
                            if let grid = draft.activeGrid { entries(grid) }
                        }.padding(.top, 8)
                    }
                } else {
                    wideFields(wide)
                }
            }
            .padding(14).background(Color.accentColor.opacity(0.045), in: RoundedRectangle(cornerRadius: 10))
        }
        if table == nil, let grid = draft.activeGrid, grid.minRows > 0 || !draft.rows.isEmpty || grid.key == "rules" { entries(grid) }
    }

    @ViewBuilder private func wideFields(_ wide: [Field]) -> some View {
        if wide.count == 3 { block(wide[0]) }
        if !wide.isEmpty {
            LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 12), count: min(2, wide.count)), alignment: .leading) {
                ForEach(wide.dropFirst(wide.count == 3 ? 1 : 0)) { field in block(field) }
            }
        }
    }

    private func entries(_ grid: LocalRequestSpec.GridSpec) -> some View {
        VStack(alignment: .leading, spacing: 9) {
            HStack {
                if grid.key == "tables" { Text("來源表格").font(.headline) }
                else if grid.key == "additional" { Text("其他容量").font(.headline) }
                else if grid.key == "columns" || grid.key == "rules" { Text("欄位規則").font(.headline) }
                else if grid.key == "calls" { Text("計算步驟").font(.headline) }
                else { Text("項目明細").font(.headline) }
                Text(draft.rows.count, format: .number).font(.caption).foregroundStyle(.secondary)
                Spacer()
                Button("新增項目", systemImage: "plus") { model.form?.append() }
                    .disabled(draft.rows.count >= grid.maxRows)
                if !grid.columns.contains(where: { $0.kind == .paragraph }) {
                    Button("貼上試算表", systemImage: "doc.on.clipboard") { model.pasteRows(from: .general) }
                        .help("以 Tab 分欄，取代目前明細")
                }
            }
            if grid.key == "rules" {
                Text("欄號與資料列從 1 開始，列號不含標題。問題列範圍與僅統計不含欄名。")
                    .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            if !draft.rows.isEmpty {
                HStack(spacing: 8) {
                    if grid.key == "calls" { Text("#").frame(width: 24) }
                    ForEach(grid.columns) { column in
                        label(column).font(.caption).foregroundStyle(.secondary)
                            .frame(minWidth: column.minWidth, maxWidth: .infinity,
                                   alignment: column.kind == .toggle || !column.choices.isEmpty ? .center : .leading)
                    }
                    Color.clear.frame(width: 22, height: 1)
                }
                LazyVStack(spacing: 7) {
                    ForEach(draft.rows) { row in
                        HStack(spacing: 8) {
                            if grid.key == "calls", let index = draft.rows.firstIndex(where: { $0.id == row.id }) {
                                Text(verbatim: String(index)).monospacedDigit().frame(width: 24)
                            }
                            ForEach(grid.columns) { column in
                                input(column, row: row.id)
                                    .frame(minWidth: column.minWidth, maxWidth: .infinity)
                            }
                            Button("移除", systemImage: "xmark") { model.form?.remove(row.id) }
                                .labelStyle(.iconOnly).buttonStyle(.borderless).frame(width: 22)
                                .disabled(draft.rows.count <= grid.minRows)
                        }
                    }
                }
            }

        }
    }
}
#endif
