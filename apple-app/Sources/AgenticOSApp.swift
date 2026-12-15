import SwiftUI
#if os(macOS)
import AppKit
import Darwin

@MainActor
enum AgenticOSInstance {
    // 程序結束時由核心自動釋放。保留鎖檔可讓同時啟動的程序使用同一個 inode。
    private static var lock: Int32 = -1

    static func claim(in directory: URL) throws -> Bool {
        if lock >= 0 { return true }
        let identifier = Bundle.main.bundleIdentifier ?? "dev.agenticos.apple"
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let file = directory.appending(path: ".instance-\(identifier).lock")
        let fd = Darwin.open(file.path, O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0o600)
        guard fd >= 0 else { throw error(errno) }
        defer { if lock != fd { close(fd) } }
        var info = stat()
        guard fstat(fd, &info) == 0 else { throw error(errno) }
        guard info.st_mode & S_IFMT == S_IFREG, info.st_uid == geteuid() else { throw error(EINVAL) }

        if flock(fd, LOCK_EX | LOCK_NB) != 0 {
            let code = errno
            guard code == EWOULDBLOCK else { throw error(code) }
            var owner: pid_t = 0
            let primary = pread(fd, &owner, MemoryLayout<pid_t>.size, 0) == MemoryLayout<pid_t>.size
                ? NSRunningApplication(processIdentifier: owner) : nil
            let existing = primary?.bundleIdentifier == identifier && owner != getpid() ? primary
                : NSRunningApplication.runningApplications(withBundleIdentifier: identifier)
                    .first { $0.processIdentifier != getpid() && !$0.isTerminated }
            _ = existing?.activate(options: .activateAllWindows)
            return false
        }

        var pid = getpid()
        var written: Int
        repeat { written = pwrite(fd, &pid, MemoryLayout<pid_t>.size, 0) } while written < 0 && errno == EINTR
        guard written == MemoryLayout<pid_t>.size else {
            throw error(written < 0 ? errno : EIO)
        }
        lock = fd
        return true
    }

    static func reopenAfterQuit() throws {
        // 舊原型的桌面由 C 全域狀態維持。等原程序離開後才交由 Launch Services 開啟選單。
        let helper = Process()
        helper.executableURL = URL(filePath: "/bin/sh")
        helper.arguments = ["-c", "while kill -0 \"$1\" 2>/dev/null; do /bin/sleep 0.1; done; exec /usr/bin/open -a \"$2\"",
                            "agenticos-reopen", String(getpid()), Bundle.main.bundleURL.path]
        helper.standardInput = FileHandle.nullDevice
        helper.standardOutput = FileHandle.nullDevice
        helper.standardError = FileHandle.nullDevice
        try helper.run()
        NSApp.terminate(nil)
    }

    private static func error(_ code: Int32) -> NSError {
        NSError(domain: NSPOSIXErrorDomain, code: Int(code))
    }
}
#endif

@main @MainActor
struct AgenticOSApp: App {
    @State private var conversation: Conversation
    private let preferences: UserDefaults

    #if DEBUG && os(macOS)
    private let smoke = SmokeRun()
    private let nativeSmoke = NativeDesktopSmoke()
    #endif
    #if os(macOS) || (os(iOS) && !targetEnvironment(simulator))
    @State private var workspace: DesktopWorkspaceState
    #endif

