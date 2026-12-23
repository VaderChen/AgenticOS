#if os(macOS)
import AppKit
import SwiftUI

// 只接受明確選取的資料夾。清單、基準資料和 MCP 參數中的路徑都不會帶入。
struct LocalDuplicateReport: Codable, Sendable {
    struct Space: Codable, Sendable, Equatable {
        let allocated_bytes, private_bytes, shared_bytes, unclassified_bytes: UInt64
        let unclassified_files, linked_files: Int
        let linked_private_bytes, extra_private_bytes: UInt64

        var extra: String {
            if unclassified_files > 0 && extra_private_bytes == 0 { return "—" }
            return (unclassified_files > 0 ? "≥ " : "") + LocalToolReport.Storage.size(String(extra_private_bytes))
        }
    }
    struct FileSpace: Codable, Sendable {
        let allocated_bytes: UInt64
        let private_bytes: UInt64?
        let links: Int
    }
    struct Member: Codable, Sendable {
        var space: FileSpace? = nil
        let path: String
        let path_hex: String?

        private var entry: LocalScannedPath { LocalScannedPath(path: path, pathHex: path_hex) }
        var label: String { entry.label }
        func location(in root: URL) -> URL? { entry.location(in: root, regularOnly: true) }
    }
    struct Group: Codable, Sendable {
        let file_bytes, copies, duplicate_logical_bytes: Int
        let files: [Member]
        let space: Space?
    }
    let entries_scanned, bytes_hashed, read_errors, skipped_mounts, skipped_hard_links: Int
    static let pageSize = 16
    let skipped_offline, excluded_size, sampled_out: Int?
    var offset, next_offset: Int?
    var summary_only: Bool?
    let limited: Bool
    let groups_found, duplicate_logical_bytes: Int
    var groups: [Group]
    let space: Space?

    var summary: Self {
        var copy = self
        copy.groups = []
        copy.summary_only = true
        copy.offset = nil
        copy.next_offset = nil
        return copy
    }

    var partial: Bool { limited || read_errors > 0 || (skipped_offline ?? 0) > 0 }
}

@MainActor
final class LocalDuplicateModel: ObservableObject {
    @Published var folder: URL? { didSet { clear() } }
    @Published var byPrivate = false { didSet { clear() } }
    @Published var size: String { didSet { clear() } }
    @Published private(set) var result: LocalDuplicateReport?
    @Published private(set) var message: String?
    @Published private(set) var task: Task<Void, Never>?
    enum CopyKind { case page, summary }
    @Published private(set) var copied: CopyKind?
    private let runner: LocalToolRunner

    init(size: String = "", runner: LocalToolRunner = LocalToolRunner()) {
        self.size = size
        self.runner = runner
    }

    private func clear() {
        task?.cancel()
        message = nil
        result = nil
        copied = nil
    }

    func start(offset: Int = 0) {
        guard let folder, task == nil else { return }
        // 翻頁失敗或取消時仍可使用前一頁。改選資料夾或篩選條件會清除結果。
        message = nil
        copied = nil
        let byPrivate = self.byPrivate
        let filter = size.trimmingCharacters(in: .whitespacesAndNewlines)
        task = Task {
            defer { task = nil }
            do {
                let report = try await runner.duplicates(folder, size: filter, offset: offset, byPrivate: byPrivate)
                if !Task.isCancelled { result = report }
            } catch {
                if !Task.isCancelled { message = error.localizedDescription }
            }
        }
    }

    func copy(to board: NSPasteboard, kind: CopyKind = .page) {
        guard let result, let data = try? JSONEncoder().encode(kind == .summary ? result.summary : result) else { return }
        board.clearContents()
        copied = board.setString(String(decoding: data, as: UTF8.self), forType: .string) ? kind : nil
    }

    func reveal(_ file: LocalDuplicateReport.Member) {
        guard let folder else { return }
        let scoped = folder.startAccessingSecurityScopedResource()
        defer { if scoped { folder.stopAccessingSecurityScopedResource() } }
        guard let url = file.location(in: folder) else {
            message = String(localized: "檔案位置已變更，請重新掃描。")
            return
        }
        message = nil
        NSWorkspace.shared.activateFileViewerSelecting([url])
    }
}

struct LocalDuplicateFiles: View {
    @Environment(\.dismiss) private var dismiss
    @AppStorage("appPalette") private var palette: AppPalette = .bright
    @StateObject private var model: LocalDuplicateModel

