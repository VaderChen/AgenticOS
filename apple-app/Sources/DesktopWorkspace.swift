#if os(macOS) || (os(iOS) && !targetEnvironment(simulator))
#if os(macOS)
import AppKit
#endif
import Observation
import SwiftUI
import NaturalLanguage

@MainActor @Observable
final class DesktopWorkspaceState {
    struct Environment: Identifiable {
        let id: UUID
        let installation: DesktopInstallation
        let manifest: DesktopInstallation.Manifest?
        let issue: String?

        var canStart: Bool {
            #if os(macOS)
            manifest?.supportsAppleDesktop == true || manifest?.supportsLinuxDesktop == true
            #else
            manifest?.supportsLinuxDesktop == true
            #endif
        }
    }

    private let root: URL
    private(set) var environments = [Environment]()
    private(set) var current: Environment?
    private(set) var conversation: Conversation?
    private(set) var ready = false
    private(set) var linuxDesktop: LinuxDesktopProcess?
    private(set) var installing = false
    private(set) var returningToSelection = false
    var notice: String?
    // 主程式處理原生桌面送出的對話 frame。系統工具仍由原生桌面執行。
    private(set) var consoleOutput: String?
    var started: Bool { current != nil }
    var version: String? { current?.manifest?.version }
    var installLabel: String { DesktopInstallation.linuxResources() == nil ? "安裝 Apple 原型" : "安裝 AgenticOS ARM64" }

    init(directory: URL) {
        root = directory
    }

    func reloadEnvironments() {
        guard !started else { return }
        do {
            guard FileManager.default.fileExists(atPath: root.path) else {
                environments = []
                return
            }
            let directories = try FileManager.default.contentsOfDirectory(at: root, includingPropertiesForKeys: [.isDirectoryKey],
                                                                           options: .skipsHiddenFiles)
            environments = directories.compactMap { url in
                guard let id = UUID(uuidString: url.lastPathComponent),
                      (try? url.resourceValues(forKeys: [.isDirectoryKey]).isDirectory) == true else { return nil }
                let installation = DesktopInstallation(directory: url)
                do {
                    return Environment(id: id, installation: installation, manifest: try installation.installed(), issue: nil)
                } catch {
                    return Environment(id: id, installation: installation, manifest: nil, issue: error.localizedDescription)
                }
            }.sorted { $0.installation.name.localizedStandardCompare($1.installation.name) == .orderedAscending }
        } catch {
            notice = error.localizedDescription
        }
    }

    func install() {
        guard !started, !installing else { return }
        installing = true
        defer { installing = false }
        do {
            let id = UUID()
            let installation = DesktopInstallation(directory: root.appending(path: id.uuidString, directoryHint: .isDirectory))
            let usedNames = Set(environments.map { $0.installation.name })
            let systemName = DesktopInstallation.linuxResources() == nil ? "AgenticOS" : "AgenticOS ARM64"
            var number = 1
            while usedNames.contains(number == 1 ? systemName : "\(systemName) \(number)") { number += 1 }
            _ = try installation.install(name: number == 1 ? systemName : "\(systemName) \(number)")
            notice = nil
            reloadEnvironments()
        } catch {
            notice = error.localizedDescription
        }
    }

    func start(_ environment: Environment, displayMode: DesktopDisplayMode = .fallback) {
        guard !started, environment.canStart else { return }
        do {
            guard let manifest = try environment.installation.installed() else { return }
            if manifest.supportsLinuxDesktop {
                guard let resources = DesktopInstallation.linuxResources() else {
                    notice = "目前 App 缺少 ARM64 Linux 執行層。"
                    return
                }
                let desktop = try LinuxDesktopProcess(installation: environment.installation, resources: resources,
                                                      displayMode: displayMode)
                desktop.onExit = { [weak self, weak desktop] status in
                    guard let self, let desktop, self.linuxDesktop === desktop else { return }
                    self.desktopExited(status)
                }
                linuxDesktop = desktop
            } else {
                let result = environment.installation.volume.withUnsafeFileSystemRepresentation { path in
                    aos_desktop_start(path)
                }
                guard result == 0 else { throw NSError(domain: NSPOSIXErrorDomain, code: Int(result)) }
            }
            conversation = Conversation(directory: environment.installation.directory)
            current = environment
            notice = nil
        } catch {
            notice = error.localizedDescription
        }
    }