    init() {
        #if DEBUG && os(iOS) && !targetEnvironment(simulator)
        if ProcessInfo.processInfo.environment["AGENTICOS_VIDEO_SMOKE"] == "1" {
            DispatchQueue.global(qos: .userInitiated).async {
                guard let path = Bundle.main.privateFrameworksURL?.appendingPathComponent("GuestAudio.framework/GuestAudio"),
                      let handle = dlopen(path.path, RTLD_NOW | RTLD_LOCAL),
                      let symbol = dlsym(handle, "aos_video_smoke") else { return }
                let test = unsafeBitCast(symbol, to: (@convention(c) (Int32) -> Int32).self)
                let frames = ["HEVC": test(1), "H264": test(0)]
                let url = URL.cachesDirectory.appendingPathComponent("guest-video-smoke.json")
                try? JSONEncoder().encode(frames).write(to: url, options: .atomic)
            }
        }
        #endif
        var directory = URL.applicationSupportDirectory.appending(path: "AgenticOS", directoryHint: .isDirectory)
        #if os(macOS)
        let args = Array(CommandLine.arguments.dropFirst())
        if args == ["--display-mcp"] || args == ["--display-mcp", "--allow-write"] {
            AppleDisplayTools(defaults: .standard).serve(writable: args.count == 2)
            exit(EXIT_SUCCESS)
        }
        do {
            guard try AgenticOSInstance.claim(in: directory) else { exit(EXIT_SUCCESS) }
        } catch {
            NSAlert(error: error).runModal()
            exit(EXIT_FAILURE)
        }
        #endif
        var preferences = UserDefaults.standard
        #if DEBUG && os(macOS)
        if let smoke { directory = smoke.directory }
        if let token = ProcessInfo.processInfo.environment["AGENTICOS_UI_TEST_SESSION"],
           let id = UUID(uuidString: token),
           let testPreferences = UserDefaults(suiteName: "dev.agenticos.apple.uitest.\(id.uuidString)") {
            preferences = testPreferences
            directory = directory.appending(path: "UITests/\(id.uuidString)", directoryHint: .isDirectory)
        }
        #endif
        self.preferences = preferences
        _conversation = State(initialValue: Conversation(directory: directory))
        #if os(macOS) || (os(iOS) && !targetEnvironment(simulator))
        var environments = directory.appending(path: "Environments", directoryHint: .isDirectory)
        #if DEBUG && os(macOS)
        if let nativeSmoke { environments = nativeSmoke.root.appending(path: "Environments", directoryHint: .isDirectory) }
        #endif
        _workspace = State(initialValue: DesktopWorkspaceState(directory: environments))
        #endif
    }

    var body: some Scene {
        #if os(macOS)
        Window("AgenticOS", id: "agenticos-desktop") {
            Group {
                #if DEBUG
                if smoke != nil || ProcessInfo.processInfo.environment["AGENTICOS_UI_TEST_SESSION"] != nil {
                    ConversationView(conversation: conversation).defaultAppStorage(preferences)
                        .task { await smoke?.run(conversation) }
                } else {
                    DesktopWorkspace(state: workspace, smoke: nativeSmoke).defaultAppStorage(preferences)
                }
                #else
                DesktopWorkspace(state: workspace).defaultAppStorage(preferences)
                #endif
            }
            .onAppear {
                if let file = Bundle.main.url(forResource: "AppIcon", withExtension: "icns"),
                   let icon = NSImage(contentsOf: file) {
                    NSApp.applicationIconImage = icon
                }
            }
        }
        .defaultSize(width: 1024, height: 805)
        #else
        WindowGroup("AgenticOS") {
            #if os(iOS) && !targetEnvironment(simulator)
            if DesktopInstallation.linuxResources() != nil {
                DesktopWorkspace(state: workspace).defaultAppStorage(preferences)
            } else {
                ConversationView(conversation: conversation).defaultAppStorage(preferences)
            }
            #else
            ConversationView(conversation: conversation).defaultAppStorage(preferences)
            #endif
        }
        #endif
    }
}

struct ConversationView: View {
    @Bindable var conversation: Conversation

    @AppStorage("responsesBaseURL") private var providerURL = "https://api.openai.com/v1"
    @AppStorage("responsesModel") private var providerModel = ""
    @State private var apiKey = ""
    @State private var draft = ""
    @State private var settingsPresented = false
    @FocusState private var composerFocused: Bool
    @Environment(\.colorScheme) private var colorScheme

    private let accent = Color(red: 0.0, green: 0.52, blue: 0.47)