    init(size: String = "", model: LocalDuplicateModel? = nil) {
        _model = StateObject(wrappedValue: model ?? LocalDuplicateModel(size: size))
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack {
                Label("重複檔案", systemImage: "doc.on.doc").font(.title2.bold())
                Spacer()
                if model.result != nil {
                    Group {
                        Button { model.copy(to: .general, kind: .summary) } label: {
                            Label("複製摘要", systemImage: model.copied == .summary ? "checkmark" : "text.alignleft")
                        }.help("只複製統計數字，不含檔名與路徑。")
                        Button { model.copy(to: .general) } label: {
                            if model.copied == .page { Label("已複製", systemImage: "checkmark") }
                            else { Label("複製 JSON", systemImage: "doc.on.clipboard") }
                        }
                    }.disabled(model.task != nil)
                }
                Button("完成") { dismiss() }.keyboardShortcut(.cancelAction)
            }
            Group {
                if model.byPrivate {
                    Text("每組保留一份，排除共享、硬連結及未判定區塊。估算可能與實際釋放量不同。只掃描，不刪除。")
                } else {
                    Text("只讀取大小相同的非空檔案，不會刪除檔案。重複容量為邏輯大小，實際可釋放空間可能更少。")
                }
            }
                .font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            HStack {
                Button("選取資料夾", systemImage: "folder") {
                    let panel = NSOpenPanel()
                    panel.canChooseDirectories = true
                    panel.canChooseFiles = false
                    panel.allowsMultipleSelection = false
                    panel.resolvesAliases = false
                    if panel.runModal() == .OK, let url = panel.url { model.folder = url }
                }
                if let folder = model.folder {
                    Text(verbatim: folder.lastPathComponent).lineLimit(1).truncationMode(.middle).help(folder.path)
                        .accessibilityLabel(folder.path)
                }
                Spacer()
                Picker("排序依據", selection: $model.byPrivate) {
                    Text("重複容量").tag(false)
                    Text("額外獨占").tag(true)
                }
                .labelsHidden().pickerStyle(.segmented).fixedSize()
                .accessibilityIdentifier("duplicates-order")
            }.disabled(model.task != nil)
            HStack {
                Text("單檔大小篩選")
                TextField("單檔大小篩選", text: $model.size, prompt: Text(verbatim: ">=10MiB"))
                    .labelsHidden().frame(width: 165).disabled(model.task != nil)
                Text("留空代表不限大小").font(.caption).foregroundStyle(.secondary)
                Spacer()
                if let task = model.task {
                    ProgressView().controlSize(.small)
                    Button("停止掃描") { task.cancel() }
                } else {
                    Button("開始掃描", systemImage: "magnifyingglass") { model.start() }
                        .buttonStyle(.borderedProminent).disabled(model.folder == nil)
                        .keyboardShortcut(.defaultAction)
                }
            }
            Divider()
            if let message = model.message {
                Label(message, systemImage: "exclamationmark.triangle").foregroundStyle(.red)
                    .lineLimit(3).textSelection(.enabled)
            }
            if let result = model.result {
                results(result)
            } else {
                VStack(spacing: 10) {
                    Image(systemName: "doc.text.magnifyingglass").font(.system(size: 36))
                    if model.task != nil { Text("正在比對檔案內容…") }
                    else { Text("選取資料夾後，按「開始掃描」。") }
                }.foregroundStyle(.secondary).frame(maxWidth: .infinity, maxHeight: .infinity)
            }
        }
        .padding(22).frame(width: 680, height: model.byPrivate ? 606 : 540)
        .background(palette.surface).preferredColorScheme(palette.scheme)
        .onDisappear { model.task?.cancel() }
    }

    private func bytes(_ n: Int) -> String { LocalToolReport.Storage.size(String(n)) }

    private func metric(_ title: LocalizedStringKey, _ value: String) -> some View {
        VStack(alignment: .leading, spacing: 3) {
            Text(title).font(.caption).foregroundStyle(.secondary)
            Text(verbatim: value).font(.title3.weight(.semibold)).monospacedDigit()
        }.frame(maxWidth: .infinity, alignment: .leading)
    }

    @ViewBuilder private func results(_ report: LocalDuplicateReport) -> some View {
        HStack {
            metric("重複群組", report.groups_found.formatted())
            metric("重複容量", bytes(report.duplicate_logical_bytes))
            if let space = report.space {
                metric("額外獨占", space.extra)
            }
            metric("掃描項目", report.entries_scanned.formatted())
            metric("已讀取內容", bytes(report.bytes_hashed))
        }
        if let space = report.space {
            HStack(spacing: 14) {
                Text("共享")
                    + Text(verbatim: " " + LocalToolReport.Storage.size(String(space.shared_bytes)))
                Text("多重硬連結") + Text(verbatim: " \(space.linked_files)")
                if space.unclassified_files > 0 {
                    Label("未判定", systemImage: "questionmark.circle")
                    Text(verbatim: space.unclassified_files.formatted())
                }
            }.font(.caption).foregroundStyle(.secondary)
        }
        if report.partial {
            Label("部分項目未能檢查，請縮小範圍或確認存取權限。", systemImage: "exclamationmark.triangle")
                .foregroundStyle(.orange)
        }
        let offset = report.offset ?? 0
        if offset > 0 || report.next_offset != nil {
            HStack(spacing: 10) {
                if !report.groups.isEmpty {
                    Text(verbatim: "\(offset + 1)–\(offset + report.groups.count) / \(report.groups_found)")
                        .monospacedDigit()
                }
                Text("翻頁時會重新掃描資料夾。").font(.caption).foregroundStyle(.secondary)
                Spacer()
                Button("上一頁") { model.start(offset: max(0, offset - LocalDuplicateReport.pageSize)) }
                    .disabled(offset == 0)
                Button("下一頁") {
                    if let next = report.next_offset { model.start(offset: next) }
                }.disabled(report.next_offset == nil)
            }.disabled(model.task != nil)
        }
        if report.groups.isEmpty && offset > 0 {
            Text("這一頁已無資料，請回上一頁或重新掃描。").foregroundStyle(.secondary)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
        } else if report.groups.isEmpty {
            Text("已檢查的檔案中沒有相同內容。").foregroundStyle(.secondary)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
        } else {
            ScrollView {
                LazyVStack(alignment: .leading, spacing: 10) {
                    ForEach(report.groups.indices, id: \.self) { index in
                        group(report.groups[index], index: offset + index)
                    }
                }
            }.id(offset)
        }
        HStack(spacing: 14) {
            if report.groups.contains(where: { $0.copies > $0.files.count }) {
                Text("每組最多顯示 4 個路徑。")
            }
            if report.skipped_hard_links > 0 { Text("略過硬連結") + Text(verbatim: " \(report.skipped_hard_links)") }
            if report.skipped_mounts > 0 { Text("略過掛載點") + Text(verbatim: " \(report.skipped_mounts)") }
            if let n = report.skipped_offline { Text("僅在雲端") + Text(verbatim: " \(n)") }
            if let n = report.excluded_size { Text("大小不符") + Text(verbatim: " \(n)") }
            if report.read_errors > 0 { Text("讀取錯誤") + Text(verbatim: " \(report.read_errors)") }
        }.font(.caption).foregroundStyle(.secondary)
    }

    private func group(_ group: LocalDuplicateReport.Group, index: Int) -> some View {
        VStack(alignment: .leading, spacing: 7) {
            HStack {
                Text(verbatim: "#\(index + 1)").foregroundStyle(.tint)
                Text(verbatim: "\(group.copies) × \(bytes(group.file_bytes))")
                Spacer()
                Text("重複容量").foregroundStyle(.secondary)
                Text(verbatim: bytes(group.duplicate_logical_bytes))
                if let space = group.space {
                    Text("額外獨占").foregroundStyle(.secondary)
                    Text(verbatim: space.extra).foregroundStyle(.tint)
                }
            }.font(.callout.weight(.semibold)).monospacedDigit()
            ForEach(group.files.indices, id: \.self) { i in
                let file = group.files[i]
                HStack {
                    Image(systemName: "doc").foregroundStyle(.secondary).accessibilityHidden(true)
                    Text(verbatim: file.label).lineLimit(1).truncationMode(.middle).textSelection(.enabled)
                        .help(file.label)
                    Spacer()
                    if let space = file.space {
                        HStack(spacing: 10) {
                            if space.links > 1 {
                                Label("多重硬連結", systemImage: "link")
                            }
                            if let value = space.private_bytes, value <= space.allocated_bytes {
                                if value < space.allocated_bytes {
                                    Text("共享") + Text(verbatim: " " + LocalToolReport.Storage.size(String(space.allocated_bytes - value)))
                                }
                                Text("獨占") + Text(verbatim: " " + LocalToolReport.Storage.size(String(value)))
                            } else {
                                Label("未判定", systemImage: "questionmark.circle")
                            }
                        }.font(.caption).foregroundStyle(.secondary).monospacedDigit()
                    }
                    Button("在 Finder 中顯示", systemImage: "magnifyingglass") { model.reveal(file) }
                        .buttonStyle(.borderless).labelStyle(.iconOnly)
                        .disabled(file.path_hex != nil).help("在 Finder 中顯示")
                }
            }
        }.padding(12).background(Color.accentColor.opacity(0.065), in: RoundedRectangle(cornerRadius: 9))
    }
}
#endif
