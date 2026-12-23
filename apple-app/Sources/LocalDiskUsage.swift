#if os(macOS)
import AppKit
import SwiftUI

struct LocalDiskFilter: Sendable {
    var size = ""
    var allocated = ""
    var modified = ""

    var arguments: [String] {
        var args: [String] = []
        for (key, raw) in [("--size", size), ("--allocated", allocated), ("--modified", modified)] {
            let value = raw.trimmingCharacters(in: .whitespacesAndNewlines)
            if !value.isEmpty { args += [key, value] }
        }
        return args
    }
}

struct LocalDiskReport: Codable, Sendable {
    static let pageSize = 32
    struct Sharing: Codable, Sendable {
        let private_bytes, shared_bytes, unclassified_bytes: UInt64
        let unclassified_files: Int

        func amount(_ bytes: UInt64) -> String {
            if unclassified_files > 0 && bytes == 0 { return "—" }
            let prefix = unclassified_files > 0 ? "≥ " : ""
            return prefix + LocalToolReport.Storage.size(String(bytes))
        }
    }
    struct Summary: Codable, Sendable {
        let logical_bytes, allocated_bytes: UInt64
        let files: Int
        let sharing: Sharing?
    }
    struct Item: Codable, Sendable {
        let name: String
        let name_hex: String?
        let folder: Bool
        let files: Int
        let logical_bytes, allocated_bytes: UInt64
        let sharing: Sharing?

        var label: String { LocalDuplicateReport.Member(path: name, path_hex: name_hex).label }
        var canOpen: Bool {
            name_hex == nil && !name.isEmpty && name != "." && name != ".." && !name.contains("/")
        }

        // 空檔仍有一個已統計的檔案。只有已歸入別處的額外硬連結才是零個。
        var countedElsewhere: Bool { !folder && files == 0 }

        func score(_ sort: String) -> UInt64 {
            switch sort {
            case "private": return sharing?.private_bytes ?? 0
            case "shared": return sharing?.shared_bytes ?? 0
            case "logical": return logical_bytes
            case "difference": return max(logical_bytes, allocated_bytes) - min(logical_bytes, allocated_bytes)
            default: return allocated_bytes
            }
        }
    }

    struct Conditions: Codable, Sendable {
        let size, allocated, modified, modified_from, modified_through: String?
        var query: LocalDiskFilter {
            LocalDiskFilter(size: size ?? "", allocated: allocated ?? "", modified: modified ?? "")
        }
    }

    let scope, sort: String
    let summary: Summary
    let filters: Conditions?
    let excluded: Summary?
    let entries_scanned, skipped_links_or_special, skipped_hard_links, skipped_mounts, skipped_offline, read_errors: Int
    let items: [Item]
    let offset, count: Int
    let next_offset: Int?

    var parent: String { scope.split(separator: "/").dropLast().joined(separator: "/") }
    var skipped: Int { skipped_links_or_special + skipped_mounts + skipped_offline + read_errors }
    func child(_ name: String) -> String { scope.isEmpty ? name : scope + "/" + name }
}

@MainActor final class LocalDiskModel: ObservableObject {
    @Published var filter = LocalDiskFilter() {
        didSet { copied = false; message = nil }
    }
    @Published private(set) var root: URL?
    @Published private(set) var report: LocalDiskReport?
    @Published private(set) var task: Task<Void, Never>?
    @Published private(set) var message: String?
    @Published private(set) var copied = false
    private let runner: LocalToolRunner

    init(runner: LocalToolRunner = LocalToolRunner()) { self.runner = runner }

    var changed: Bool {
        guard let report else { return false }
        return filter.arguments != (report.filters?.query.arguments ?? [])
    }

    func resetFilters() {
        guard task == nil else { return }
        filter = LocalDiskFilter()
        if changed || report == nil { scan() }
    }

    func open(_ folder: URL) {
        guard task == nil else { return }
        root = folder
        report = nil
        scan()
    }

    // 只在使用者選取的根目錄下逐層瀏覽。排序或翻頁時重新查詢，不保留所有檔名。
    func scan(scope: String? = nil, sort: String? = nil, offset: Int = 0) {
        guard task == nil, let root else { return }
        let path = scope ?? report?.scope ?? ""
        let order = sort ?? report?.sort ?? "allocated"
        let query = filter
        copied = false
        message = nil
        task = Task {
            defer { task = nil }
            do {
                let next = try await runner.footprint(root, scope: path, sort: order, offset: offset, filter: query)
                try Task.checkCancellation()
                report = next
            } catch {
                if !Task.isCancelled { message = error.localizedDescription }
            }
        }
    }