    private var connection: ProviderSettings {
        ProviderSettings(baseURL: providerURL, model: providerModel, apiKey: apiKey)
    }

    private var configured: Bool { (try? connection.endpoint()) != nil }

    var body: some View {
        VStack(spacing: 0) {
            header
            Divider()
            transcript
            Divider()
            composer
        }
        .tint(accent)
        .sheet(isPresented: $settingsPresented) {
            ProviderSettingsView(connection: connection) { settings in
                providerURL = settings.baseURL
                providerModel = settings.model
                apiKey = settings.apiKey
                settingsPresented = false
                composerFocused = true
            }
            .tint(accent)
        }
    }

    private var header: some View {
        HStack(spacing: 12) {
            Image(systemName: "terminal.fill")
                .font(.title3.weight(.semibold))
                .foregroundStyle(accent)
                .frame(width: 41, height: 41)
                .background(accent.opacity(0.10), in: RoundedRectangle(cornerRadius: 12))
                .accessibilityHidden(true)
            VStack(alignment: .leading, spacing: 3) {
                Text("AgenticOS").font(.title3.bold())
                Text(configured ? providerModel : "尚未設定模型")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
                    .accessibilityIdentifier("active-model")
            }
            Spacer(minLength: 8)
            Button { settingsPresented = true } label: {
                Label("模型設定", systemImage: "slider.horizontal.3")
                    .frame(minHeight: 34)
            }
            .buttonStyle(.bordered)
            .accessibilityIdentifier("provider-settings")
            .disabled(conversation.sending)
        }
        .padding(.horizontal, 22)
        .padding(.vertical, 14)
    }

    private var transcript: some View {
        ScrollViewReader { proxy in
            ScrollView {
                LazyVStack(alignment: .leading, spacing: 18) {
                    if conversation.entries.isEmpty && conversation.pendingPrompt == nil { emptyConversation }
                    ForEach(conversation.entries) { message($0) }
                    if let pending = conversation.pendingPrompt {
                        message(TranscriptEntry(kind: .user, text: pending))
                        if !conversation.pendingReply.isEmpty {
                            message(TranscriptEntry(kind: .assistant, text: conversation.pendingReply))
                        }
                        HStack(spacing: 9) {
                            ProgressView().controlSize(.small)
                            Text("正在取得回覆").font(.subheadline).foregroundStyle(.secondary)
                        }
                        .accessibilityIdentifier("reply-pending")
                    }
                    Color.clear.frame(height: 1).id("end")
                }
                .frame(maxWidth: 740)
                .padding(.horizontal, 22)
                .padding(.vertical, 20)
                .frame(maxWidth: .infinity)
            }
            .scrollDismissesKeyboard(.interactively)
            .onAppear { proxy.scrollTo("end", anchor: .bottom) }
            .onChange(of: conversation.entries.last?.id) { _, _ in
                proxy.scrollTo("end", anchor: .bottom)
            }
            .onChange(of: conversation.pendingPrompt) { _, _ in
                proxy.scrollTo("end", anchor: .bottom)
            }
            .onChange(of: conversation.pendingReply) { _, _ in
                proxy.scrollTo("end", anchor: .bottom)
            }
        }
    }

    private var emptyConversation: some View {
        ContentUnavailableView {
            Label("開始對話", systemImage: "bubble.left.and.text.bubble.right")
        } description: {
            Text(configured ? "可詢問 Linux 客體的系統名稱和 CPU 架構。" : "請先設定模型服務，再開始對話。")
        } actions: {
            if configured {
                Button("試著查詢 Linux 客體") {
                    if draft.isEmpty { draft = "請呼叫 linux_uname 工具，告訴我 AgenticOS 的 Linux 客體系統和 CPU 架構。" }
                    composerFocused = true
                }
                .buttonStyle(.bordered)
                .accessibilityIdentifier("try-linux-tool")
            } else {
                Button("設定模型") { settingsPresented = true }
                    .buttonStyle(.borderedProminent)
                    .accessibilityIdentifier("configure-model")
            }
        }
        .frame(maxWidth: .infinity, minHeight: 260)
    }