    func remove(_ id: UUID) {
        guard !started, let environment = environments.first(where: { $0.id == id }) else { return }
        do {
            try environment.installation.removeFromWorkspace()
            notice = nil
            reloadEnvironments()
        } catch {
            notice = "無法刪除「\(environment.installation.name)」。\(error.localizedDescription)"
        }
    }

    func returnToSelection() {
        guard !returningToSelection else { return }
        returningToSelection = true
        if let linuxDesktop {
            linuxDesktop.close()
            Task { [weak self, weak linuxDesktop] in
                try? await Task.sleep(for: .seconds(6))
                guard let self, let linuxDesktop, self.linuxDesktop === linuxDesktop else { return }
                returningToSelection = false
                notice = "桌面仍在關閉，請稍後再試。"
            }
            return
        }
        #if os(macOS)
        let configuration = NSWorkspace.OpenConfiguration()
        configuration.createsNewApplicationInstance = true
        NSWorkspace.shared.openApplication(at: Bundle.main.bundleURL, configuration: configuration) { _, error in
            Task { @MainActor in
                if let error {
                    self.returningToSelection = false
                    self.notice = error.localizedDescription
                } else {
                    NSApp.terminate(nil)
                }
            }
        }
        #else
        returningToSelection = false
        #endif
    }

    private func desktopExited(_ status: Int32) {
        linuxDesktop = nil
        current = nil
        ready = false
        returningToSelection = false
        consoleOutput = nil
        conversation = nil
        notice = status == 0 ? nil : "ARM64 Linux 桌面程序已結束（\(status)）。啟動紀錄存於這套安裝的 desktop.log。"
        reloadEnvironments()
    }

    func post(_ type: UInt8, _ text: String = "") {
        let accepted = linuxDesktop?.send(["frame", String(UnicodeScalar(type)), text])
            ?? text.withCString { aos_desktop_message(CChar(bitPattern: type), $0) }
        if !accepted {
            notice = "桌面暫時無法接收訊息。"
        }
    }

    func postText(first: UInt8, continuation: UInt8, _ text: String) {
        let limit = Int(AOS_FRAME_LIMIT)
        if text.utf8.count <= limit {
            post(first, text)
            return
        }
        var type = first
        var chunk = ""
        for scalar in text.unicodeScalars {
            if chunk.utf8.count + scalar.utf8.count > limit {
                post(type, chunk)
                type = continuation
                chunk.removeAll(keepingCapacity: true)
            }
            chunk.unicodeScalars.append(scalar)
        }
        post(type, chunk)
    }

    func processFrames(receive: (UInt8, String) -> Void) {
        if let linuxDesktop {
            for (type, text) in linuxDesktop.drainFrames() { dispatch(type, text, receive: receive) }
            return
        }
        var payload = [CChar](repeating: 0, count: Int(AOS_FRAME_LIMIT) + 1)
        for _ in 0..<32 {
            let type = aos_desktop_receive(&payload, payload.count)
            guard type != 0 else { break }
            dispatch(UInt8(type), String(cString: payload), receive: receive)
        }
    }

    private func dispatch(_ type: UInt8, _ text: String, receive: (UInt8, String) -> Void) {
        switch type {
        case 94: ready = true
        case 99: consoleOutput = text
        default: break
        }
        receive(type, text)
    }
}

struct DesktopWorkspace: View {
    @Bindable var state: DesktopWorkspaceState