    func openItem(_ item: LocalDiskReport.Item) {
        guard task == nil, let root, let report, item.canOpen else { return }
        let path = report.child(item.name)
        if item.folder { scan(scope: path); return }
        let scoped = root.startAccessingSecurityScopedResource()
        defer { if scoped { root.stopAccessingSecurityScopedResource() } }
        guard let file = LocalDuplicateReport.Member(path: path, path_hex: nil).location(in: root) else {
            message = String(localized: "檔案位置已變更，請重新掃描。")
            return
        }
        NSWorkspace.shared.activateFileViewerSelecting([file])
    }

    func copy(to board: NSPasteboard) {
        guard task == nil, !changed, let report, let bytes = try? JSONEncoder().encode(report) else { return }
        board.clearContents()
        copied = board.setString(String(decoding: bytes, as: UTF8.self), forType: .string)
    }
}

struct LocalDiskUsage: View {
    @StateObject private var model: LocalDiskModel
    @Environment(\.dismiss) private var dismiss
    @AppStorage("appPalette") private var palette: AppPalette = .bright
    @State private var customDate = false

    init(model: LocalDiskModel? = nil) {
        _model = StateObject(wrappedValue: model ?? LocalDiskModel())
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 13) {
            HStack {
                Label("磁碟空間分析", systemImage: "internaldrive").font(.title2.bold())
                Spacer()
                if model.report != nil {
                    Button { model.copy(to: .general) } label: {
                        if model.copied { Label("已複製", systemImage: "checkmark") }
                        else { Label("複製 JSON", systemImage: "doc.on.clipboard") }
                    }.disabled(model.task != nil || model.changed)
                }
                Button("完成") { dismiss() }.keyboardShortcut(.cancelAction)
            }
            HStack {
                Button("選取資料夾", systemImage: "folder") {
                    let panel = NSOpenPanel()
                    panel.canChooseDirectories = true
                    panel.canChooseFiles = false
                    panel.allowsMultipleSelection = false
                    panel.resolvesAliases = false
                    if panel.runModal() == .OK, let url = panel.url { model.open(url) }
                }.disabled(model.task != nil)
                if let root = model.root {
                    if let report = model.report, !report.scope.isEmpty {
                        Button("上一層", systemImage: "arrow.up") { model.scan(scope: report.parent) }
                            .disabled(model.task != nil || model.changed)
                    }
                    let scope = model.report?.scope ?? ""
                    Text(verbatim: scope.isEmpty ? root.lastPathComponent : root.lastPathComponent + "/" + scope)
                        .lineLimit(1).truncationMode(.middle).help(root.path)
                }
                Spacer()
                if let task = model.task {
                    ProgressView().controlSize(.small)
                    Button("停止掃描") { task.cancel() }
                } else if model.root != nil && !model.changed {
                    Button("重新掃描", systemImage: "arrow.clockwise") { model.scan() }
                }
            }
            filters.disabled(model.task != nil)
            if let message = model.message {
                Label(message, systemImage: "exclamationmark.triangle")
                    .foregroundStyle(.red).lineLimit(2).textSelection(.enabled)
            } else if model.changed && model.task == nil {
                Label("條件已變更，按「篩選」更新結果。", systemImage: "info.circle")
                    .font(.callout).foregroundStyle(.secondary)
            }
            if let report = model.report {
                results(report).disabled(model.task != nil || model.changed).opacity(model.changed ? 0.54 : 1)
            } else {
                VStack(spacing: 10) {
                    Image(systemName: "externaldrive.badge.magnifyingglass").font(.system(size: 36))
                    Text("選取資料夾即可比較檔案大小與磁碟占用。")
                }.frame(maxWidth: .infinity, maxHeight: .infinity).foregroundStyle(.secondary)
            }
            Group {
                if model.report?.summary.sharing != nil {
                    Text("硬連結只計一次。共享區塊會在各複本分別計入，獨占量也不保證能全數釋放。")
                } else {
                    Text("僅統計一般檔案。硬連結只計一次，共享區塊可能讓實際可釋放的空間更少。")
                }
            }.font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
        }
        .padding(22).frame(width: 734, height: 626)
        .background(palette.surface).preferredColorScheme(palette.scheme)
        .onDisappear { model.task?.cancel() }
    }

    private var filters: some View {
        HStack(alignment: .bottom, spacing: 10) {
            VStack(alignment: .leading, spacing: 4) {
                Text("檔案大小").font(.caption).foregroundStyle(.secondary)
                TextField("檔案大小", text: $model.filter.size, prompt: Text(verbatim: ">=10MiB"))
                    .labelsHidden().help("單檔大小或範圍，例如 1MB..2GB")
            }
            VStack(alignment: .leading, spacing: 4) {
                Text("磁碟占用").font(.caption).foregroundStyle(.secondary)
                TextField("磁碟占用", text: $model.filter.allocated, prompt: Text(verbatim: ">=1MiB"))
                    .labelsHidden().help("依每個檔案的實際配置篩選，輸入 0 可找出未配置區塊的檔案。")
            }
            VStack(alignment: .leading, spacing: 4) {
                Text("修改日期").font(.caption).foregroundStyle(.secondary)
                if customDate {
                    HStack(spacing: 4) {
                        TextField("修改日期", text: $model.filter.modified, prompt: Text(verbatim: "YYYY-MM-DD.."))
                            .labelsHidden().help("可指定單日或日期範圍，例如 2026-01-01..2026-03-31")
                        Button("不限日期", systemImage: "xmark.circle.fill") {
                            customDate = false
                            model.filter.modified = ""
                        }.labelStyle(.iconOnly).buttonStyle(.plain)
                    }
                } else {
                    Picker("修改日期", selection: Binding(get: { model.filter.modified }, set: { value in
                        customDate = value == "custom"
                        model.filter.modified = customDate ? "" : value
                    })) {
                        Text("不限日期").tag("")
                        Text("最近 7 天").tag("last7d")
                        Text("最近 30 天").tag("last30d")
                        Text("上個月").tag("lastmonth")
                        Divider()
                        Text("早於最近 30 天").tag("<last30d")
                        Text("早於最近 90 天").tag("<last90d")
                        Text("早於最近 365 天").tag("<last365d")
                        Divider()
                        Text("自訂日期⋯").tag("custom")
                    }.labelsHidden()
                }
            }.frame(width: 182)
            Button("篩選") { model.scan() }.disabled(model.root == nil)
                .buttonStyle(.borderedProminent)
            Button("重設") {
                customDate = false
                model.resetFilters()
            }.disabled(!customDate && model.filter.arguments.isEmpty && !model.changed)
        }.textFieldStyle(.roundedBorder).onSubmit { model.scan() }
    }

    private func size(_ bytes: UInt64) -> String { LocalToolReport.Storage.size(String(bytes)) }

    private func metric(_ title: LocalizedStringKey, _ value: String) -> some View {
        VStack(alignment: .leading, spacing: 3) {
            Text(title).font(.caption).foregroundStyle(.secondary)
            Text(verbatim: value).font(.title3.weight(.semibold)).monospacedDigit()
        }.frame(maxWidth: .infinity, alignment: .leading)
    }

    private func results(_ report: LocalDiskReport) -> some View {
        let peak = max(1, report.items.map { $0.score(report.sort) }.max() ?? 0)
        let sharing = report.summary.sharing
        return VStack(alignment: .leading, spacing: 10) {
            HStack {
                metric("磁碟占用", size(report.summary.allocated_bytes))
                if let sharing {
                    metric("獨占", sharing.amount(sharing.private_bytes))
                    metric("共享", sharing.amount(sharing.shared_bytes))
                } else {
                    metric("檔案大小", size(report.summary.logical_bytes))
                }
                metric("檔案數", report.summary.files.formatted())
                if let excluded = report.excluded {
                    metric("條件外檔案", excluded.files.formatted())
                }
                metric("已略過", report.skipped.formatted())
            }.padding(12).background(.quaternary, in: RoundedRectangle(cornerRadius: 10))
            HStack {
                Picker("排序依據", selection: Binding(get: { report.sort }, set: { model.scan(sort: $0) })) {
                    Text("磁碟占用").tag("allocated")
                    Text("檔案大小").tag("logical")
                    Text("大小差距").tag("difference")
                    Text("獨占").tag("private")
                    Text("共享").tag("shared")
                }.pickerStyle(.segmented).labelsHidden().frame(maxWidth: 438)
                Spacer()
                if sharing != nil {
                    Text("獨占").frame(width: 112, alignment: .trailing)
                    Text("共享").frame(width: 112, alignment: .trailing)
                } else {
                    Text("檔案大小").frame(width: 112, alignment: .trailing)
                    Text("磁碟占用").frame(width: 112, alignment: .trailing)
                }
            }.font(.callout)
            if let sharing, sharing.unclassified_files > 0 {
                HStack {
                    Label("未判定", systemImage: "questionmark.circle")
                    Text(verbatim: "\(sharing.unclassified_files.formatted()) · \(size(sharing.unclassified_bytes))")
                    Text("僅統計已確認的區塊。破折號表示資料不足。")
                }.font(.caption).foregroundStyle(.secondary)
            }
            if report.read_errors > 0 || report.skipped_offline > 0 || report.skipped_mounts > 0 {
                Label("有項目無法讀取、尚未下載或位於其他掛載點，未列入統計。", systemImage: "exclamationmark.triangle")
                    .font(.caption).foregroundStyle(.orange)
            }
            ScrollView {
                LazyVStack(spacing: 0) {
                    ForEach(report.items.indices, id: \.self) { index in
                        let item = report.items[index]
                        row(item, share: Double(item.score(report.sort)) / Double(peak))
                        Divider()
                    }
                }
            }.id([report.scope, report.sort, String(report.offset)] + (report.filters?.query.arguments ?? []))
            .overlay {
                if report.items.isEmpty {
                    if report.filters != nil && report.count == 0 {
                        Text("沒有符合條件的檔案。").foregroundStyle(.secondary)
                    } else {
                        Text("此頁沒有項目。").foregroundStyle(.secondary)
                    }
                }
            }
            HStack {
                Text("已排除的額外硬連結")
                Text(verbatim: report.skipped_hard_links.formatted())
                Spacer()
                let first = report.items.isEmpty ? 0 : report.offset + 1
                let last = report.items.isEmpty ? 0 : report.offset + report.items.count
                Text(verbatim: "\(first)–\(last) / \(report.count)").monospacedDigit()
                Button("上一頁") { model.scan(offset: max(0, report.offset - LocalDiskReport.pageSize)) }
                    .disabled(report.offset == 0)
                Button("下一頁") { if let offset = report.next_offset { model.scan(offset: offset) } }
                    .disabled(report.next_offset == nil)
            }.font(.callout)
        }
    }

    private func row(_ item: LocalDiskReport.Item, share: Double) -> some View {
        HStack {
            Button { model.openItem(item) } label: {
                HStack(spacing: 8) {
                    Image(systemName: item.folder ? "folder.fill" : "doc").foregroundStyle(Color.accentColor)
                    Text(verbatim: item.label).lineLimit(1).truncationMode(.middle)
                    Spacer(minLength: 4)
                    if item.canOpen {
                        Image(systemName: item.folder ? "chevron.right" : "arrow.up.right.square")
                            .font(.caption).foregroundStyle(.secondary)
                    }
                }.contentShape(Rectangle())
            }.buttonStyle(.plain).disabled(!item.canOpen)
                .help(item.folder ? Text("開啟資料夾") : Text("在 Finder 中顯示"))
            GeometryReader { frame in
                Capsule().fill(.quaternary)
                Capsule().fill(Color.accentColor).frame(width: frame.size.width * share)
            }.frame(width: 130, height: 7).accessibilityHidden(true)
            if item.countedElsewhere {
                Label("硬連結，已計入", systemImage: "link")
                    .foregroundStyle(.secondary).frame(width: 232, alignment: .trailing)
            } else if let sharing = item.sharing {
                Text(verbatim: sharing.amount(sharing.private_bytes)).frame(width: 112, alignment: .trailing)
                Text(verbatim: sharing.amount(sharing.shared_bytes)).frame(width: 112, alignment: .trailing)
            } else {
                Text(verbatim: size(item.logical_bytes)).frame(width: 112, alignment: .trailing)
                Text(verbatim: size(item.allocated_bytes)).frame(width: 112, alignment: .trailing)
            }
        }.font(.callout).monospacedDigit().padding(.vertical, 9)
    }
}
#endif