    @ViewBuilder private func message(_ entry: TranscriptEntry) -> some View {
        switch entry.kind {
        case .user:
            Text(entry.text)
                .textSelection(.enabled)
                .padding(12)
                .background(accent.opacity(colorScheme == .dark ? 0.23 : 0.10), in: RoundedRectangle(cornerRadius: 14))
                .frame(maxWidth: .infinity, alignment: .trailing)
                .accessibilityIdentifier("user-message")
        case .assistant:
            VStack(alignment: .leading, spacing: 7) {
                Text("AgenticOS").font(.caption.weight(.semibold)).foregroundStyle(accent)
                Text(entry.text).textSelection(.enabled).accessibilityIdentifier("assistant-message")
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        case .tool:
            VStack(alignment: .leading, spacing: 6) {
                Label(entry.tool ?? "Linux 工具", systemImage: "terminal")
                    .font(.caption.weight(.semibold))
                    .foregroundStyle(.secondary)
                Text(entry.text).font(.subheadline.monospaced()).textSelection(.enabled)
                    .accessibilityIdentifier("linux-tool-result")
            }
            .padding(.horizontal, 12).padding(.vertical, 9)
            .background(.quaternary.opacity(0.40), in: RoundedRectangle(cornerRadius: 10))
        }
    }

    private var composer: some View {
        VStack(alignment: .leading, spacing: 8) {
            if let error = conversation.error {
                Label(error, systemImage: "exclamationmark.circle")
                    .font(.footnote)
                    .foregroundStyle(.red)
                    .accessibilityIdentifier("conversation-error")
            }
            HStack(alignment: .bottom, spacing: 10) {
                TextField("傳訊息給 AgenticOS", text: $draft, axis: .vertical)
                    .textFieldStyle(.plain)
                    .lineLimit(1...5)
                    .padding(11)
                    .background(.quaternary.opacity(0.45), in: RoundedRectangle(cornerRadius: 11))
                    .focused($composerFocused)
                    .accessibilityIdentifier("composer")
                    .disabled(conversation.sending || !conversation.storageAvailable)
                Button(action: send) {
                    Label("送出", systemImage: "arrow.up")
                        .labelStyle(.iconOnly)
                        .frame(minWidth: 31, minHeight: 31)
                }
                .buttonStyle(.borderedProminent)
                .keyboardShortcut(.return, modifiers: .command)
                .accessibilityIdentifier("send")
                .disabled(conversation.sending || !conversation.storageAvailable ||
                          draft.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
            }
        }
        .frame(maxWidth: 740)
        .padding(.horizontal, 22).padding(.vertical, 13)
        .frame(maxWidth: .infinity)
    }

    private func send() {
        let settings = connection
        guard configured else {
            settingsPresented = true
            return
        }
        composerFocused = false
        let prompt = draft
        Task {
            if await conversation.send(prompt, settings: settings) { draft = "" }
        }
    }
}

struct ProviderSettingsView: View {
    @Environment(\.dismiss) private var dismiss
    @State private var baseURL: String
    @State private var model: String
    @State private var apiKey: String
    @State private var validationMessage: String?
    let onSave: (ProviderSettings) -> Void
    let local: LocalModelSettings?

    init(connection: ProviderSettings, local: LocalModelSettings? = nil,
         onSave: @escaping (ProviderSettings) -> Void) {
        _baseURL = State(initialValue: connection.baseURL)
        _model = State(initialValue: connection.model)
        _apiKey = State(initialValue: connection.apiKey)
        self.onSave = onSave
        self.local = local
    }

    var body: some View {
        NavigationStack {
            Form {
                if let local { local }
                Section("Responses API") {
                    TextField("API 基底網址", text: $baseURL)
                        #if os(iOS)
                        .textInputAutocapitalization(.never)
                        .keyboardType(.URL)
                        #endif
                        .autocorrectionDisabled()
                        .accessibilityIdentifier("provider-url")
                    TextField("模型名稱", text: $model)
                        #if os(iOS)
                        .textInputAutocapitalization(.never)
                        #endif
                        .autocorrectionDisabled()
                        .accessibilityIdentifier("provider-model")
                    SecureField("API 金鑰", text: $apiKey)
                    Text("金鑰只保留在這次 App 執行期間。").font(.footnote).foregroundStyle(.secondary)
                    if let validationMessage {
                        Label(validationMessage, systemImage: "exclamationmark.circle")
                            .font(.footnote)
                            .foregroundStyle(.red)
                            .accessibilityIdentifier("provider-error")
                    }
                }
            }
            .formStyle(.grouped)
            .navigationTitle("模型設定")
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button("取消") { dismiss() } }
                ToolbarItem(placement: .confirmationAction) {
                    Button("儲存", action: save).accessibilityIdentifier("save-provider")
                }
            }
        }
        #if os(macOS)
        .frame(minWidth: 500, minHeight: 345)
        #endif
    }

