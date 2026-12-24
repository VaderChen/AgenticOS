import SwiftUI
#if os(macOS)
import AppKit
import Darwin

@MainActor
enum AgenticOSInstance {
    // 程序結束時由核心自動釋放。保留鎖檔可讓同時啟動的程序使用同一個 inode。
    private static var lock: Int32 = -1
    private static var displayPort: CFMessagePort?
    private static weak var desktopState: DesktopWorkspaceState?

    private static func lockFile(in directory: URL) -> URL {
        let identifier = Bundle.main.bundleIdentifier ?? "dev.agenticos.apple"
        return directory.appending(path: ".instance-\(identifier).lock")
    }

    // 沿用單一實例鎖的 PID，後接每次啟動重新產生的本機通訊埠識別碼。
    // 不寫入統計資料，也不需要定時喚醒執行中的桌面。
    static func publishDisplay(of state: DesktopWorkspaceState) {
        desktopState = state
        guard lock >= 0, displayPort == nil else { return }
        var token = UUID().uuid
        let name = "dev.agenticos.display." + UUID(uuid: token).uuidString
        guard let port = CFMessagePortCreateLocal(nil, name as CFString, { _, message, payload, _ in
            MainActor.assumeIsolated {
                let data: Data
                if message == 1, let state = AgenticOSInstance.desktopState, state.ready,
                   let desktop = state.linuxDesktop, desktop.exitStatus == nil {
                    data = (try? JSONEncoder().encode(desktop.frameSample())) ?? Data()
                } else if (message == 2 || message == 3 || message == 4), let state = AgenticOSInstance.desktopState, state.ready,
                          state.linuxDesktop?.exitStatus == nil,
                          let conversation = state.conversation, conversation.storageAvailable {
                    if message == 2 {
                        data = (try? JSONEncoder().encode(conversation.usage)) ?? Data()
                    } else if message == 4 {
                        data = (try? JSONSerialization.data(withJSONObject: conversation.storage.fields)) ?? Data()
                    } else if let payload, CFDataGetLength(payload) <= 512,
                              let args = try? JSONSerialization.jsonObject(with: payload as Data) as? [String: Any],
                              let request = ConversationTurns.Query(arguments: args) {
                        let page = conversation.turnPage(filter: request.filter, cursor: request.cursor, limit: request.limit, minimumMS: request.minimumMS)
                        let answer = page?.fields ?? ["error": "翻頁位置無效或已切換對話，請從第一頁重新查詢。"]
                        data = (try? JSONSerialization.data(withJSONObject: answer)) ?? Data()
                    } else { data = Data() }
                } else {
                    data = Data()
                }
                return Unmanaged.passRetained(data as CFData)
            }
        }, nil, nil) else { return }
        CFMessagePortSetDispatchQueue(port, .main)
        let size = MemoryLayout<uuid_t>.size
        guard pwrite(lock, &token, size, off_t(MemoryLayout<pid_t>.size)) == size else {
            CFMessagePortInvalidate(port)
            return
        }
        displayPort = port
    }

    static func readDisplay(in directory: URL) -> [String: Any]? {
        guard let data = query(in: directory, message: 1) else { return nil }
        return (try? JSONDecoder().decode(DesktopFrameSample.self, from: data))?.fields
    }

    static func conversationUsage(in directory: URL) -> [String: Any] {
        guard let data = query(in: directory, message: 2),
              let usage = try? JSONDecoder().decode(ConversationUsage.self, from: data) else {
            return ["available": false]
        }
        return usage.fields
    }