    @AppStorage("responsesBaseURL") private var providerURL = "https://api.openai.com/v1"
    @AppStorage("responsesModel") private var providerModel = ""
    @AppStorage("localModelID") private var localModelID = ""
    @State private var localModels = LocalModels()
    @State private var apiKey = ""
    @State private var showSettings = false
    @State private var audio = DesktopAudio()
    @State private var voiceRequest: UUID?
    @State private var voiceTask: Task<Void, Never>?
    @State private var voiceModelProgress: Progress?
    @State private var voiceStatus = ""
    @State private var voicePreview = ""
    @State private var voiceLanguage = "zh-TW"
    @State private var conversationHome = false
    @State private var homeExpiry: ContinuousClock.Instant?
    @State private var pendingVoicePrompt: (text: String, onHome: Bool)?
    @State private var speaking = false
    @State private var pendingDeletion: DesktopWorkspaceState.Environment?
    @Environment(\.displayScale) private var displayScale
    @Environment(\.scenePhase) private var scenePhase
    @State private var displayPoints = CGSize.zero
    #if os(macOS)
    @State private var toolbarHeight: CGFloat = 0
    #endif
    #if os(iOS)
    @State private var nativePixelScale: CGFloat?
    @State private var showDesktopKeyboard = false
    @State private var showDesktopControls = false
    @State private var desktopText = ""
    @FocusState private var desktopKeyboardFocused: Bool
    #endif

    #if DEBUG && os(macOS)
    var smoke: NativeDesktopSmoke?
    #endif

    private var connection: ProviderSettings {
        ProviderSettings(baseURL: providerURL, model: providerModel, apiKey: apiKey)
    }
    private var localModel: LocalModel? {
        localModels.catalog.first { $0.id == localModelID && localModels.installed.contains($0.id) }
    }

    private var displayMode: DesktopDisplayMode {
        #if os(iOS)
        return DesktopDisplayMode(points: displayPoints, scale: nativePixelScale ?? displayScale)
        #else
        var area = displayPoints
        area.height -= toolbarHeight
        return DesktopDisplayMode(points: area, scale: displayScale)
        #endif
    }

