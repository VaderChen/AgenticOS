#if os(macOS)
import AppKit
import SwiftUI

// 只接受明確選取的資料夾。清單、基準資料和 MCP 參數中的路徑都不會帶入。
struct LocalDuplicateReport: Codable, Sendable {
    struct Member: Codable, Sendable {
        let path: String
        let path_hex: String?

        var label: String {
            path.unicodeScalars.map { CharacterSet.controlCharacters.contains($0) ? "�" : String($0) }.joined()
        }

        func location(in root: URL) -> URL? {
            let parts = path.split(separator: "/", omittingEmptySubsequences: false)
            guard path_hex == nil, !parts.isEmpty, !parts.contains(where: { $0.isEmpty || $0 == "." || $0 == ".." }) else { return nil }
            // 檔案可能已在結果顯示後被移動。拒絕已變成連結或不存在的路徑。
            var url = root
            for (index, part) in parts.enumerated() {
                url.appendPathComponent(String(part))
                let expected: FileAttributeType = index + 1 == parts.count ? .typeRegular : .typeDirectory
                guard let attributes = try? FileManager.default.attributesOfItem(atPath: url.path),
                      attributes[.type] as? FileAttributeType == expected else { return nil }
            }
            return url
        }
    }
    struct Group: Codable, Sendable {
        let file_bytes, copies, duplicate_logical_bytes: Int
        let files: [Member]
    }
    let entries_scanned, bytes_hashed, read_errors, skipped_mounts, skipped_hard_links: Int
    let skipped_offline, excluded_size: Int?
    let limited: Bool
    let groups_found, duplicate_logical_bytes: Int
    let groups: [Group]

    var partial: Bool { limited || read_errors > 0 || (skipped_offline ?? 0) > 0 }
}

@MainActor
final class LocalDuplicateModel: ObservableObject {
    @Published var folder: URL? { didSet { clear() } }
    @Published var size: String { didSet { clear() } }
    @Published private(set) var result: LocalDuplicateReport?
    @Published private(set) var message: String?
    @Published private(set) var task: Task<Void, Never>?
    @Published private(set) var copied = false
    private let runner: LocalToolRunner

    init(size: String = "", runner: LocalToolRunner = LocalToolRunner()) {
        self.size = size
        self.runner = runner
    }

    private func clear() {
        task?.cancel()
        message = nil
        result = nil
        copied = false
    }

    func start() {
        guard let folder, task == nil else { return }
        clear()
        let filter = size.trimmingCharacters(in: .whitespacesAndNewlines)
        task = Task {
            defer { task = nil }
            do {
                let report = try await runner.duplicates(folder, size: filter)
                if !Task.isCancelled { result = report }
            } catch {
                if !Task.isCancelled { message = error.localizedDescription }
            }
        }
    }

    func copy(to board: NSPasteboard) {
        guard let result, let data = try? JSONEncoder().encode(result) else { return }
        board.clearContents()
        copied = board.setString(String(decoding: data, as: UTF8.self), forType: .string)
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
                    Button { model.copy(to: .general) } label: {
                        if model.copied { Label("已複製", systemImage: "checkmark") }
                        else { Label("複製 JSON", systemImage: "doc.on.clipboard") }
                    }
                }
                Button("完成") { dismiss() }.keyboardShortcut(.cancelAction)
            }
            Text("只讀取大小相同的非空檔案，不會刪除檔案。重複容量為邏輯大小，實際可釋放空間可能更少。")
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
        .padding(22).frame(width: 680, height: 540)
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
            metric("掃描項目", report.entries_scanned.formatted())
            metric("已讀取內容", bytes(report.bytes_hashed))
        }
        if report.partial {
            Label("部分項目未能檢查，請縮小範圍或確認存取權限。", systemImage: "exclamationmark.triangle")
                .foregroundStyle(.orange)
        }
        if report.groups.isEmpty {
            Text("已檢查的檔案中沒有相同內容。").foregroundStyle(.secondary)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
        } else {
            ScrollView {
                LazyVStack(alignment: .leading, spacing: 10) {
                    ForEach(report.groups.indices, id: \.self) { index in
                        group(report.groups[index], index: index)
                    }
                }
            }
        }
        HStack(spacing: 14) {
            if report.groups.count < report.groups_found || report.groups.contains(where: { $0.copies > $0.files.count }) {
                Text("最多顯示 16 組，每組 4 個路徑。")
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
            }.font(.callout.weight(.semibold)).monospacedDigit()
            ForEach(group.files.indices, id: \.self) { i in
                let file = group.files[i]
                HStack {
                    Image(systemName: "doc").foregroundStyle(.secondary).accessibilityHidden(true)
                    Text(verbatim: file.label).lineLimit(1).truncationMode(.middle).textSelection(.enabled)
                        .help(file.label)
                    Spacer()
                    Button("在 Finder 中顯示", systemImage: "magnifyingglass") { model.reveal(file) }
                        .buttonStyle(.borderless).labelStyle(.iconOnly)
                        .disabled(file.path_hex != nil).help("在 Finder 中顯示")
                }
            }
        }.padding(12).background(Color.accentColor.opacity(0.065), in: RoundedRectangle(cornerRadius: 9))
    }
}
#endif
