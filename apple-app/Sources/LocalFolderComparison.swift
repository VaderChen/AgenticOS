#if os(macOS)
import AppKit
import SwiftUI

// 只用掃描結果的相對路徑。再次檢查每一層目錄，拒絕已移動的項目與替換後的連結。
struct LocalScannedPath {
    let path: String
    let pathHex: String?

    var label: String {
        path.unicodeScalars.map { CharacterSet.controlCharacters.contains($0) ? "�" : String($0) }.joined()
    }

    func location(in root: URL, regularOnly: Bool) -> URL? {
        let parts = path.split(separator: "/", omittingEmptySubsequences: false)
        guard pathHex == nil, !parts.isEmpty, !parts.contains(where: { $0.isEmpty || $0 == "." || $0 == ".." }),
              (try? FileManager.default.attributesOfItem(atPath: root.path)[.type]) as? FileAttributeType == .typeDirectory else { return nil }
        var url = root
        for (index, part) in parts.enumerated() {
            url.appendPathComponent(String(part), isDirectory: index + 1 < parts.count)
            guard let attributes = try? FileManager.default.attributesOfItem(atPath: url.path),
                  let type = attributes[.type] as? FileAttributeType else { return nil }
            if index + 1 < parts.count {
                guard type == .typeDirectory else { return nil }
            } else if type != .typeRegular && (regularOnly || type != .typeDirectory) {
                return nil
            }
        }
        return url
    }
}

struct LocalFolderReport: Codable, Sendable {
    enum Kind: String, Codable, CaseIterable, Sendable {
        case left = "left_only", right = "right_only", content, type, link = "link_target", unchecked

        var title: LocalizedStringKey {
            switch self {
            case .left: "僅左側"
            case .right: "僅右側"
            case .content: "內容不同"
            case .type: "類型不同"
            case .link: "連結不同"
            case .unchecked: "未檢查"
            }
        }
        var icon: String {
            switch self {
            case .left: "arrow.left.circle"
            case .right: "arrow.right.circle"
            case .content: "doc.text"
            case .type: "square.on.circle"
            case .link: "link"
            case .unchecked: "questionmark.circle"
            }
        }
        var color: Color {
            switch self {
            case .left: .blue
            case .right: .teal
            case .content: .orange
            case .type: .purple
            case .link: .indigo
            case .unchecked: .secondary
            }
        }
    }

    struct Row: Codable, Sendable {
        let path: String
        let path_hex: String?
        let kind: Kind
        var entry: LocalScannedPath { LocalScannedPath(path: path, pathHex: path_hex) }
    }

    let scanned, differences, unchecked: Int
    let limited: Bool
    let equal: Bool?
    let counts: [String: Int]
    let matched: Int
    var offset: Int
    var next_offset: Int?
    var rows_truncated: Bool
    var rows: [Row]

    var summary: Self {
        var copy = self
        copy.offset = 0
        copy.next_offset = nil
        copy.rows = []
        copy.rows_truncated = matched > 0
        return copy
    }
}

@MainActor
final class LocalFolderModel: ObservableObject {
    typealias Kind = LocalFolderReport.Kind
    enum CopyKind { case summary, json }
    @Published var left: URL? { didSet { reset() } }
    @Published var right: URL? { didSet { reset() } }
    @Published private(set) var result: LocalFolderReport?
    @Published private(set) var message: String?
    @Published private(set) var task: Task<Void, Never>?
    @Published private(set) var copied: CopyKind?
    @Published private(set) var filter: Kind?
    @Published private(set) var page = 0
    @Published private(set) var matches: [Int] = []
    private var previous: [Int] = []
    private let runner: LocalToolRunner
    let pageSize = 8

    init(runner: LocalToolRunner = LocalToolRunner()) { self.runner = runner }

    private func reset() {
        task?.cancel()
        result = nil
        message = nil
        previous = []
        copied = nil
        select(nil)
    }

    func swap() { (left, right) = (right, left) }

    func start(offset: Int = 0) {
        guard let left, let right, task == nil else { return }
        message = nil
        copied = nil
        task = Task {
            defer { task = nil }
            do {
                let report = try await runner.compareFolders(left, right, offset: offset)
                try Task.checkCancellation()
                if offset == 0 { previous = [] }
                else if offset == previous.last { previous.removeLast() }
                else if let old = result { previous.append(old.offset) }
                result = report
                select(nil)
            } catch {
                if !Task.isCancelled { message = error.localizedDescription }
            }
        }
    }

    // 換頁與類別篩選只存索引，不再開檔。只有超過單次傳輸上限才需要再掃描。
    func select(_ kind: Kind?) {
        filter = kind
        page = 0
        if let rows = result?.rows {
            matches = rows.indices.filter { kind == nil || rows[$0].kind == kind }
        } else { matches = [] }
    }