    var body: some View {
        VStack(spacing: 0) {
            if state.started {
                #if os(macOS)
                desktopToolbar
                DesktopCanvasSurface(linuxDesktop: state.linuxDesktop, onTick: update, onAttach: attached)
                    .overlay { if !state.ready { BootSplashView() } }
                    .overlay(alignment: .top) { voiceBanner }
                #else
                if let desktop = state.linuxDesktop {
                    if showDesktopControls { desktopToolbar }
                    iPadDesktopCanvasSurface(desktop: desktop, consoleOutput: state.consoleOutput, onTick: update,
                                             onGrab: showDesktopControls ? nil : { showDesktopControls = true })
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                        .background(.black)
                        .overlay { if !state.ready { BootSplashView() } }
                        .overlay(alignment: .top) { voiceBanner }
                        .ignoresSafeArea(edges: showDesktopControls ? [] : .all)
                }
                #endif
            } else if state.environments.isEmpty {
                ContentUnavailableView {
                    Label(state.installLabel, systemImage: "arrow.down.app")
                } description: {
                    Text("安裝完成後，在啟動選單選擇你的 AgenticOS 環境。")
                } actions: {
                    Button("安裝", action: state.install)
                        .buttonStyle(.borderedProminent)
                        .disabled(state.installing)
                        .accessibilityIdentifier("install-agenticos")
                }
            } else {
                HStack {
                    Text("選擇系統環境").font(.title2.bold())
                    Spacer()
                    Button(state.installLabel, systemImage: "plus", action: state.install)
                        .disabled(state.installing)
                        .accessibilityIdentifier("install-agenticos")
                }.padding(20)
                List(state.environments) { environment in
                    HStack {
                        VStack(alignment: .leading, spacing: 4) {
                            Text(environment.installation.name).font(.headline)
                            if let manifest = environment.manifest {
                                Text(manifest.displayDescription)
                                    .font(.caption).foregroundStyle(.secondary)
                            }
                            if let issue = environment.issue {
                                Text(issue).font(.caption).foregroundStyle(.red)
                            }
                        }
                        Spacer()
                        Button("啟動") {
                            state.start(environment, displayMode: displayMode)
                        }
                            .disabled(!environment.canStart)
                            .accessibilityLabel("啟動 \(environment.installation.name)")
                            .accessibilityIdentifier("start-environment-\(environment.id.uuidString)")
                        Button("刪除", role: .destructive) { pendingDeletion = environment }
                            .accessibilityLabel("刪除 \(environment.installation.name)")
                            .accessibilityIdentifier("delete-environment-\(environment.id.uuidString)")
                    }
                    .buttonStyle(.bordered)
                    .padding(.vertical, 6)
                }
            }
            if let notice = state.notice {
                Label(notice, systemImage: "exclamationmark.circle")
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(10)
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background {
            #if os(iOS)
            iPadDesktopGeometry { size, scale in
                displayPoints = size
                nativePixelScale = scale
            }
            .ignoresSafeArea()
            .accessibilityHidden(true)
            #else
            GeometryReader { geometry in
                Color.clear
                    .onAppear { displayPoints = geometry.size }
                    .onChange(of: geometry.size) { _, size in displayPoints = size }
            }
            .accessibilityHidden(true)
            #endif
        }
        #if os(macOS)
        .background(alignment: .top) {
            desktopToolbar.hidden()
                .background {
                    GeometryReader { geometry in
                        Color.clear
                            .onAppear { toolbarHeight = geometry.size.height }
                            .onChange(of: geometry.size.height) { _, height in toolbarHeight = height }
                    }
                }
                .accessibilityHidden(true)
                .allowsHitTesting(false)
        }
        #endif
        .alert("刪除系統環境？", isPresented: Binding(
            get: { pendingDeletion != nil },
            set: { if !$0 { pendingDeletion = nil } }
        ), presenting: pendingDeletion) { environment in
            Button("取消", role: .cancel) {}
                .keyboardShortcut(.defaultAction)
            #if os(macOS)
            Button("移到垃圾桶", role: .destructive) { state.remove(environment.id) }
            #else
            Button("刪除", role: .destructive) { state.remove(environment.id) }
            #endif
        } message: { environment in
            #if os(macOS)
            Text("「\(environment.installation.name)」的安裝、資料卷和對話紀錄將一併移到垃圾桶。")
            #else
            Text("「\(environment.installation.name)」的安裝、資料卷和對話紀錄將一併刪除。")
            #endif
        }
        .onChange(of: localModelID) { _, _ in
            if state.ready { publishModel() }
        }
        .sheet(isPresented: $showSettings, onDismiss: {
            guard let pending = pendingVoicePrompt else { return }
            pendingVoicePrompt = nil
            if state.started, localModel != nil || (try? connection.endpoint()) != nil {
                answer(pending.text, onHome: pending.onHome)
            }
        }) {
            ProviderSettingsView(connection: connection, local: LocalModelSettings(
                models: localModels, selected: $localModelID,
                selectedModel: {
                    publishModel()
                    showSettings = false
                }
            )) { settings in
                localModelID = ""
                providerURL = settings.baseURL
                providerModel = settings.model
                apiKey = settings.apiKey
                publishModel()
                showSettings = false
            }
        }
        #if os(iOS)
        .statusBarHidden(state.started && !showDesktopControls)
        .persistentSystemOverlays(state.started && !showDesktopControls ? .hidden : .automatic)
        #if DEBUG
        .onChange(of: state.ready) { _, ready in
            if ready && ProcessInfo.processInfo.environment["AGENTICOS_UI_TEST_DESKTOP_CONTROLS"] == "1" {
                showDesktopControls = true
            }
        }
        #endif
        .onChange(of: state.started) { _, started in
            showDesktopControls = false
            if !started {
                showDesktopKeyboard = false
                showSettings = false
                desktopText = ""
            }
        }
        .sheet(isPresented: $showDesktopKeyboard) {
            NavigationStack {
                Form {
                    TextField("輸入桌面文字", text: $desktopText)
                        .autocorrectionDisabled()
                        .textInputAutocapitalization(.never)
                        .focused($desktopKeyboardFocused)
                        .accessibilityIdentifier("desktop-keyboard-text")
                        .onAppear { desktopKeyboardFocused = true }
                        .onSubmit { sendDesktopText(enter: true) }
                    Button("輸入到桌面") { sendDesktopText(enter: false) }
                        .disabled(desktopText.isEmpty)
                        .accessibilityIdentifier("desktop-insert-text")
                    Button("輸入並按 Enter") { sendDesktopText(enter: true) }
                }
                .navigationTitle("桌面鍵盤")
                .toolbar { ToolbarItem(placement: .cancellationAction) { Button("取消") { showDesktopKeyboard = false } } }
            }
            .presentationDetents([.medium])
        }
        #endif
        .task {
            state.reloadEnvironments()
        }
        .onChange(of: state.started) { _, started in
            if !started {
                homeExpiry = nil
                pendingVoicePrompt = nil
                conversationHome = false
                stopAudio()
            }
        }
        .onChange(of: scenePhase) { _, phase in
            if phase == .background { stopAudio() }
        }
        #if DEBUG && os(macOS)
        .task(id: displayPoints) {
            guard displayPoints.width > 0, displayPoints.height > 0 else { return }
            try? await Task.sleep(for: .milliseconds(150))
            guard !Task.isCancelled else { return }
            state.reloadEnvironments()
            smoke?.prepare(state: state, displayMode: displayMode)
        }
        #endif
    }

    @ViewBuilder
    private var voiceBanner: some View {
        if voiceRequest != nil {
            VStack(alignment: .leading, spacing: 8) {
                HStack {
                    Text(voiceStatus).font(.subheadline.weight(.semibold))
                    Spacer()
                    Button("取消", role: .cancel, action: cancelVoice)
                }
                if let voiceModelProgress {
                    ProgressView(voiceModelProgress)
                        .accessibilityLabel("下載語音辨識模型")
                }
                if !voicePreview.isEmpty {
                    Text(voicePreview)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .lineLimit(3)
                        .accessibilityIdentifier("desktop-voice-transcript")
                }
            }
            .padding(14)
            .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 10))
            .frame(maxWidth: 430)
            .padding()
            .accessibilityElement(children: .contain)
        }
    }