    private func save() {
        let settings = ProviderSettings(baseURL: baseURL.trimmingCharacters(in: .whitespacesAndNewlines),
                                        model: model.trimmingCharacters(in: .whitespacesAndNewlines), apiKey: apiKey)
        do {
            _ = try settings.endpoint()
            onSave(settings)
        } catch {
            validationMessage = error.localizedDescription
        }
    }
}


struct LocalModelSettings: View {
    @Bindable var models: LocalModels
    @Binding var selected: String
    let selectedModel: () -> Void
    @State private var deleting: LocalModel?

    var body: some View {
        Section("本地 AI") {
            if models.catalog.isEmpty {
                Text("這部裝置沒有可安裝的本地 AI 模型。").foregroundStyle(.secondary)
            }
            ForEach(models.catalog) { model in
                HStack {
                    VStack(alignment: .leading) {
                        Text(model.alias)
                        Text(ByteCountFormatter.string(fromByteCount: model.downloadBytes, countStyle: .file))
                            .font(.caption).foregroundStyle(.secondary)
                    }
                    Spacer()
                    if models.installed.contains(model.id) {
                        Button(selected == model.id ? "使用中" : "使用") {
                            selected = model.id
                            selectedModel()
                        }
                        .disabled(selected == model.id || models.downloading != nil)
                        .accessibilityIdentifier("use-local-model-\(model.id)")
                        Button("移除", role: .destructive) { deleting = model }
                            .disabled(models.downloading != nil)
                    } else if models.downloading == model.id {
                        Button("取消", role: .cancel, action: models.cancelDownload)
                    } else {
                        Button("下載") {
                            models.download(model) { selected = model.id }
                        }
                        .disabled(models.downloading != nil)
                        .accessibilityIdentifier("download-local-model-\(model.id)")
                    }
                }
                .buttonStyle(.borderless)
                if models.downloading == model.id {
                    if models.preparing {
                        ProgressView("正在準備 Neural Engine，首次約需半分鐘")
                    } else if models.checking {
                        ProgressView("驗證模型")
                    } else if let progress = models.progress {
                        ProgressView(progress).accessibilityLabel("下載本地 AI 模型")
                    } else {
                        ProgressView("準備下載模型")
                    }
                }
            }
            if let error = models.error {
                Label(error, systemImage: "exclamationmark.circle").foregroundStyle(.red)
            }
        }
        .alert("移除本地模型？", isPresented: Binding(
            get: { deleting != nil }, set: { if !$0 { deleting = nil } }
        ), presenting: deleting) { model in
            Button("取消", role: .cancel) {}
            Button("移除", role: .destructive) {
                do {
                    try models.remove(model)
                    if selected == model.id { selected = "" }
                    Task { await LocalInference.shared.unload() }
                } catch {
                    models.error = error.localizedDescription
                }
            }
        } message: { model in
            Text("「\(model.alias)」的模型檔將從這部裝置移除。")
        }
    }
}