    var visible: ArraySlice<Int> { matches.dropFirst(page * pageSize).prefix(pageSize) }
    var canGoBack: Bool { page > 0 || !previous.isEmpty }
    var canGoForward: Bool { (page + 1) * pageSize < matches.count || result?.next_offset != nil }

    func turn(forward: Bool) {
        guard task == nil else { return }
        if forward {
            if (page + 1) * pageSize < matches.count { page += 1 }
            else if let next = result?.next_offset { start(offset: next) }
        } else {
            if page > 0 { page -= 1 }
            else if let previous = previous.last { start(offset: previous) }
        }
    }

    func copy(to board: NSPasteboard, kind: CopyKind) {
        guard let result, let data = try? JSONEncoder().encode(kind == .summary ? result.summary : result) else { return }
        board.clearContents()
        copied = board.setString(String(decoding: data, as: UTF8.self), forType: .string) ? kind : nil
    }

    func reveal(_ row: LocalFolderReport.Row, leftSide: Bool) {
        guard let root = leftSide ? left : right else { return }
        let scoped = root.startAccessingSecurityScopedResource()
        defer { if scoped { root.stopAccessingSecurityScopedResource() } }
        guard let target = row.entry.location(in: root, regularOnly: false) else {
            message = String(localized: "無法定位此項目，請重新比對或檢查連結。")
            return
        }
        message = nil
        NSWorkspace.shared.activateFileViewerSelecting([target])
    }
}

struct LocalFolderComparison: View {
    @Environment(\.dismiss) private var dismiss
    @AppStorage("appPalette") private var palette: AppPalette = .bright
    @StateObject private var model: LocalFolderModel