    private var desktopToolbar: some View {
        HStack {
            Text(state.current?.installation.name ?? "AgenticOS").font(.headline)
            if let manifest = state.current?.manifest {
                Text(manifest.displayDescription).font(.caption).foregroundStyle(.secondary)
            }
            Spacer()
            #if os(iOS)
            Button("主控台", systemImage: "terminal") { sendKey(67) }
                .disabled(!state.ready)
                .accessibilityIdentifier("desktop-console")
            Button("鍵盤", systemImage: "keyboard") { showDesktopKeyboard = true }
                .disabled(!state.ready)
                .accessibilityIdentifier("desktop-keyboard")
            #endif
            Button(voiceRequest == nil ? "語音對話" : "停止錄音", systemImage: "mic") {
                toggleVoice(language: voiceLanguage, send: true, onHome: conversationHome)
            }
            .disabled(!state.ready || state.conversation?.sending == true || (voiceRequest != nil && !audio.recording))
            .accessibilityIdentifier("desktop-dictation")
            Button(speaking ? "停止朗讀" : "朗讀回覆", systemImage: speaking ? "stop.circle" : "speaker.wave.2") {
                playReply(stop: speaking)
            }
            .disabled(state.conversation?.entries.contains { $0.kind == .assistant } != true || voiceRequest != nil)
            .accessibilityIdentifier("desktop-read-reply")
            Button("模型設定", systemImage: "slider.horizontal.3") { showSettings = true }
                .disabled(!state.ready || state.conversation?.sending == true)
                .accessibilityIdentifier("desktop-model-settings")
            Button("啟動選單", systemImage: "square.grid.2x2") { state.returnToSelection() }
                .disabled(state.returningToSelection || state.conversation?.sending == true)
            #if os(iOS)
            Button("全螢幕", systemImage: "arrow.up.left.and.arrow.down.right") { showDesktopControls = false }
                .accessibilityIdentifier("hide-desktop-controls")
            #endif
        }
        .padding(.horizontal, 14).padding(.vertical, 8)
    }