    static func conversationStorage(in directory: URL) -> [String: Any] {
        guard let data = query(in: directory, message: 4),
              let fields = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            return ["available": false]
        }
        return fields
    }

    static func conversationTurns(in directory: URL, arguments: [String: Any]) -> [String: Any] {
        guard ConversationTurns.Query(arguments: arguments) != nil,
              let request = try? JSONSerialization.data(withJSONObject: arguments), request.count <= 512 else {
            return ["error": "請核對篩選條件、耗時下限（1 至 4294967295 毫秒）、翻頁位置與筆數（1 至 20）。"]
        }
        guard let response = query(in: directory, message: 3, payload: request),
              let object = try? JSONSerialization.jsonObject(with: response) as? [String: Any] else {
            return ["available": false]
        }
        return object
    }

    static func turnCommand(_ options: ArraySlice<String>, in directory: URL) -> Never {
        let help = "--conversation-turns [--filter all|tools|failed|reused|incomplete|retried] [--min-duration-ms 1..4294967295] [--limit 1..20] [--cursor 上頁的 next_cursor]"
        if options.elementsEqual(["--help"]) { print(help); exit(EXIT_SUCCESS) }
        var args: [String: Any] = [:]
        var pairs = options.makeIterator()
        while let key = pairs.next() {
            let field = key == "--min-duration-ms" ? "min_duration_ms" : String(key.dropFirst(2))
            guard ["--limit","--filter","--cursor","--min-duration-ms"].contains(key), args[field] == nil, let value = pairs.next() else {
                print(AppleDisplayTools.encode(["error": help]))
                exit(EXIT_FAILURE)
            }
            if key == "--limit" || key == "--min-duration-ms" { args[field] = Int(value) ?? 0 }
            else { args[field] = value }
        }
        let result = conversationTurns(in: directory, arguments: args)
        print(AppleDisplayTools.encode(result))
        exit(result["error"] == nil ? EXIT_SUCCESS : EXIT_FAILURE)
    }

    private static func query(in directory: URL, message: Int32, payload: Data? = nil) -> Data? {
        let fd = Darwin.open(lockFile(in: directory).path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK)
        guard fd >= 0 else { return nil }
        defer { close(fd) }
        var info = stat()
        var token = UUID().uuid
        let size = MemoryLayout<uuid_t>.size
        guard fstat(fd, &info) == 0, info.st_mode & S_IFMT == S_IFREG,
              info.st_uid == geteuid(), info.st_mode & 0o077 == 0,
              pread(fd, &token, size, off_t(MemoryLayout<pid_t>.size)) == size else { return nil }
        let name = "dev.agenticos.display." + UUID(uuid: token).uuidString
        guard let port = CFMessagePortCreateRemote(nil, name as CFString) else { return nil }
        var response: Unmanaged<CFData>?
        let status = CFMessagePortSendRequest(port, message, payload as CFData?, 0.1, 0.35, CFRunLoopMode.defaultMode.rawValue, &response)
        let limit = message == 3 ? 32768 : message == 2 ? 8192 : 4096
        guard let data = response?.takeRetainedValue() as Data?, status == kCFMessagePortSuccess,
              !data.isEmpty, data.count <= limit else { return nil }
        return data
    }

    static func claim(in directory: URL) throws -> Bool {
        if lock >= 0 { return true }
        let identifier = Bundle.main.bundleIdentifier ?? "dev.agenticos.apple"
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let file = lockFile(in: directory)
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

struct ModelRetryLabel: View {
    let retry: ModelRetry

    var body: some View {
        Label {
            Text("等待模型重試") + Text(verbatim: "  \(retry.attempt)/\(ModelRetry.delays.count) · \(retry.delayMS) ms")
        } icon: {
            Image(systemName: "arrow.clockwise")
        }
        .font(.subheadline).monospacedDigit()
        .accessibilityIdentifier("model-retry")
    }
}

@main @MainActor
struct AgenticOSApp: App {
    @State private var conversation: Conversation?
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
        if let mode = args.first, ["--mcp","--local-tool","--app-info","--matter","--time-zone","--storage-report","--env-compare","--tool-profile","--meal-plan","--usage-report","--junit-report","--test-stability","--coverage-report","--trace-report","--har-report","--table","--table-stack","--table-profile","--team-plan","--decision-matrix"].contains(mode) {
            LocalToolRunner.forward(args)
        }
        if args.first == "--provider-models" || args.first == "--provider-mcp" {
            ProviderModelCommand.run(args)
        }
        if args.first == "--conversation-turns" {
            AgenticOSInstance.turnCommand(args.dropFirst(), in: directory)
        }
        if args.first == "--conversation-storage" {
            guard args.count == 1 else {
                print(AppleDisplayTools.encode(["error": "對話儲存空間查詢不接受參數"]))
                exit(EXIT_FAILURE)
            }
            print(AppleDisplayTools.encode(AgenticOSInstance.conversationStorage(in: directory)))
            exit(EXIT_SUCCESS)
        }
        if args == ["--conversation-usage"] || args == ["--conversation-mcp"] {
            if args == ["--conversation-usage"] {
                print(AppleDisplayTools.encode(AgenticOSInstance.conversationUsage(in: directory)))
            } else {
                let annotations = ["readOnlyHint": true, "destructiveHint": false, "idempotentHint": true, "openWorldHint": false]
                let tool: [String: Any] = [
                    "name": "apple_conversation_usage",
                    "description": "查詢 Apple 桌面已保存的回覆耗時 reply_timing（有計時才提供，含最近和累計等待、首段預覽、摘要、重試和工具批次等待毫秒數）、重試等待狀態 model_retry（只在等待時提供 attempt、delay_ms 及可用的 http_status）、已保存回覆的重試次數 retries 與等待毫秒 retry_delay_ms（有重試時提供）、自動摘要開關 auto_compact、已存摘要長度 context_summary_bytes（UTF-8 位元組）、執行中的工具數、本批次完成、排隊、錯誤及合併數、最近一次送出的 tool_attempt（狀態、派送、回覆、未確認及修改類操作數）、最多八筆工具摘要 tool_reviews（recorded_at_ms 為 Unix 毫秒，interrupted 為上次修改檢查點，reviewed 只代表使用者已核對，不保證成功）、待核對筆數 tool_reviews_pending、保存狀態 tool_reviews_saved、已保存的最近回覆與累計 token 用量、工具執行次數、錯誤、重用與耗時。available=false 表示無法取得。未回報為 null，快取已含於輸入，推理已含於輸出。只提供統計，不含對話內容。unconfirmed_writes 大於零時請先核對狀態，勿直接重送。",
                    "inputSchema": ["type": "object", "properties": [String: Any](), "additionalProperties": false] as [String: Any],
                    "annotations": annotations
                ]
                let turns: [String: Any] = [
                    "name": "apple_conversation_turns",
                    "description": "從最新到最早查閱目前 Apple 桌面已保存回覆的逐輪用量與工具統計，不含對話文字、名稱、參數或結果。number 從 1 起算。filter 可選 tools 有工具、failed 有工具失敗、reused 有重用、incomplete 輸入或輸出回報不全、retried 有模型重試。可合併 min_duration_ms 篩選總耗時達指定毫秒數的回覆。timing 只在有計時時提供，含 duration_ms、first_preview_ms、summary_ms、重試實際等待 retry_wait_ms 和工具批次實際等待 tool_wait_ms。limit 預設 10。以 next_cursor 續查至 null，切換環境或重開後須重新查詢。未回報的數字為 null。工具耗時為各次執行的總和。",
                    "inputSchema": ["type": "object", "properties": [
                        "min_duration_ms": ["type": "integer", "minimum": 1, "maximum": UInt32.max] as [String: Any],
                        "filter": ["type": "string", "enum": ConversationTurns.Filter.allCases.map(\.rawValue)] as [String: Any],
                        "limit": ["type": "integer", "minimum": 1, "maximum": 20] as [String: Any],
                        "cursor": ["type": "string", "minLength": 1, "maxLength": 96] as [String: Any]
                    ], "additionalProperties": false] as [String: Any],
                    "annotations": annotations
                ]
                let storage: [String: Any] = [
                    "name": "apple_conversation_storage",
                    "description": "查詢目前 Apple 桌面的已保存對話筆數、檔案大小 file_bytes、磁碟配置 allocated_bytes、工具原文 tool_text_bytes、記憶體內工具文字 stored_tool_bytes 與壓縮筆數 compressed_tools。這次開啟後若已儲存，另提供最近編碼寫入的位元組 last_write_bytes 及是否只改尾端 incremental。只回傳統計，不含內容或路徑。未開啟時 available 為 false。",
                    "inputSchema": ["type": "object", "properties": [String: Any](), "additionalProperties": false] as [String: Any],
                    "annotations": annotations
                ]
                AppleDisplayTools.serveTools(server: "agenticos-apple-conversation", catalog: [tool, turns, storage]) { name, args in
                    if name == "apple_conversation_turns" {
                        return AgenticOSInstance.conversationTurns(in: directory, arguments: args)
                    }
                    guard args.isEmpty else { return ["error": "用量查詢不接受參數"] }
                    if name == "apple_conversation_storage" {
                        return AgenticOSInstance.conversationStorage(in: directory)
                    }
                    return AgenticOSInstance.conversationUsage(in: directory)
                }
            }
            exit(EXIT_SUCCESS)
        }
        if args == ["--display-status"] || args == ["--display-mcp"] || args == ["--display-mcp", "--allow-write"] {
            let display = AppleDisplayTools(defaults: .standard)
            let snapshot = { [directory] in AgenticOSInstance.readDisplay(in: directory) }
            if args == ["--display-status"] {
                let result = display.invoke(AppleDisplayTools.read, arguments: [:], writable: false,
                                            frameStatistics: snapshot)
                print(AppleDisplayTools.encode(result))
            } else {
                display.serve(writable: args.count == 2, frameStatistics: snapshot)
            }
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
        // 桌面會在選定環境後開啟該環境的對話。獨立聊天視窗才讀取根目錄的舊紀錄。
        #if os(macOS)
        #if DEBUG
        if smoke != nil || ProcessInfo.processInfo.environment["AGENTICOS_UI_TEST_SESSION"] != nil {
            _conversation = State(initialValue: Conversation(directory: directory))
        }
        #endif
        #elseif os(iOS) && !targetEnvironment(simulator)
        if DesktopInstallation.linuxResources() == nil {
            _conversation = State(initialValue: Conversation(directory: directory))
        }
        #else
        _conversation = State(initialValue: Conversation(directory: directory))
        #endif
        #if os(macOS) || (os(iOS) && !targetEnvironment(simulator))
        var environments = directory.appending(path: "Environments", directoryHint: .isDirectory)
        #if DEBUG && os(macOS)
        if let nativeSmoke { environments = nativeSmoke.root.appending(path: "Environments", directoryHint: .isDirectory) }
        #endif
        let state = DesktopWorkspaceState(directory: environments)
        _workspace = State(initialValue: state)
        #if os(macOS)
        AgenticOSInstance.publishDisplay(of: state)
        #endif
        #endif
    }

    var body: some Scene {
        #if os(macOS)
        Window("AgenticOS", id: "agenticos-desktop") {
            Group {
                #if DEBUG
                if let conversation {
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
        Window("本機工具", id: LocalToolsWindow.windowID) {
            LocalToolsWindow().defaultAppStorage(preferences)
        }
        .defaultSize(width: 960, height: 680)
        .keyboardShortcut("k", modifiers: [.command, .shift])
        #else
        WindowGroup("AgenticOS") {
            if let conversation {
                ConversationView(conversation: conversation).defaultAppStorage(preferences)
            }
            #if os(iOS) && !targetEnvironment(simulator)
            if conversation == nil {
                DesktopWorkspace(state: workspace).defaultAppStorage(preferences)
            }
            #endif
        }
        #endif
    }
}

struct ConversationView: View {
    @Bindable var conversation: Conversation

    @AppStorage("responsesBaseURL") private var providerURL = "https://api.openai.com/v1"
    @AppStorage("responsesModel") private var providerModel = ""
    @AppStorage("responsesStream") private var providerStream = false
    @State private var apiKey = ""
    @State private var draft = ""
    @State private var replyTask: Task<Void, Never>?
    @State private var settingsPresented = false
    @FocusState private var composerFocused: Bool
    @Environment(\.colorScheme) private var colorScheme

    private let accent = Color(red: 0.0, green: 0.52, blue: 0.47)

    private var connection: ProviderSettings {
        ProviderSettings(baseURL: providerURL, model: providerModel, apiKey: apiKey, stream: providerStream)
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
        .onDisappear { replyTask?.cancel() }
        .sheet(isPresented: $settingsPresented) {
            ProviderSettingsView(connection: connection) { settings in
                providerURL = settings.baseURL
                providerModel = settings.model
                providerStream = settings.stream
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
                            if let retry = conversation.usage.retry {
                                ModelRetryLabel(retry: retry)
                            } else {
                                Text("正在取得回覆").font(.subheadline).foregroundStyle(.secondary)
                            }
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
                if let replyTask {
                    Button { replyTask.cancel() } label: {
                        Label("停止回覆", systemImage: "stop.fill")
                            .labelStyle(.iconOnly)
                            .frame(minWidth: 31, minHeight: 31)
                    }
                    .buttonStyle(.borderedProminent)
                    .accessibilityIdentifier("stop-reply")
                } else {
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
        guard replyTask == nil else { return }
        let prompt = draft
        replyTask = Task {
            defer { replyTask = nil }
            if await conversation.send(prompt, settings: settings) { draft = "" }
        }
    }
}

struct ProviderSettingsView: View {
    @Environment(\.dismiss) private var dismiss
    @State private var baseURL: String
    @State private var model: String
    @State private var apiKey: String
    @State private var stream: Bool
    @State private var validationMessage: String?
    @State private var showModels = false
    let onSave: (ProviderSettings) -> Void
    let local: LocalModelSettings?

    init(connection: ProviderSettings, local: LocalModelSettings? = nil,
         onSave: @escaping (ProviderSettings) -> Void) {
        _baseURL = State(initialValue: connection.baseURL)
        _model = State(initialValue: connection.model)
        _apiKey = State(initialValue: connection.apiKey)
        _stream = State(initialValue: connection.stream)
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
                        .onChange(of: baseURL) { previous, current in
                            if !apiKey.isEmpty && previous != current { apiKey = "" }
                            validationMessage = nil
                        }
                    TextField("模型名稱", text: $model)
                        #if os(iOS)
                        .textInputAutocapitalization(.never)
                        #endif
                        .autocorrectionDisabled()
                        .accessibilityIdentifier("provider-model")
                    SecureField("API 金鑰", text: $apiKey)
                        .accessibilityIdentifier("provider-key")
                    Text("金鑰只保留在這次 App 執行期間。更改網址會清空金鑰。")
                        .font(.footnote).foregroundStyle(.secondary)
                    Button("瀏覽模型", systemImage: "list.bullet.rectangle") { showModels = true }
                        .accessibilityIdentifier("provider-browse")
                        .sheet(isPresented: $showModels) {
                            ProviderModelPicker(settings: ProviderSettings(baseURL: baseURL, model: model, apiKey: apiKey)) { id in
                                model = id
                                validationMessage = nil
                                showModels = false
                            }
                        }
                    Toggle("串流顯示回覆", isOn: $stream)
                        .accessibilityIdentifier("provider-stream")
                    Text("邊生成邊顯示文字。服務不支援串流時，請關閉此選項。")
                        .font(.footnote).foregroundStyle(.secondary)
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
        .frame(minWidth: 500, minHeight: 425)
        #endif
    }

    private func save() {
        let settings = ProviderSettings(baseURL: baseURL.trimmingCharacters(in: .whitespacesAndNewlines),
                                        model: model.trimmingCharacters(in: .whitespacesAndNewlines), apiKey: apiKey, stream: stream)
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