    init(model: LocalFolderModel? = nil) {
        _model = StateObject(wrappedValue: model ?? LocalFolderModel())
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack {
                Label("比較資料夾", systemImage: "folder.badge.questionmark").font(.title2.bold())
                Spacer()
                if model.result != nil {
                    Button { model.copy(to: .general, kind: .summary) } label: {
                        if model.copied == .summary { Label("已複製", systemImage: "checkmark") }
                        else { Label("複製摘要", systemImage: "list.bullet") }
                    }.help("僅複製統計，不含路徑。")
                    Button { model.copy(to: .general, kind: .json) } label: {
                        if model.copied == .json { Label("已複製", systemImage: "checkmark") }
                        else { Label("複製 JSON", systemImage: "doc.on.clipboard") }
                    }.help("複製這批結果的所有類別及相對路徑。")
                }
                Button("完成") { dismiss() }.keyboardShortcut(.cancelAction)
            }
            HStack(spacing: 12) {
                folder(true)
                Button { model.swap() } label: {
                    Image(systemName: "arrow.left.arrow.right")
                }.help("交換左右資料夾").accessibilityLabel("交換左右資料夾")
                folder(false)
            }.disabled(model.task != nil)
            HStack {
                Text("依相對路徑逐位元組比對，包含隱藏項目。不跟隨連結，不會修改檔案。")
                    .font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                Spacer(minLength: 16)
                if let task = model.task {
                    ProgressView().controlSize(.small)
                    Button("停止掃描") { task.cancel() }
                } else {
                    Button("開始比對", systemImage: "arrow.triangle.2.circlepath") { model.start() }
                        .buttonStyle(.borderedProminent)
                        .disabled(model.left == nil || model.right == nil)
                        .keyboardShortcut(.defaultAction)
                }
            }
            Divider()
            if let message = model.message {
                Label(message, systemImage: "exclamationmark.triangle").foregroundStyle(.red)
                    .lineLimit(2).textSelection(.enabled)
            }
            if let result = model.result {
                results(result).disabled(model.task != nil)
            } else {
                VStack(spacing: 12) {
                    Image(systemName: "folder").font(.system(size: 38))
                    if model.task != nil { Text("正在比對檔案內容…") }
                    else { Text("選取兩個資料夾後，按「開始比對」。") }
                }.foregroundStyle(.secondary).frame(maxWidth: .infinity, maxHeight: .infinity)
            }
        }
        .padding(22).frame(width: 740, height: 620)
        .background(palette.surface).preferredColorScheme(palette.scheme)
        .onDisappear { model.task?.cancel() }
    }

    private func folder(_ left: Bool) -> some View {
        let url = left ? model.left : model.right
        return Button {
            let panel = NSOpenPanel()
            panel.canChooseDirectories = true
            panel.canChooseFiles = false
            panel.allowsMultipleSelection = false
            panel.resolvesAliases = false
            panel.directoryURL = url
            if panel.runModal() == .OK, let selected = panel.url {
                if left { model.left = selected } else { model.right = selected }
            }
        } label: {
            HStack(spacing: 10) {
                Image(systemName: "folder.fill").font(.title).foregroundStyle(left ? Color.blue : Color.teal)
                VStack(alignment: .leading, spacing: 3) {
                    if left { Text("左側資料夾").font(.caption).foregroundStyle(.secondary) }
                    else { Text("右側資料夾").font(.caption).foregroundStyle(.secondary) }
                    if let url {
                        Text(verbatim: url.lastPathComponent).font(.headline)
                            .lineLimit(1).truncationMode(.middle).help(url.path)
                        if model.left?.lastPathComponent == model.right?.lastPathComponent {
                            Text(verbatim: url.deletingLastPathComponent().path)
                                .font(.caption).foregroundStyle(.secondary).lineLimit(1).truncationMode(.middle)
                        }
                    } else { Text("選取資料夾").foregroundStyle(.tint) }
                }
                Spacer()
                Image(systemName: "chevron.down").foregroundStyle(.secondary)
            }
            .padding(12).background(.quaternary.opacity(0.6), in: RoundedRectangle(cornerRadius: 10))
            .contentShape(Rectangle())
        }.buttonStyle(.plain)
    }

    @ViewBuilder
    private func results(_ result: LocalFolderReport) -> some View {
        HStack {
            if result.equal == true {
                Label("內容相同", systemImage: "checkmark.circle.fill").foregroundStyle(.green)
            } else if result.limited || result.unchecked > 0 {
                Label("部分項目未檢查", systemImage: "exclamationmark.triangle.fill").foregroundStyle(.orange)
            } else { Label("發現差異", systemImage: "doc.on.doc") }
            Spacer()
            Text("掃描項目").foregroundStyle(.secondary)
            Text(result.scanned, format: .number)
            Divider().frame(height: 14)
            Text("差異").foregroundStyle(.secondary)
            Text(result.differences, format: .number).fontWeight(.semibold)
            if result.limited { Text("已達掃描上限").foregroundStyle(.orange) }
        }.monospacedDigit()
        if result.rows_truncated {
            Text("分批顯示，篩選僅套用至本批。跨批會重新掃描。").font(.caption).foregroundStyle(.secondary)
        }
        if result.matched > 0 {
            HStack(spacing: 6) {
                chip(nil, count: result.matched)
                ForEach(LocalFolderReport.Kind.allCases, id: \.self) { kind in
                    if let count = result.counts[kind.rawValue], count > 0 { chip(kind, count: count) }
                }
            }.controlSize(.small)
            ScrollView {
                VStack(spacing: 0) {
                    ForEach(model.visible, id: \.self) { index in
                        let row = result.rows[index]
                        HStack(spacing: 10) {
                            Image(systemName: row.kind.icon).foregroundStyle(row.kind.color).frame(width: 18)
                            Text(row.kind.title).foregroundStyle(.secondary).frame(width: 106, alignment: .leading)
                            Text(verbatim: row.entry.label).lineLimit(1).truncationMode(.middle)
                                .textSelection(.enabled).help(row.entry.label)
                            Spacer()
                            if row.path_hex == nil && row.kind != .link && row.kind != .unchecked {
                                if row.kind != .right { reveal(row, true) }
                                if row.kind != .left { reveal(row, false) }
                                else { reveal(row, false).hidden() }
                            }
                        }.frame(height: 34).padding(.horizontal, 8)
                        Divider()
                    }
                }
            }
            HStack {
                Text("符合項目").foregroundStyle(.secondary)
                Text(model.matches.count, format: .number).monospacedDigit()
                Spacer()
                Button("上一頁") { model.turn(forward: false) }.disabled(!model.canGoBack)
                Text(verbatim: "\(model.page + 1) / \(max(1,(model.matches.count + model.pageSize - 1) / model.pageSize))")
                    .monospacedDigit().frame(minWidth: 54)
                Button("下一頁") { model.turn(forward: true) }.disabled(!model.canGoForward)
            }
        } else {
            Image(systemName: result.equal == true ? "checkmark.circle" : "questionmark.circle")
                .font(.system(size: 40)).foregroundStyle(.secondary)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
        }
    }

    private func chip(_ kind: LocalFolderReport.Kind?, count: Int) -> some View {
        let selected = model.filter == kind
        return Button { model.select(kind) } label: {
            HStack(spacing: 4) {
                if let kind { Text(kind.title) } else { Text("全部") }
                Text(count, format: .number).monospacedDigit()
            }
            .font(.callout.weight(selected ? .semibold : .regular))
            .lineLimit(1).minimumScaleFactor(0.8)
            .foregroundStyle(selected ? Color.accentColor : Color.primary)
            .padding(.horizontal, 8).padding(.vertical, 5)
            .background(selected ? Color.accentColor.opacity(0.14) : Color.secondary.opacity(0.09),
                        in: RoundedRectangle(cornerRadius: 6))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(selected ? .isSelected : [])
    }

    private func reveal(_ row: LocalFolderReport.Row, _ left: Bool) -> some View {
        Button { model.reveal(row, leftSide: left) } label: {
            if left { Label("左側", systemImage: "magnifyingglass") }
            else { Label("右側", systemImage: "magnifyingglass") }
        }.controlSize(.small)
    }
}
#endif