    #if os(macOS)
    private func attached(_ canvas: DesktopCanvas) {
        #if DEBUG
        smoke?.run(canvas: canvas, state: state)
        #endif
    }
    #else
    private func sendKey(_ code: Int) {
        state.linuxDesktop?.send(["key", code, 1])
        state.linuxDesktop?.send(["key", code, 0])
    }

    private func sendDesktopText(enter: Bool) {
        if desktopText.isEmpty {
            if enter { sendKey(28) }
        } else if enter {
            if state.linuxDesktop?.send(["text-enter", desktopText]) != true {
                state.notice = "桌面暫時無法接收訊息。"
            }
        } else {
            state.post(86, desktopText)
        }
        desktopText = ""
        showDesktopKeyboard = false
    }
    #endif

    private func update() {
        state.processFrames { type, text in
            switch type {
            case 94: // ^ desktop-ready
                state.post(72, "1") // H
                state.post(71, voiceLanguage) // G
                state.post(64, "advanced") // @
                publishModel()
                showHistory()
            case 64: // @
                conversationHome = text != "advanced"
                state.post(64, text)
            case 59: // 清除對話頁上的問答
                homeExpiry = nil
                pendingVoicePrompt = nil
                audio.stopSpeech()
                state.post(59)
            case 81: // Q
                answer(text)
            case 79: // O
                showHistory()
            case 78: // N
                state.notice = "目前使用單一對話紀錄。"
            case 74: // J
                voiceLanguage = text
            case 63, 86: // ? 或 V
                toggleVoice(language: text, send: type == 63, onHome: type == 63)
            case 7: // HOME_PLAYBACK
                playReply(stop: text == "stop")
            case 65, 88:
                state.post(80, "0") // P
                state.notice = "這項功能尚未接上 Apple 使用者空間。"
            default:
                break
            }
        }
    }

    private func toggleVoice(language: String, send: Bool, onHome: Bool) {
        if audio.recording {
            audio.finishInput()
            return
        }
        guard language != "stop", voiceRequest == nil, let conversation = state.conversation, !conversation.sending else { return }
        let id = UUID()
        voiceRequest = id
        voiceStatus = "準備錄音"
        voicePreview = ""
        state.notice = nil
        state.post(80, "1")
        voiceTask = Task {
            do {
                let locale = language.isEmpty || language == "system" ? Locale.current.identifier : language
                try await audio.startInput(language: locale, progress: { progress in
                    guard voiceRequest == id else { return }
                    voiceModelProgress = progress
                    voiceStatus = progress == nil ? "準備錄音" : "下載語音辨識模型"
                }, meter: { state.post(44, String($0)) }, preview: { text in
                    if voiceRequest == id { voicePreview = text }
                }, captureEnded: {
                    guard voiceRequest == id else { return }
                    voiceStatus = "正在完成語音辨識"
                    state.post(83, "decoding")
                    state.post(80, "1")
                }) { result in
                    guard voiceRequest == id, state.conversation === conversation else { return }
                    voiceRequest = nil
                    voiceTask = nil
                    state.post(80, "0")
                    switch result {
                    case .success(let transcript):
                        state.post(83, "ready")
                        if send {
                            if localModel == nil, (try? connection.endpoint()) == nil {
                                pendingVoicePrompt = (transcript, onHome)
                            }
                            answer(transcript, onHome: onHome)
                        } else {
                            state.post(86, transcript)
                        }
                    case .failure(let error):
                        voiceFailed(error)
                    }
                }
                guard voiceRequest == id, state.conversation === conversation else { return }
                voiceTask = nil
                voiceStatus = send ? "錄音中，停頓 3 秒後送出" : "錄音中，停頓 3 秒後填入文字"
                state.post(83, "recording")
                state.post(80, "R")
            } catch {
                guard voiceRequest == id, state.conversation === conversation else { return }
                voiceRequest = nil
                voiceTask = nil
                state.post(80, "0")
                voiceFailed(error)
            }
        }
    }

    private func voiceFailed(_ error: Error) {
        state.post(83, (error as? DesktopAudio.InputError) == .noSpeech ? "no_speech" : "voice_error")
        state.notice = error.localizedDescription
    }

    private func playReply(stop: Bool) {
        if stop || audio.speaking {
            audio.stopSpeech()
            return
        }
        guard voiceRequest == nil, let text = state.conversation?.entries.last(where: { $0.kind == .assistant })?.text,
              !text.isEmpty else { return }
        let detected = NLLanguageRecognizer.dominantLanguage(for: text)?.rawValue
        let language = ["zh-Hant": "zh-TW", "zh-Hans": "zh-CN"][detected ?? ""] ?? detected ?? Locale.current.identifier
        do {
            try audio.speak(text, locale: language) {
                speaking = false
                state.post(7, "idle")
            }
            speaking = true
            state.post(7, "playing")
        } catch {
            state.notice = error.localizedDescription
        }
    }

    private func cancelVoice() {
        if voiceRequest != nil, state.started {
            state.post(80, "0")
            state.post(83, "ready")
        }
        voiceRequest = nil
        voiceTask?.cancel()
        voiceTask = nil
        voiceModelProgress = nil
        audio.cancelInput()
    }

    private func stopAudio() {
        cancelVoice()
        audio.stopSpeech()
    }

    private func publishModel() {
        let connected = (try? connection.endpoint()) != nil
        state.post(66, localModel?.alias ?? (connected ? providerModel : "")) // B
    }

    private func showHistory() {
        state.post(84) // T
        state.post(73, "apple\tAgenticOS") // I
        state.post(67, "apple") // C
        for entry in (state.conversation?.entries ?? []).suffix(24) where entry.kind != .tool {
            if entry.kind == .user {
                state.post(117, entry.text) // u
            } else {
                state.postText(first: 97, continuation: 0x1e, entry.text) // a
            }
        }
    }

    private func answer(_ text: String, onHome: Bool = false) {
        let settings = connection
        guard let conversation = state.conversation, let environment = state.current else { return }
        let local = localModel
        let now = ContinuousClock.now
        if onHome {
            let expiry = homeExpiry.flatMap { $0 > now ? $0 : nil } ?? now.advanced(by: .seconds(30 * 60))
            homeExpiry = expiry
            let remaining = now.duration(to: expiry).components
            let milliseconds = remaining.seconds * 1000 + remaining.attoseconds / 1_000_000_000_000_000
            state.post(59, String(milliseconds)) // ;
            state.post(40, text) // (
        }
        let expiry = homeExpiry
        guard local != nil || (try? settings.endpoint()) != nil else {
            state.post(80, "0")
            if !onHome { state.post(86, text) }
            state.notice = pendingVoicePrompt == nil ? "請選擇本地或遠端 AI 模型。" : "選好 AI 模型後會送出這段語音文字。"
            showSettings = true
            return
        }
        state.notice = nil
        state.post(80, "1")
        if onHome { state.post(83, "working") }
        Task {
            let success: Bool
            if let local {
                success = await conversation.send(text, model: local, file: localModels.file(for: local))
            } else {
                success = await conversation.send(text, settings: settings, linuxTool: environment.installation.linuxTool)
            }
            guard state.conversation === conversation else { return }
            if success {
                state.post(75) // K
                showHistory()
                if onHome, let expiry, homeExpiry == expiry, ContinuousClock.now < expiry,
                   let reply = conversation.entries.last(where: { $0.kind == .assistant }) {
                    state.postText(first: 95, continuation: 41, reply.text) // _ 及 )
                    if conversationHome { playReply(stop: false) }
                }
            } else {
                state.notice = conversation.error ?? "這次對話未能送出，請重試。"
            }
            if onHome { state.post(83, success ? "ready" : "voice_error") }
            state.post(80, "0")
        }
    }
}
#endif
