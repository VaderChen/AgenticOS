#if DEBUG && os(macOS)
import AppKit
import Foundation
import Metal
import QuartzCore
import SwiftUI
import WebKit

@MainActor
final class NativeDesktopSmoke {
    let root: URL
    let phase: String
    private var started = false
    private var prepared = false

    private struct Report: Encodable {
        let success: Bool
        let phase: String
        let version: String?
        let environments: Int
        let selected: String?
        let launcher: String?
        let output: String?
        let error: String?
    }

    // 測試必須使用獨立帳號目錄和虛擬控制器，即使環境變數遺漏也不連到實際裝置。
    nonisolated static var matterTestHome: URL? {
        guard let path = ProcessInfo.processInfo.environment["AGENTICOS_SMOKE_MATTER_HOME"] else { return nil }
        let url = URL(filePath: path, directoryHint: .isDirectory).resolvingSymlinksInPath()
        let temporary = URL(filePath: "/tmp", directoryHint: .isDirectory).resolvingSymlinksInPath()
        guard url.deletingLastPathComponent().path == temporary.path,
              url.lastPathComponent.hasPrefix("aos-matter-"),
              FileManager.default.fileExists(atPath: url.appending(path: "fixture").path) else { return nil }
        return url
    }

    init?() {
        let environment = ProcessInfo.processInfo.environment
        guard let folder = environment["AGENTICOS_NATIVE_SMOKE_ROOT"],
              let phase = environment["AGENTICOS_NATIVE_SMOKE_PHASE"],
              ["waydroid-a", "write-a", "write-b", "read-a", "read-b", "return-a", "apple-services-a",
               "desktop-folder-a", "daily-workspace-a", "assistant-workspace-a", "theme-components-a", "theme-widgets-restore-a", "themes-a", "theme-restore-a", "theme-effects-a", "wallpaper-video-a", "wallpaper-glass-a",
               "wallpaper-themes-a", "theme-workbench-a", "window-locker-a", "display-monitor-a","web-visibility-a","conversation-context-a","conversation-usage-a", "daybook-a","matter-a","habits-a","shopping-a","packing-a","occasions-a","lending-a","inventory-a","tasks-batch-a","contacts-merge-a","expense-claim-a","sales-quote-a","team-plan-a","shift-plan-a","purchase-plan-a","subscriptions-a","env-compare-a","junit-report-a","trace-report-a","test-stability-a","har-report-a","table-stack-a","sheet-special-a","sheet-split-a","sheet-distinct-a","coverage-report-a","schema-migration-a","workspace-order-a","file-tab-pins-a","file-ownership-a","file-refine-a","window-swap-a","process-views-a","web-idle-a","web-rectangles-a","calendar-import-a","flow-retry-a","flow-conditions-a","context-compare-a","directory-space-a","scene-idle-a","app-preview-a","mahjong-a","mahjong-preview-a","timer-presets-a","clipboard-pause-a","focus-cycle-a"].contains(phase) else { return nil }
        root = URL(filePath: folder, directoryHint: .isDirectory)
        self.phase = phase
    }

    func prepare(state: DesktopWorkspaceState, displayMode: DesktopDisplayMode, tracksWindow: Bool) async {
        guard !prepared else { return }
        prepared = true
        if phase == "write-a", state.environments.isEmpty {
            await state.install()
            await state.install()
        }
        let standalone = ["waydroid-a","theme-components-a","assistant-workspace-a","daily-workspace-a","display-monitor-a","web-visibility-a","conversation-context-a","conversation-usage-a","daybook-a","matter-a","habits-a","shopping-a","packing-a","occasions-a","lending-a","inventory-a","tasks-batch-a","contacts-merge-a","expense-claim-a","sales-quote-a","team-plan-a","shift-plan-a","purchase-plan-a","subscriptions-a","env-compare-a","junit-report-a","trace-report-a","test-stability-a","har-report-a","table-stack-a","sheet-special-a","sheet-split-a","sheet-distinct-a","coverage-report-a","schema-migration-a","workspace-order-a","file-tab-pins-a","file-ownership-a","file-refine-a","window-swap-a","process-views-a","web-idle-a","web-rectangles-a","calendar-import-a","flow-retry-a","flow-conditions-a","context-compare-a","directory-space-a","scene-idle-a","app-preview-a","mahjong-a","mahjong-preview-a","timer-presets-a","clipboard-pause-a","focus-cycle-a"].contains(phase)
        if standalone, state.environments.isEmpty {
            await state.install()
        }
        let index = phase.hasSuffix("-a") ? 0 : 1
        let expectedEnvironments = standalone || ["desktop-folder-a", "theme-widgets-restore-a", "themes-a", "theme-restore-a", "theme-effects-a",
                                    "wallpaper-video-a", "wallpaper-glass-a", "wallpaper-themes-a", "theme-workbench-a",
                                    "window-locker-a"].contains(phase) ? 1 : 2
        guard state.environments.count == expectedEnvironments, state.environments.allSatisfy(\.canStart) else {
            writeReport(state, error: state.notice ?? "預期安裝兩套獨立的 AgenticOS。")
            return
        }
        guard state.environments.allSatisfy({ $0.manifest?.supportsLinuxDesktop == true }) else {
            writeReport(state, error: "這項 smoke 測試需使用正式 ARM64 Linux 發行套件。")
            return
        }
        if standalone {
            let marker = state.environments[index].installation.guestRoot.appending(path: "etc/agenticos/wifi-onboarded")
            try? Data().write(to: marker)
        }
        if phase == "waydroid-a" {
            let folder = state.environments[index].installation.guestRoot.appending(path: "home/agenticos/Desktop")
            do {
                try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
                for source in try FileManager.default.contentsOfDirectory(at: root, includingPropertiesForKeys: nil)
                    where ["apk", "xapk", "android"].contains(source.pathExtension.lowercased()) {
                    try FileManager.default.copyItem(at: source, to: folder.appending(path: source.lastPathComponent))
                }
            } catch {
                writeReport(state, error: "無法準備桌面測試檔案。")
                return
            }
        }
        if phase == "focus-cycle-a" {
            // 固定隔離客體的卡片大小與相對位置，保留原有工作環境。
            let home = state.environments[index].installation.guestRoot.appending(path: "home/agenticos").resolvingSymlinksInPath()
            let profile = home.appending(path: ".local/state/agenticos/theme").resolvingSymlinksInPath()
            // 主題由使用者服務讀取，格位由桌面程序依客體的 HOME 讀取。
            let positions = state.environments[index].installation.guestRoot
                .appending(path: "root/.agenticos-widget-positions").resolvingSymlinksInPath()
            let base = root.resolvingSymlinksInPath().path + "/"
            do {
                guard profile.path.hasPrefix(base), positions.path.hasPrefix(base) else { throw SmokeError.event }
                try FileManager.default.createDirectory(at: profile.deletingLastPathComponent(), withIntermediateDirectories: true)
                let mask = 1 << Int(THEME_WIDGET_POMODORO.rawValue)
                try Data("v1\tclassic\tclassic\t7\t\(mask)\n".utf8).write(to: profile, options: .withoutOverwriting)
                try FileManager.default.setAttributes([.posixPermissions: 0o600], ofItemAtPath: profile.path)
                try FileManager.default.createDirectory(at: positions.deletingLastPathComponent(), withIntermediateDirectories: true)
                try Data("grid-right pomodoro 64 64 192 128\n".utf8).write(to: positions, options: .withoutOverwriting)
            } catch {
                writeReport(state, error: "請使用沒有自訂主題與卡片位置的隔離測試環境。")
                return
            }
        }
        // 主控台最小寬度為 590，窄螢幕自動解析度不一定容得下兩個等寬視窗。
        let fixedPair = phase == "waydroid-a" || phase == "focus-cycle-a" || phase == "file-ownership-a" || phase == "file-refine-a" || phase == "file-tab-pins-a" || phase == "workspace-order-a" || phase == "window-swap-a" || phase == "process-views-a"
        var mode = fixedPair ? DesktopDisplayMode(width: 1280, height: 720) : displayMode
        if phase == "waydroid-a" && ProcessInfo.processInfo.environment["AGENTICOS_WAYDROID_FHD"] == "1" {
            mode = DesktopDisplayMode(width: 1920, height: 1080)
        }
        // 隔離客體若有直立面板，交換實體長寬以維持相同的邏輯桌面。
        if phase == "mahjong-preview-a" {
            let config = state.environments[index].installation.guestRoot.appending(path: "etc/tablet-rotation")
            let angle = try? String(contentsOf: config, encoding: .utf8).trimmingCharacters(in: .whitespacesAndNewlines)
            if angle == "90" || angle == "270" {
                mode = DesktopDisplayMode(width: mode.height, height: mode.width)
            }
        }
        await state.start(state.environments[index], displayMode: mode,
                          tracksWindow: !fixedPair && phase != "mahjong-preview-a" && tracksWindow)
        if !state.started { writeReport(state, error: state.notice ?? "所選環境無法啟動。") }
    }

    func run(canvas: DesktopCanvas, state: DesktopWorkspaceState) {
        guard !started else { return }
        started = true
        Task { await perform(canvas: canvas, state: state) }
    }

    private func perform(canvas: DesktopCanvas, state: DesktopWorkspaceState) async {
        let label = phase.hasSuffix("-a") ? "arm64 profile a" : "arm64 profile b"
        let writing = phase.hasPrefix("write-")
        let expected = writing ? "OK" : label
        var failure: String?
        var stage = "建立桌面視窗"
        do {
            try await wait { canvas.window != nil && canvas.panelRect.width > 0 }
            guard let window = canvas.window else { throw SmokeError.noWindow }
            // 從命令列啟動測試副本時，先讓測試視窗真正可見，才能驗證 Metal 與輸入。
            window.makeKeyAndOrderFront(nil)
            NSApp.activate(ignoringOtherApps: true)
            stage = "等候桌面啟動"
            try await wait { state.ready }
            stage = "等候視窗顯示"
            let daily = ["daily-workspace-a", "daybook-a","matter-a","habits-a","shopping-a","packing-a","occasions-a","lending-a","inventory-a","tasks-batch-a","contacts-merge-a", "expense-claim-a","sales-quote-a","team-plan-a","shift-plan-a","purchase-plan-a","subscriptions-a", "env-compare-a","junit-report-a","trace-report-a","test-stability-a","har-report-a","table-stack-a","sheet-special-a","sheet-split-a","sheet-distinct-a","coverage-report-a","schema-migration-a", "web-idle-a", "web-rectangles-a", "calendar-import-a", "flow-retry-a","flow-conditions-a","context-compare-a","directory-space-a","scene-idle-a","app-preview-a","mahjong-a","mahjong-preview-a","timer-presets-a","clipboard-pause-a","focus-cycle-a"].contains(phase)
            let animatedWallpaper = phase == "wallpaper-video-a" || phase == "wallpaper-glass-a"
            if phase == "waydroid-a" || daily || animatedWallpaper || phase == "file-ownership-a" || phase == "file-refine-a" || phase == "file-tab-pins-a" || phase == "workspace-order-a" || phase == "process-views-a" || phase == "window-swap-a" || phase == "web-visibility-a" || phase == "assistant-workspace-a" || phase == "conversation-usage-a" || phase == "conversation-context-a" {
                // 這些測試直接讀取客體畫格或 WebKit 快照。測試視窗被遮住時仍需更新客體。
                try await wait { window.isVisible && !window.isMiniaturized }
                state.linuxDesktop?.setDisplayVisible(true)
            } else {
                try await wait { window.occlusionState.contains(.visible) }
            }
            stage = "操作桌面"
            try await Task.sleep(for: .milliseconds(300))
            if phase == "waydroid-a" {
                guard window.makeFirstResponder(canvas) else { throw SmokeError.event }
                state.post(71, "zh-TW")
                state.post(64, "desktop")
                let control = root.appending(path: "input")
                let trace = ProcessInfo.processInfo.environment["AGENTICOS_VIDEO_TRACE"] == "1"
                for _ in 0..<1200 {
                    try await Task.sleep(for: .milliseconds(200))
                    // 只在隔離測試取樣整個桌面的 Metal 計數，與客體的視窗送幀分開。
                    if trace, let desktop = state.linuxDesktop {
                        let sample = desktop.frameSample()
                        let line = "AOS_PANEL t_ns=\(DispatchTime.now().uptimeNanoseconds)" +
                            " published=\(sample.published) presented=\(sample.presented)" +
                            " failures=\(sample.gpu_failures ?? 0)\n"
                        FileHandle.standardError.write(Data(line.utf8))
                    }
                    guard let raw = try? String(contentsOf: control, encoding: .utf8) else { continue }
                    try FileManager.default.removeItem(at: control)
                    let parts = raw.split(whereSeparator: { $0.isWhitespace })
                    if parts.count == 2, let x = Int(parts[0]), let y = Int(parts[1]) {
                        try click(CGFloat(x), CGFloat(y), canvas: canvas, window: window)
                    } else if parts.count == 2, parts[0] == "key", let code = UInt16(parts[1]) {
                        try key("", code: code, window: window)
                    } else if parts.count == 3, parts[0] == "motion",
                              let x = Int(parts[1]), let y = Int(parts[2]),
                              let desktop = state.linuxDesktop {
                        try await measureMotion(x, y, canvas: canvas, window: window, desktop: desktop)
                    } else if parts.count == 6, parts[0] == "swipe",
                              let x = Int(parts[1]), let y = Int(parts[2]),
                              let endX = Int(parts[3]), let endY = Int(parts[4]), let ms = Int(parts[5]),
                              let desktop = state.linuxDesktop {
                        try await measureMotion(x, y, canvas: canvas, window: window, desktop: desktop,
                                                swipe: (endX, endY, ms))
                    } else if raw == "remote-keyboard" {
                        // 僅在隔離桌面重現共用虛擬鍵碼的遠端鍵盤，固定使用無帳號資料的樣本。
                        for text in ["a", "Z", "9", "+", "@", "b._-", "!", "x"] {
                            try key(text, code: 0, window: window)
                        }
                        try key("", code: 51, window: window)
                    } else if parts.count == 1, let i = Int(parts[0]) {
                        var bitmap: NSBitmapImageRep?
                        try await wait {
                            bitmap = screenshot(state)
                            return bitmap != nil
                        }
                        guard let png = bitmap?.representation(using: .png, properties: [:]) else { throw SmokeError.noWindow }
                        try png.write(to: root.appending(path: "desktop-\(i).png"), options: .atomic)
                    } else if raw.hasPrefix("end") {
                        writeReport(state, error: nil)
                        return
                    } else { throw SmokeError.event }
                }
                throw SmokeError.event
            }
            if phase == "process-views-a" {
                stage = "檢查活動監視器的程序欄位切換"
                try await verifyProcessViews(state: state, window: window, canvas: canvas)
                writeReport(state, error: nil)
                return
            }
            if phase == "clipboard-pause-a" {
                stage = "確認剪貼簿暫停、定時與重新開啟"
                try await verifyClipboardPause(state: state, canvas: canvas, window: window)
                writeReport(state, error: nil)
                return
            }
            if phase == "focus-cycle-a" {
                stage = "檢查專注番茄鐘的循環、暫停與重設"
                try await verifyFocusCycle(state: state, canvas: canvas, window: window)
                writeReport(state, error: nil)
                return
            }
            if phase == "timer-presets-a" {
                stage = "檢查計時器常用時間"
                try await verifyTimerPresets(state: state, canvas: canvas, window: window)
                writeReport(state, error: nil)
                return
            }
            if phase == "file-ownership-a" || phase == "file-refine-a" {
                try await verifyFileCriteria(state: state, window: window, canvas: canvas, stage: &stage, refine: phase == "file-refine-a")
                writeReport(state, error: nil)
                return
            }
            if phase == "file-tab-pins-a" {
                try await verifyFileTabPins(state: state, window: window, canvas: canvas, stage: &stage)
                writeReport(state, error: nil)
                return
            }
            if phase == "workspace-order-a" {
                stage = "檢查虛擬桌面順序與視窗歸屬"
                try await verifyWorkspaceOrder(state: state, window: window, canvas: canvas, stage: &stage)
                writeReport(state, error: nil)
                return
            }
            if phase == "window-swap-a" {
                stage = "檢查日曆與主控台的視窗交換、多步復原和重做"
                try await verifyWindowSwap(state: state, window: window, canvas: canvas)
                writeReport(state, error: nil)
                return
            }
            if phase == "conversation-context-a" {
                stage = "經由客體工具試算上下文"
                guard let desktop = state.linuxDesktop, let conversation = state.conversation,
                      let raw = ProcessInfo.processInfo.environment["AGENTICOS_CONTEXT_TEST_PORT"], let port = UInt16(raw),
                      let catalog = await desktop.agentTools.definitions(), catalog.contains("context_preview"),
                      let value = await desktop.agentTools.call("context_preview", arguments: #"{"request":"{\"messages\":[]}"}"#),
                      value.contains(#""status":"fits""#) else { throw SmokeError.event }
                let settings = ProviderSettings(baseURL: "http://127.0.0.1:\(port)/v1", model: "fixture", apiKey: "")
                stage = "核對分批摘要、原始記錄及合計用量"
                let original = conversation.entries
                guard original.count == 9, !conversation.autoCompact else { throw SmokeError.event }
                try conversation.setAutoCompact(true)
                guard await conversation.send("新問題", settings: settings),
                      conversation.contextSummary == "兩批摘要", conversation.entries.starts(with: original),
                      conversation.usage.latest?.rounds == 3, conversation.usage.latest?.input.tokens == 90,
                      conversation.usage.latest?.output.tokens == 12 else { throw SmokeError.event }
                stage = "產生窄版與寬版自動摘要控制項"
                for width in [340, 620] {
                    let controls = DesktopContextControls(conversation: conversation).frame(width: CGFloat(width))
                        .environment(\.locale, Locale(identifier: "zh-Hant")).environment(\.colorScheme, .light)
                        .foregroundStyle(.black).background(Color.white)
                    // Switch 與原生按鈕須由 AppKit 繪製，ImageRenderer 會以佔位圖取代。
                    let view = NSHostingView(rootView: controls)
                    view.appearance = NSAppearance(named: .aqua)
                    view.setFrameSize(view.fittingSize)
                    let host = NSWindow(contentRect: view.bounds, styleMask: [.borderless], backing: .buffered, defer: false)
                    host.contentView = view
                    view.layoutSubtreeIfNeeded()
                    host.displayIfNeeded()
                    guard let bitmap = view.bitmapImageRepForCachingDisplay(in: view.bounds) else { throw SmokeError.noWindow }
                    view.cacheDisplay(in: view.bounds, to: bitmap)
                    guard let png = bitmap.representation(using: .png, properties: [:]) else { throw SmokeError.noWindow }
                    try png.write(to: root.appending(path: "controls-\(width).png"), options: .atomic)
                }
                stage = "核對已保存摘要、關閉及清除"
                let folder = root.appending(path: "Environments")
                guard let location = try FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil)
                    .first(where: { FileManager.default.fileExists(atPath: $0.appending(path:"conversation.json").path) })
                else { throw SmokeError.event }
                let reopened = Conversation(directory: location)
                guard reopened.autoCompact, reopened.contextSummary == "兩批摘要" else { throw SmokeError.event }
                try conversation.setAutoCompact(false)
                guard conversation.contextSummary == "兩批摘要", await conversation.send("再一題", settings: settings),
                      conversation.usage.latest?.rounds == 1 else { throw SmokeError.event }
                try conversation.setAutoCompact(false, clear: true)
                let reset = Conversation(directory: location)
                guard !reset.autoCompact, reset.contextSummary == nil, reset.entries.count == original.count + 4,
                      reset.entries.starts(with: original) else { throw SmokeError.event }
                writeReport(state, error: nil)
                return
            }
            if phase == "conversation-usage-a" {
                stage = "檢查桌面最近回覆與對話累計"
                guard let desktop = state.linuxDesktop, let usage = state.conversation?.usage,
                      usage.replies > 1, usage.latest != nil else { throw SmokeError.event }
                if ProcessInfo.processInfo.environment["AGENTICOS_REVIEW_REOPEN"] == "1" {
                    stage = "核對意外中斷後的派送紀錄"
                    guard let conversation = state.conversation, !conversation.sending,
                          conversation.showToolReview, usage.attempt == nil, usage.reviews.saved,
                          usage.reviews.records.map({ $0.attempt.status }) == [.interrupted, .failed, .cancelled]
                    else { throw SmokeError.event }
                    func captureReviews(_ name: String, pending: Bool = false) throws {
                        let log = conversation.usage.reviews
                        let list = DesktopReviewList(log: log, pendingOnly: pending) { _ in }
                            .environment(\.locale, Locale(identifier: "zh-Hant")).frame(width: pending ? 340 : 520)
                            .foregroundStyle(.black).background(Color.white)
                        let renderer = ImageRenderer(content: list)
                        renderer.scale = 2
                        guard let image = renderer.cgImage,
                              let png = NSBitmapImageRep(cgImage: image).representation(using: .png, properties: [:])
                        else { throw SmokeError.noWindow }
                        try png.write(to: root.appending(path: name + ".png"), options: .atomic)
                    }
                    try captureReviews("review-history")
                    try await wait { FileManager.default.fileExists(atPath: root.appending(path: "mark-reviewed").path) }
                    stage = "核對使用者標記、篩選及只清除已核對項目"
                    try conversation.editReviews(.setReviewed(index: 0, value: true), matching: usage.reviews.records)
                    guard !conversation.showToolReview, conversation.usage.reviews.pendingCount == 2,
                          conversation.usage.reviews.records.first?.attempt.unconfirmedWrites == 1
                    else { throw SmokeError.event }
                    try captureReviews("review-pending", pending: true)
                    try captureReviews("review-marked")
                    try await wait { FileManager.default.fileExists(atPath: root.appending(path: "remove-reviewed").path) }
                    try conversation.editReviews(.removeReviewed, matching: conversation.usage.reviews.records)
                    guard conversation.usage.reviews.records == Array(usage.reviews.records.dropFirst()) else {
                        throw SmokeError.event
                    }
                    try Data().write(to: root.appending(path: "removed-reviewed"))
                    try await wait { FileManager.default.fileExists(atPath: root.appending(path: "clear-reviews").path) }
                    try conversation.clearReviews(matching: conversation.usage.reviews.records)
                    guard !conversation.showToolReview, conversation.usage.reviews.records.isEmpty else { throw SmokeError.event }
                    try Data().write(to: root.appending(path: "cleared"))
                    try await wait { FileManager.default.fileExists(atPath: root.appending(path: "verified").path) }
                    writeReport(state, error: nil)
                    return
                }
                func press(_ code: Int, _ down: Int) throws {
                    guard desktop.send(["key", code, down]) else { throw SmokeError.event }
                }
                func capture(_ name: String) async throws -> Data {
                    try await Task.sleep(for: .milliseconds(750))
                    // 發布中的 Metal 畫格可能正被寫入。沿用桌面截圖的一秒等待與同一份像素緩衝。
                    guard let video = state.linuxDesktop?.video, let bytes = try await DesktopScreenshot(video: video)?.png else {
                        throw SmokeError.noWindow
                    }
                    try bytes.write(to: root.appending(path: name + ".png"), options: .atomic)
                    return bytes
                }
                state.post(71, "zh-TW")
                try await Task.sleep(for: .seconds(1))
                try press(56, 1)
                try press(57, 1)
                try press(57, 0)
                try press(56, 0)
                try await Task.sleep(for: .milliseconds(500))
                // V 封包在快速啟動期間送到背景草稿，這裡要直接輸入搜尋欄。
                for code in [22,31,30,34,18,28] { // usage、Enter
                    try press(code, 1)
                    try press(code, 0)
                }
                try await Task.sleep(for: .milliseconds(700))
                let latest = try await capture("usage-latest")
                try press(106, 1)
                try press(106, 0)
                let total = try await capture("usage-total")
                guard total != latest else { throw SmokeError.event }
                if let raw = ProcessInfo.processInfo.environment["AGENTICOS_TOOL_TEST_PORT"], let port = UInt16(raw),
                   let conversation = state.conversation {
                    stage = "驗證同批工具、重用與結束清除"
                    try press(1, 1)
                    try press(1, 0)
                    state.post(64, "simple")
                    state.post(80, "1")
                    var pending: [(String, String)] = []
                    var bridge: GuestAgentTools!
                    // 使用獨立的測試偏好與模擬桌面，寫入僅做為排程分界。
                    let suite = "agenticos.test.batch." + UUID().uuidString
                    guard let defaults = UserDefaults(suiteName: suite) else { throw SmokeError.event }
                    defer { defaults.removePersistentDomain(forName: suite) }
                    defaults.set(true, forKey: GuestAgentTools.workspacePermission)
                    bridge = GuestAgentTools(display: AppleDisplayTools(defaults: defaults)) { request in
                        let fields = request.components(separatedBy: "\t")
                        let name = fields[1] == "workspace" ? fields[2] : fields[1]
                        if name == "list-v2" {
                            bridge.receive(fields[0] + "\t" + #"{"tools":[{"type":"function","name":"desktop_workspaces"},{"type":"function","name":"desktop_open_background"},{"type":"function","name":"desktop_open_group"}]}"#)
                        } else if name == "list" {
                            bridge.receive(fields[0] + "\t" + #"{"tools":[{"type":"function","name":"text_stats"},{"type":"function","name":"calculate"}]}"#)
                        } else {
                            pending.append((fields[0], name))
                        }
                        return true
                    }
                    defer { bridge.close(); bridge = nil }
                    let settings = ProviderSettings(baseURL: "http://127.0.0.1:\(port)/v1", model: "test", apiKey: "")
                    let send = Task { [bridge] in
                        await conversation.send("測試工具", settings: settings, guest: bridge,
                                                onActivity: { state.showToolActivity($0) })
                    }
                    defer { send.cancel() }
                    try await wait { pending.contains { $0.1 == "calculate" } }
                    // 擷取的是客體共用緩衝區。主機若已被遮住，仍需等待新畫格發布。
                    let initial = desktop.frameSample().published
                    try await wait { desktop.frameSample().published > initial }
                    _ = try await capture("activity")
                    try await wait { FileManager.default.fileExists(atPath: root.appending(path: "release").path) }
                    for (index, name) in ["calculate", "text_stats", "desktop_open_background"].enumerated() {
                        try await wait { pending.contains { $0.1 == name } }
                        guard let position = pending.firstIndex(where: { $0.1 == name }),
                              index == 2 || !pending.contains(where: { $0.1 == "desktop_open_background" }) else {
                            throw SmokeError.event
                        }
                        let (id, _) = pending.remove(at: position)
                        bridge.receive(id + "\t" + (name == "calculate" ? #"{"error":"私密測試錯誤"}"# : "42"))
                        if index == 0 {
                            try await wait { conversation.usage.batch?.completed == 1 && !pending.isEmpty }
                            _ = try await capture("activity-partial")
                            try await wait { FileManager.default.fileExists(atPath: root.appending(path: "finish").path) }
                        }
                    }
                    stage = "檢查工具執行後的模型重試與等待提示"
                    try await wait { conversation.usage.retry != nil }
                    guard let retry = conversation.usage.retry, retry.status == 503, retry.attempt == 1,
                          retry.delayMS == 3000, pending.isEmpty, conversation.usage.replies == 3 else { throw SmokeError.event }
                    let banner = ModelRetryLabel(retry: retry)
                        .environment(\.locale, Locale(identifier: "zh-Hant")).padding().frame(width: 320)
                        .foregroundStyle(.black).background(Color.white)
                    let snapshot = ImageRenderer(content: banner)
                    snapshot.scale = 2
                    guard let image = snapshot.cgImage,
                          let data = NSBitmapImageRep(cgImage: image).representation(using: .png, properties: [:])
                    else { throw SmokeError.noWindow }
                    try data.write(to: root.appending(path: "model-retry.png"), options: .atomic)
                    guard await send.value, conversation.usage.retry == nil, conversation.usage.runningTools == 0,
                          conversation.usage.batch == nil, pending.isEmpty else { throw SmokeError.event }
                    stage = "檢查已提交回覆的逐輪用量、篩選與展開明細"
                    func turns(_ filter: ConversationTurns.Filter) -> ConversationTurns.Page? {
                        conversation.turnPage(filter: filter, cursor: nil, limit: 8)
                    }
                    guard let page = turns(.all), page.items.map(\.id) == [4, 3, 2, 1],
                          turns(.failed)?.items.map(\.id) == [4], turns(.reused)?.items.map(\.id) == [4],
                          turns(.tools)?.items.map(\.id) == [4, 3], turns(.incomplete)?.items.map(\.id) == [4, 1],
                          turns(.retried)?.items.map(\.id) == [4], page.items[0].usage?.retries == 1,
                          page.items[0].toolCalls == 4, page.items[1].tools.untracked == 1,
                          page.items[1].usage?.input.detailBase == 100, page.items[3].usage == nil
                    else { throw SmokeError.event }
                    for width in [340, 620] {
                        let panel = DesktopConversationStorage(storage: conversation.storage, expanded: .constant(true))
                            .environment(\.locale, Locale(identifier: "zh-Hant")).environment(\.colorScheme, .light)
                            .padding().frame(width: CGFloat(width)).foregroundStyle(.black).background(Color.white)
                        let renderer = ImageRenderer(content: panel)
                        renderer.scale = 2
                        guard let image = renderer.cgImage,
                              let png = NSBitmapImageRep(cgImage: image).representation(using: .png, properties: [:])
                        else { throw SmokeError.noWindow }
                        try png.write(to: root.appending(path: "storage-\(width).png"), options: .atomic)
                    }
                    for width in [360, 660] {
                        let list = DesktopTurnList(page: page, expanded: .constant(width == 360 ? 4 : 3))
                            .environment(\.locale, Locale(identifier: "zh-Hant")).frame(width: CGFloat(width))
                            .foregroundStyle(.black).background(Color.white)
                        let renderer = ImageRenderer(content: list)
                        renderer.scale = 2
                        guard let image = renderer.cgImage,
                              let png = NSBitmapImageRep(cgImage: image).representation(using: .png, properties: [:])
                        else { throw SmokeError.noWindow }
                        try png.write(to: root.appending(path: "turns-\(width).png"), options: .atomic)
                    }
                    state.post(80, "0")
                    _ = try await capture("activity-done")
                    try await wait { FileManager.default.fileExists(atPath: root.appending(path: "review").path) }
                    stage = "核對中止回覆後的工具摘要"
                    let saved = conversation.entries
                    func saveReview(_ name: String, _ expected: ToolAttempt.Status) throws {
                        guard let summary = conversation.usage.attempt, summary.status == expected,
                              conversation.showToolReview, conversation.entries == saved, !conversation.sending,
                              conversation.usage.batch == nil, conversation.usage.runningTools == 0,
                              conversation.pendingPrompt == nil, conversation.pendingReply.isEmpty,
                              pending.isEmpty else { throw SmokeError.event }
                        for width in [360, 720] {
                            let panel = DesktopToolReview(attempt: summary) {}
                                .environment(\.locale, Locale(identifier: "zh-Hant")).frame(width: CGFloat(width))
                                .foregroundStyle(.black).background(Color.white)
                            let renderer = ImageRenderer(content: panel)
                            renderer.scale = 2
                            guard let image = renderer.cgImage,
                                  let png = NSBitmapImageRep(cgImage: image).representation(using: .png, properties: [:])
                            else { throw SmokeError.noWindow }
                            try png.write(to: root.appending(path: "\(name)-\(width).png"), options: .atomic)
                        }
                    }
                    func startReview(_ model: String) -> Task<Bool, Never> {
                        let route = ProviderSettings(baseURL: settings.baseURL, model: model, apiKey: "")
                        return Task { [bridge] in await conversation.send("私密測試", settings: route, guest: bridge) }
                    }
                    let interrupted = startReview("cancel")
                    defer { interrupted.cancel() }
                    try await wait { pending.first?.1 == "text_stats" }
                    bridge.receive(pending.removeFirst().0 + "\t" + #"{"error":"私密錯誤"}"#)
                    try await wait { pending.first?.1 == "desktop_open_background" }
                    let late = pending.removeFirst()
                    interrupted.cancel()
                    guard await !interrupted.value, conversation.error == nil else { throw SmokeError.event }
                    bridge.receive(late.0 + "\t42")
                    try saveReview("cancelled", .cancelled)
                    try await wait { FileManager.default.fileExists(atPath: root.appending(path: "next-review").path) }
                    let failed = startReview("failure")
                    defer { failed.cancel() }
                    try await wait { pending.first?.1 == "desktop_open_background" }
                    guard !conversation.showToolReview else { throw SmokeError.event }
                    do {
                        try conversation.editReviews(.setReviewed(index: 0, value: true), matching: conversation.usage.reviews.records)
                        throw SmokeError.event
                    } catch let error as CocoaError where error.code == .fileWriteNoPermission {}
                    bridge.receive(pending.removeFirst().0 + "\t42")
                    try await wait { pending.first?.1 == "calculate" }
                    bridge.receive(pending.removeFirst().0 + "\t42")
                    guard await !failed.value, conversation.error != nil else { throw SmokeError.event }
                    try saveReview("failed", .failed)
                    try await wait { FileManager.default.fileExists(atPath: root.appending(path: "finish-review").path) }
                    if ProcessInfo.processInfo.environment["AGENTICOS_REVIEW_STOP"] == "1" {
                        // 只在隔離測試副本以模擬通道重現派送後遭外部終止。
                        let active = startReview("cancel")
                        defer { active.cancel() }
                        try await wait { pending.first?.1 == "text_stats" }
                        bridge.receive(pending.removeFirst().0 + "\t42")
                        try await wait { pending.first?.1 == "desktop_open_background" }
                        try Data().write(to: root.appending(path: "in-flight"))
                        try await Task.sleep(for: .seconds(12))
                        throw SmokeError.event
                    }

                }
                try await Task.sleep(for: .seconds(3))
                writeReport(state, error: nil)
                return
            }
            if phase == "display-monitor-a" || phase == "web-visibility-a" {
                stage = phase == "web-visibility-a" ? "核對客體視窗可見通知" : "核對桌面效能浮窗與本機查詢"
                try await verifyDisplayMonitor(state: state, window: window)
                writeReport(state, error: nil)
                return
            }
            let logical = state.linuxDesktop?.displayMode.logicalSize ?? canvas.panelSize
            // 關閉首次啟動的網路視窗，再由 Linux F9 鍵開啟原生主控台。
            if !phase.hasPrefix("theme") && phase != "wallpaper-themes-a" && phase != "assistant-workspace-a" && !daily {
                try click(logical.width - 30, 53, canvas: canvas, window: window)
            }
            try await Task.sleep(for: .milliseconds(150))
            if daily {
                try await verifyDailyWorkspace(canvas: canvas, state: state, window: window)
                writeReport(state, error: nil)
                return
            }
            if phase == "assistant-workspace-a" {
                try await verifyAssistantWorkspace(canvas: canvas, window: window, state: state)
                writeReport(state, error: nil)
                return
            }
            if phase == "desktop-folder-a" {
                try await verifyDesktopFolder(state: state)
                writeReport(state, error: nil)
                return
            }
            if phase == "theme-widgets-restore-a" {
                try await restoreThemeWidget(canvas: canvas, window: window, state: state)
                writeReport(state, error: nil)
                return
            }
            if phase == "theme-components-a" {
                try await verifyThemeComponents(canvas: canvas, window: window, state: state)
                writeReport(state, error: nil)
                return
            }
            if phase == "themes-a" || phase == "theme-restore-a" || phase == "theme-effects-a" {
                try await verifyThemes(canvas: canvas, window: window, state: state, restoring: phase == "theme-restore-a")
                writeReport(state, error: nil)
                return
            }
            if animatedWallpaper {
                try await verifyAnimatedWallpaper(window: window, state: state)
                writeReport(state, error: nil)
                return
            }
            if phase == "wallpaper-themes-a" {
                try await verifyThemeWallpaperControl(canvas: canvas, window: window, state: state)
                writeReport(state, error: nil)
                return
            }
            if phase == "theme-workbench-a" {
                try await verifyWorkbench(canvas: canvas, window: window, state: state)
                writeReport(state, error: nil)
                return
            }
            if phase == "window-locker-a" {
                try await verifyWindowLocker(canvas: canvas, window: window, state: state)
                writeReport(state, error: nil)
                return
            }
            if phase == "apple-services-a" {
                func tap(_ x: CGFloat, _ y: CGFloat) async throws {
                    try click(x, y, canvas: canvas, window: window)
                    try await Task.sleep(for: .milliseconds(150))
                }
                guard let guestRoot = state.current?.installation.guestRoot else { throw SmokeError.noWindow }
                let library = guestRoot.appending(path: "var/lib/agenticos/apple-app-library/desktop.json")
                let update = guestRoot.appending(path: "run/agenticos-ota/status")
                try await tap(24, 13)
                try await tap(106, 285)
                try await tap(106, 95)
                try await wait {
                    (try? String(contentsOf: library, encoding: .utf8).contains("studio.paint")) == true
                }
                try await tap(24, 13)
                try await tap(106, 323)
                try await tap(106, 209)
                try await wait {
                    (try? String(contentsOf: update, encoding: .utf8).hasPrefix("current\n")) == true
                }
                window.toggleFullScreen(nil)
                try await wait { window.styleMask.contains(.fullScreen) }
                try await Task.sleep(for: .seconds(1))
                try await tap(24, 13)
                try await tap(106, 360)
                try await wait { !window.styleMask.contains(.fullScreen) }
                writeReport(state, error: nil)
                return
            }
            stage = "開啟主控台並執行指令"
            try key("", code: 101, window: window)
            try await Task.sleep(for: .milliseconds(220))
            let command = writing ? "write /resume.txt \(label)" : "cat /resume.txt"
            for character in command {
                guard let code = Self.macKeys[character] else { throw SmokeError.event }
                try key(String(character), code: code, window: window)
            }
            try await Task.sleep(for: .milliseconds(180))
            // 浮動主控台可隨工作區移動，以主控台支援的 Return 送出指令。
            try key("\r", code: 36, window: window)
            try await wait { state.consoleOutput != nil }
            guard state.consoleOutput == expected else { throw SmokeError.consoleOutput }
            if phase == "return-a" {
                stage = "返回啟動選單"
                try click(24, 13, canvas: canvas, window: window)
                try await Task.sleep(for: .milliseconds(150))
                try key("", code: 119, window: window) // End 選取最後的電源項目。
                try key("\r", code: 36, window: window)
                try await Task.sleep(for: .milliseconds(150))
                // 電源面板剛開啟時尚未選取項目，向下移到第一項「關機」。
                try key("", code: 125, window: window)
                try key("\r", code: 36, window: window)
                try await wait { !state.started }
                writeReport(state, error: state.notice)
                return
            }
            try await Task.sleep(for: .milliseconds(160))
            // 畫布由 Metal 呈現，AppKit 的視圖快取不包含獨立圖層。
            guard let png = screenshot(state)?.representation(using: .png, properties: [:])
            else { throw SmokeError.noWindow }
            try png.write(to: root.appending(path: "\(phase).png"))
        } catch {
            failure = "\(stage)時發生錯誤，\(error.localizedDescription)"
            try? screenshot(state)?.representation(using: .png, properties: [:])?
                .write(to: root.appending(path: "\(phase)-failure.png"))
        }
        writeReport(state, error: failure)
    }

    private func verifyIdleWebViews(state: DesktopWorkspaceState, desktop: LinuxDesktopProcess) async throws {
        func sample(_ name: String, buffers: Int) async throws {
            try await wait { desktop.frameSample().webview_buffers == buffers }
            try JSONEncoder().encode(desktop.frameSample())
                .write(to: root.appending(path: "web-" + name + ".json"), options: .atomic)
        }
        try await sample("active", buffers: 4)
        // 先記錄共用暫存，等兩個視窗都進入靜止狀態後再量一次。
        try await sample("shared", buffers: 3)
        var points = [DesktopFramePoint]()
        for _ in 0..<12 {
            try await Task.sleep(for: .milliseconds(250))
            points.append(DesktopFramePoint(time: ProcessInfo.processInfo.systemUptime, sample: desktop.frameSample()))
        }
        try await sample("idle", buffers: 3)
        try await renderMonitor(desktop: desktop, points: points)
        guard let frame = screenshot(state), let png = frame.representation(using: .png, properties: [:])
        else { throw SmokeError.noWindow }
        try png.write(to: root.appending(path: "web-idle.png"))
        desktop.setDisplayVisible(false)
        defer { desktop.setDisplayVisible(true) }
        try await sample("hidden", buffers: 0)
        desktop.setDisplayVisible(true)
        try await Task.sleep(for: .seconds(3))
        try await sample("restored", buffers: 3)
    }

    private func verifyProcessViews(state: DesktopWorkspaceState, window: NSWindow, canvas: DesktopCanvas) async throws {
        guard window.makeFirstResponder(canvas) else { throw SmokeError.event }
        try key("", code: 53, modifiers: [.control, .shift], window: window)
        try await Task.sleep(for: .milliseconds(800))
        try key("", code: 126, modifiers: [.control, .command], window: window)
        try await Task.sleep(for: .seconds(2))
        var strips: [Data] = []
        for name in ["resources", "time", "faults", "restored"] {
            if !strips.isEmpty {
                try key("", code: 97, modifiers: .shift, window: window)
                try await Task.sleep(for: .milliseconds(550))
            }
            guard let frame = screenshot(state),
                  let png = frame.representation(using: .png, properties: [:]) else { throw SmokeError.noWindow }
            try png.write(to: root.appending(path: "process-" + name + ".png"))
            // 比較表頭，排除每輪變動的 CPU 和時間讀值。
            guard let header = frame.cgImage?.cropping(to: CGRect(x: 280, y: 107, width: 930, height: 45)),
                  let data = NSBitmapImageRep(cgImage: header).representation(using: .png, properties: [:])
            else { throw SmokeError.event }
            strips.append(data)
        }
        guard Set(strips.prefix(3)).count == 3, strips.first == strips.last else { throw SmokeError.event }
    }

    private func verifyFileCriteria(state: DesktopWorkspaceState, window: NSWindow, canvas: DesktopCanvas, stage: inout String, refine: Bool) async throws {
        guard window.makeFirstResponder(canvas), let guest = state.current?.installation.guestRoot else { throw SmokeError.event }
        let home = guest.appending(path: "home/agenticos")
        try FileManager.default.createDirectory(at: home, withIntermediateDirectories: true)
        for file in ["進貨紀錄.csv","庫存清單.csv","讀我.txt"] {
            try Data("項目,數量\n鉛筆,24\n".utf8).write(to: home.appending(path: file), options: .withoutOverwriting)
        }
        func capture(_ name: String) async throws -> Data {
            try await Task.sleep(for: .milliseconds(650))
            guard let image = screenshot(state), let png = image.representation(using: .png, properties: [:]),
                  let area = image.cgImage?.cropping(to: refine ? CGRect(x: 301, y: 517, width: 110, height: 24) :
                                                        CGRect(x: 122, y: 210, width: 980, height: 116)),
                  let strip = NSBitmapImageRep(cgImage: area).representation(using: .png, properties: [:])
            else { throw SmokeError.noWindow }
            try png.write(to: root.appending(path: "files-" + name + ".png"))
            return strip
        }
        stage = "開啟檔案條件搜尋"
        try key("", code: 101, window: window)
        state.post(71, "zh-TW")
        state.post(64, "desktop")
        try await Task.sleep(for: .seconds(1))
        try click(560, 681, canvas: canvas, window: window)
        try await Task.sleep(for: .seconds(2))
        try key("f", code: 3, modifiers: .command, window: window)
        try await Task.sleep(for: .milliseconds(600))
        // 固定 1280 × 720 桌面中，檔案視窗置中，內容區由標題列及工具列下方開始。
        let left: CGFloat = 107, top: CGFloat = 153
        func tap(_ x: CGFloat, _ y: CGFloat) async throws {
            try click(left+x, top+y, canvas: canvas, window: window)
            try await Task.sleep(for: .milliseconds(320))
        }
        try await tap(882, 177)
        state.post(86, "ext:csv")
        try await Task.sleep(for: .milliseconds(400))
        if refine {
            // 此階段只改變勾選。以底欄同一區域比對四次結果，避免輸入游標或桌面時鐘影響。
            stage = "依副檔名勾選"
            try await tap(76, 265)
            let initial = try await capture("replace")
            func adjust(_ query: String, _ action: Int, _ name: String) async throws -> Data {
                try key("f", code: 3, modifiers: .command, window: window)
                try await Task.sleep(for: .milliseconds(420))
                try await tap(882, 177)
                state.post(86, query)
                try await Task.sleep(for: .milliseconds(400))
                if action == 1 { _ = try await capture("refine") }
                try await tap(76 + CGFloat(action) * 124, 265)
                return try await capture(name)
            }
            stage = "加選文字檔"
            let added = try await adjust("glob:讀我.txt", 1, "add")
            stage = "取消勾選一份報表"
            let removed = try await adjust("glob:report.csv", 2, "remove")
            stage = "只保留 CSV"
            let kept = try await adjust("ext:csv", 3, "keep")
            stage = "比對四次勾選的狀態列"
            guard initial != added, removed == initial, kept != removed, kept != added else { throw SmokeError.event }
            for file in ["進貨紀錄.csv","庫存清單.csv","讀我.txt"] {
                let contents = try Data(contentsOf: home.appending(path: file))
                guard contents == Data("項目,數量\n鉛筆,24\n".utf8) else { throw SmokeError.event }
            }
            return
        }
        try await tap(930, 32)
        try await tap(1026, 32)
        try await tap(1026, 32)
        stage = "切換擁有者與群組條件"
        let before = try await capture("ownership")
        try await tap(318, 130)
        let mine = try await capture("mine")
        try await tap(439, 130)
        let other = try await capture("others")
        guard before != mine && mine != other else { throw SmokeError.event }
        try await tap(318, 130)
        try await tap(562, 130)
        let both = try await capture("group")
        guard both != mine else { throw SmokeError.event }
        stage = "套用檔案歸屬搜尋"
        try await tap(190, 130)
        try await Task.sleep(for: .seconds(1))
        let results = try await capture("matches")
        guard results != both else { throw SmokeError.event }
    }

    private func verifyFileTabPins(state: DesktopWorkspaceState, window: NSWindow, canvas: DesktopCanvas, stage: inout String) async throws {
        guard window.makeFirstResponder(canvas) else { throw SmokeError.event }
        func capture(_ name: String) async throws -> NSBitmapImageRep {
            try await Task.sleep(for: .milliseconds(600))
            guard let image = screenshot(state), let png = image.representation(using: .png, properties: [:]) else {
                throw SmokeError.noWindow
            }
            try png.write(to: root.appending(path: "files-" + name + ".png"))
            return image
        }
        // 排除時鐘、桌布及內容區，只比較分頁列的選中底色與圖示。
        func changed(_ a: NSBitmapImageRep, _ b: NSBitmapImageRep) -> Bool {
            var n = 0
            for y in stride(from: a.pixelsHigh / 8, to: a.pixelsHigh / 5, by: 2) {
                for x in stride(from: a.pixelsWide / 4, to: a.pixelsWide * 3 / 4, by: 2) {
                    if a.colorAt(x: x, y: y) != b.colorAt(x: x, y: y) { n += 1 }
                    if n > 24 { return true }
                }
            }
            return false
        }
        stage = "開啟檔案管理員"
        try key("", code: 101, window: window)
        state.post(71, "zh-TW")
        state.post(64, "desktop")
        try await Task.sleep(for: .seconds(1))
        try click(560, 681, canvas: canvas, window: window)
        try await Task.sleep(for: .seconds(1))
        let initial = try await capture("initial")
        stage = "新增分頁"
        try key("t", code: 17, modifiers: .control, window: window)
        let opened = try await capture("opened")
        guard changed(initial, opened) else { throw SmokeError.event }
        stage = "釘選新分頁"
        try key("p", code: 35, modifiers: [.control, .shift], window: window)
        let pin = try await capture("pinned")
        guard changed(opened, pin) else { throw SmokeError.event }
        stage = "核對釘選分頁的關閉保護"
        try key("w", code: 13, modifiers: .control, window: window)
        let kept = try await capture("kept")
        guard !changed(pin, kept) else { throw SmokeError.event }
        try key("", code: 109, modifiers: [.control, .shift], window: window)
        _ = try await capture("menu")
        try key("", code: 53, window: window)
        try await Task.sleep(for: .milliseconds(300))
        stage = "取消釘選並關閉"
        try key("p", code: 35, modifiers: [.control, .shift], window: window)
        let unpinned = try await capture("unpinned")
        guard changed(kept, unpinned) else { throw SmokeError.event }
        try key("w", code: 13, modifiers: .control, window: window)
        let closed = try await capture("closed")
        guard changed(unpinned, closed) else { throw SmokeError.event }
    }

    private func verifyWorkspaceOrder(state: DesktopWorkspaceState, window: NSWindow, canvas: DesktopCanvas, stage: inout String) async throws {
        struct WorkspaceList: Decodable {
            struct Workspace: Decodable {
                struct Item: Decodable { let id: String }
                let windows: [Item]
                let name: String?
            }
            let current: Int
            let revision: String
            let order: String
            let desktops: [Workspace]
        }
        guard let desktop = state.linuxDesktop, window.makeFirstResponder(canvas),
              await desktop.agentTools.workspaceDefinitions() != nil else { throw SmokeError.event }
        func capture(_ name: String) async throws -> WorkspaceList {
            try await Task.sleep(for: .milliseconds(500))
            guard let image = screenshot(state), let png = image.representation(using: .png, properties: [:]) else {
                throw SmokeError.noWindow
            }
            try png.write(to: root.appending(path: name + ".png"))
            guard let raw = await desktop.agentTools.call("desktop_workspaces", arguments: "{}") else { throw SmokeError.event }
            let data = Data(raw.utf8)
            try data.write(to: root.appending(path: name + ".json"))
            return try JSONDecoder().decode(WorkspaceList.self, from: data)
        }
        try key("", code: 101, window: window)
        try await Task.sleep(for: .milliseconds(350))
        for id in ["clock", "calculator"] {
            stage = "建立背景桌面 " + id
            let args = #"{"id":"\#(id)","target":"new"}"#
            guard let raw = await desktop.agentTools.call("desktop_open_background", arguments: args),
                  !raw.contains(#""error""#) else { throw SmokeError.event }
        }
        stage = "顯示虛擬桌面選單"
        try key("g", code: 5, modifiers: [.control, .command], window: window)
        let initial = try await capture("initial")
        let ids = initial.order.split(separator: ",")
        guard ids.count == 3, initial.current == 1 else { throw SmokeError.event }
        stage = "為背景桌面輸入名稱"
        try key("", code: 125, window: window)
        try key("", code: 120, window: window)
        try await Task.sleep(for: .milliseconds(250))
        for character in "studio" {
            guard let code = Self.macKeys[character] else { throw SmokeError.event }
            try key(String(character), code: code, window: window)
        }
        _ = try await capture("editing")
        try key("\r", code: 36, window: window)
        let named = try await capture("named")
        guard named.current == initial.current, named.order == initial.order, named.revision != initial.revision,
              named.desktops[1].name == "studio", named.desktops[1].windows.contains(where: { $0.id == "clock" })
        else { throw SmokeError.event }
        stage = "取消改名並確認選取位置"
        try key("", code: 120, window: window)
        try key("x", code: 7, window: window)
        try key("", code: 53, window: window)
        let cancelled = try await capture("cancelled")
        guard cancelled.revision == named.revision, cancelled.desktops[1].name == "studio" else { throw SmokeError.event }
        try key("", code: 126, window: window)
        stage = "移動前景桌面"
        try key("", code: 125, modifiers: [.shift], window: window)
        let moved = try await capture("moved")
        guard moved.current == 2, moved.order.split(separator: ",") == [ids[1],ids[0],ids[2]],
              moved.desktops[0].name == "studio", moved.desktops[1].name == nil,
              moved.desktops[0].windows.contains(where: { $0.id == "clock" }),
              moved.desktops[1].windows.map(\.id) == initial.desktops[0].windows.map(\.id) else { throw SmokeError.event }
        stage = "調整背景順序並切換"
        try key("", code: 125, window: window)
        try key("", code: 126, modifiers: [.shift], window: window)
        let background = try await capture("background")
        guard background.current == 3, background.order.split(separator: ",") == [ids[1],ids[2],ids[0]] else {
            throw SmokeError.event
        }
        try key("\r", code: 36, window: window)
        let switched = try await capture("switched")
        guard switched.current == 2, switched.order == background.order,
              switched.revision == background.revision, switched.desktops[0].name == "studio",
              switched.desktops[1].windows.contains(where: { $0.id == "calculator" }) else { throw SmokeError.event }
    }

    private func verifyWindowSwap(state: DesktopWorkspaceState, window: NSWindow, canvas: DesktopCanvas) async throws {
        guard let desktop = state.linuxDesktop else { throw SmokeError.noWindow }
        func capture(_ name: String) async throws -> NSBitmapImageRep {
            try await Task.sleep(for: .milliseconds(600))
            guard let frame = screenshot(state),
                  let png = frame.representation(using: .png, properties: [:]) else { throw SmokeError.noWindow }
            try png.write(to: root.appending(path: "swap-" + name + ".png"))
            return frame
        }
        guard window.makeFirstResponder(canvas) else { throw SmokeError.event }
        let idle = desktop.frameSample().webview_buffers ?? 0
        guard desktop.send(["app-library", 76, "office.calendar", "zh-TW"]) else { throw SmokeError.event }
        try await wait { (desktop.frameSample().webview_buffers ?? 0) >= idle + 2 }
        try key("", code: 124, modifiers: [.control, .command], window: window)
        try await Task.sleep(for: .milliseconds(300))
        try key("", code: 101, window: window)
        try await Task.sleep(for: .milliseconds(300))
        try key("", code: 123, modifiers: [.control, .command], window: window)
        let before = try await capture("before")
        try key("x", code: 7, modifiers: [.control, .command], window: window)
        _ = try await capture("picker")
        try key("", code: 36, window: window)
        let after = try await capture("after")
        try key("", code: 126, modifiers: [.control, .command], window: window)
        let maximized = try await capture("maximized")
        try key("z", code: 6, modifiers: [.control, .command], window: window)
        let tiled = try await capture("tiled")
        try key("z", code: 6, modifiers: [.control, .command], window: window)
        let restored = try await capture("undo")
        try key("y", code: 16, modifiers: [.control, .command], window: window)
        let redone = try await capture("redo")
        try key("z", code: 6, modifiers: [.control, .command, .shift], window: window)
        let again = try await capture("redo-maximized")
        // 比對左右兩側內部的顏色，略過標題、陰影、分隔線及游標。
        func sample(_ image: NSBitmapImageRep, _ side: Int) throws -> [CGFloat] {
            var values = [CGFloat]()
            for y in 3...7 {
                for x in 2...7 {
                    guard let c = image.colorAt(x: (side * 10 + x) * image.pixelsWide / 20,
                                                y: y * image.pixelsHigh / 10)?.usingColorSpace(.deviceRGB)
                    else { throw SmokeError.event }
                    values += [c.redComponent, c.greenComponent, c.blueComponent]
                }
            }
            return values
        }
        for side in 0...1 {
            let old = try sample(before, side)
            let same = try sample(after, side)
            let other = try sample(after, 1 - side)
            let distance = { (a: [CGFloat]) in zip(old, a).reduce(CGFloat.zero) { $0 + abs($1.0 - $1.1) } }
            let undo = try sample(restored, side)
            guard distance(other) < distance(same), distance(undo) < distance(same) else { throw SmokeError.event }
            let mismatch = { (a: [CGFloat], b: [CGFloat]) in zip(a, b).reduce(CGFloat.zero) { $0 + abs($1.0 - $1.1) } }
            let full = try sample(maximized, side)
            guard try mismatch(same, sample(tiled, side)) < distance(same) / 4,
                  try mismatch(same, sample(redone, side)) < distance(same) / 4,
                  try mismatch(full, sample(again, side)) < distance(same) / 4,
                  side != 0 || mismatch(full, same) > distance(same) / 2 else { throw SmokeError.event }
        }
    }

    private func captureMonitor(desktop: LinuxDesktopProcess, window: NSWindow) async throws {
        let counter = desktop.frameCounter
        try await renderMonitor(desktop: desktop, points: counter.points)
        try key("f", code: 3, modifiers: [.control, .option, .shift], window: window)
        try await wait { !counter.visible && counter.points.isEmpty }
    }

    private func renderMonitor(desktop: LinuxDesktopProcess, points: [DesktopFramePoint]) async throws {
        let result = await desktop.agentTools.call(AppleDisplayTools.read, arguments: "{}")
        guard let result else { throw SmokeError.event }
        try Data(result.utf8).write(to: root.appending(path: "display-chat.json"), options: .atomic)
        let panel = DesktopFramePanel(points: points)
            .environment(\.locale, Locale(identifier: "zh-Hant")).padding().background(Color.white)
        let renderer = ImageRenderer(content: panel)
        renderer.scale = 2
        guard let image = renderer.cgImage,
              let png = NSBitmapImageRep(cgImage: image).representation(using: .png, properties: [:]) else {
            throw SmokeError.noWindow
        }
        try png.write(to: root.appending(path: "display-monitor.png"), options: .atomic)
    }

    private func verifyDisplayMonitor(state: DesktopWorkspaceState, window: NSWindow) async throws {
        guard let desktop = state.linuxDesktop else { throw SmokeError.noWindow }
        let counter = desktop.frameCounter
        let guestOnly = phase == "web-visibility-a"
        func advanced(_ current: DesktopFrameSample, since last: DesktopFrameSample) -> Bool {
            guestOnly ? current.published > last.published : current.presented > last.presented
        }
        try await wait {
            let sample = desktop.frameSample()
            return (guestOnly ? sample.published : sample.presented) > 0
        }
        // 小桌面即使最大化也達不到 GPU 比對門檻，改用快照緩衝區驗證釋放與重新配置。
        let mode = desktop.displayMode
        let expectsGPU = mode.width * mode.height >= WebSnapshotUsage.minimumMetalPixels
        func snapshotsReady(_ sample: DesktopFrameSample, after count: UInt64) -> Bool {
            (sample.webview_buffers ?? 0) >= 2 && (!expectsGPU || (sample.webview_metal_frames ?? 0) > count)
        }
        func verifyGuestWindows() async throws {
            // 客體顯示與遮蔽依據 WebView 通知，不依賴主機螢幕是否正在上屏。
            try key("d", code: 2, modifiers: [.control, .command], window: window)
            try await wait { counter.displayVisible && desktop.frameSample().webview_buffers == 0 }
            let hidden = desktop.frameSample()
            try JSONEncoder().encode(hidden).write(to: root.appending(path: "guest-hidden.json"), options: .atomic)
            try key("d", code: 2, modifiers: [.control, .command], window: window)
            try await wait { snapshotsReady(desktop.frameSample(), after: hidden.webview_metal_frames ?? 0) }
            let restored = desktop.frameSample()
            try JSONEncoder().encode(restored)
                .write(to: root.appending(path: "guest-restored.json"), options: .atomic)
            // 靠左排列會預留 Dock 空間，讓日曆內容完整落在最大化天氣視窗的不透明範圍內。
            try key("", code: 123, modifiers: [.control, .command], window: window)
            try await wait { advanced(desktop.frameSample(), since: restored) }
            guard desktop.send(["app-library", 76, "utilities.weather", "zh-TW"]) else { throw SmokeError.event }
            try await wait { desktop.frameSample().webview_buffers == 4 }
            let both = desktop.frameSample()
            try JSONEncoder().encode(both).write(to: root.appending(path: "guest-both.json"), options: .atomic)
            try key("", code: 126, modifiers: [.control, .command], window: window)
            try await wait {
                let current = desktop.frameSample()
                return current.webview_buffers == 2 && snapshotsReady(current, after: both.webview_metal_frames ?? 0)
            }
            try JSONEncoder().encode(desktop.frameSample())
                .write(to: root.appending(path: "guest-covered.json"), options: .atomic)
            try key("", code: 125, modifiers: [.control, .command], window: window)
            try await wait { desktop.frameSample().webview_buffers == 4 }
            try JSONEncoder().encode(desktop.frameSample())
                .write(to: root.appending(path: "guest-uncovered.json"), options: .atomic)
        }
        let idleBuffers = desktop.frameSample().webview_buffers ?? 0
        guard desktop.send(["app-library", 76, "office.calendar", "zh-TW"]) else { throw SmokeError.event }
        try await wait { (desktop.frameSample().webview_buffers ?? 0) >= idleBuffers + 2 }
        let initial = desktop.frameSample()
        try key("", code: 126, modifiers: [.control, .command], window: window)
        try await wait {
            let current = desktop.frameSample()
            return advanced(current, since: initial) && snapshotsReady(current, after: 0)
        }
        if guestOnly && ProcessInfo.processInfo.environment["AGENTICOS_CHECK_PANEL_WRITES"] == "1" {
            // 僅以客體畫格、實際的主機計數與浮窗繪製結果驗證，不要求螢幕正在上屏。
            try JSONEncoder().encode(desktop.frameSample())
                .write(to: root.appending(path: "display-active.json"), options: .atomic)
            try await wait { FileManager.default.fileExists(atPath: root.appending(path: "queried").path) }
            try key("f", code: 3, modifiers: [.control, .option, .shift], window: window)
            try await wait { counter.visible && counter.points.count >= 4 }
            try await captureMonitor(desktop: desktop, window: window)
        }
        if guestOnly {
            try await verifyGuestWindows()
            try await verifyHiddenLayout(video: desktop.video)
            return
        }
        // 由外部腳本在浮窗關閉時呼叫 CLI 及同一條 MCP 連線。
        try JSONEncoder().encode(desktop.frameSample())
            .write(to: root.appending(path: "display-active.json"), options: .atomic)
        try await wait { FileManager.default.fileExists(atPath: root.appending(path: "queried").path) }
        guard !counter.visible, counter.points.isEmpty else { throw SmokeError.event }
        // 短暫切走後恢復，等原本的縮減期限過去，確認取消的工作不會縮小可見畫面。
        let active = desktop.frameSample()
        guard let trims = active.drawable_trims else { throw SmokeError.event }
        window.orderOut(nil)
        try await wait { !counter.displayVisible }
        try await Task.sleep(for: .milliseconds(100))
        window.makeKeyAndOrderFront(nil)
        try await wait { counter.displayVisible }
        try await Task.sleep(for: .milliseconds(1050))
        let quick = desktop.frameSample()
        guard quick.drawable_trims == trims, quick.drawable_width == active.drawable_width,
              quick.drawable_height == active.drawable_height else { throw SmokeError.event }
        window.orderOut(nil)
        try await wait {
            let current = desktop.frameSample()
            return !counter.displayVisible && current.webview_buffers == 0 && current.drawable_trims == trims + 1
        }
        let hidden = desktop.frameSample()
        try JSONEncoder().encode(hidden)
            .write(to: root.appending(path: "display-hidden.json"), options: .atomic)
        try await wait { FileManager.default.fileExists(atPath: root.appending(path: "queried-hidden").path) }
        let conversions = desktop.frameSample().webview_metal_frames ?? 0
        window.makeKeyAndOrderFront(nil)
        try await wait {
            let current = desktop.frameSample()
            return counter.displayVisible &&
                current.drawable_width == active.drawable_width && current.drawable_height == active.drawable_height &&
                snapshotsReady(current, after: conversions)
        }
        // 重畫同一序號不會增加上屏計數。改變日曆尺寸，確認新內容確實上屏後再還原。
        let lastPresentation = desktop.frameSample().presented
        try key("", code: 125, modifiers: [.control, .command], window: window)
        try await wait { desktop.frameSample().presented > lastPresentation }
        let resized = desktop.frameSample()
        try key("", code: 126, modifiers: [.control, .command], window: window)
        try await wait {
            let current = desktop.frameSample()
            return current.presented > resized.presented &&
                snapshotsReady(current, after: resized.webview_metal_frames ?? 0)
        }
        try key("f", code: 3, modifiers: [.control, .option, .shift], window: window)
        try await wait { counter.visible && !counter.points.isEmpty }
        try await wait { counter.points.count >= 4 }
        // 靜止時取樣可為零。觸發真實桌面重畫，讓浮窗與對話測試都能核對 GPU 時間。
        let before = desktop.frameSample().presented
        try key("", code: 125, modifiers: [.control, .command], window: window)
        try await wait { desktop.frameSample().presented > before }
        let changed = desktop.frameSample()
        try key("", code: 126, modifiers: [.control, .command], window: window)
        try await wait {
            let current = desktop.frameSample()
            return current.presented > changed.presented &&
                snapshotsReady(current, after: changed.webview_metal_frames ?? 0)
        }
        try await wait {
            guard let sample = counter.points.last?.sample else { return false }
            return sample.presented > before && (sample.gpu_samples_1s ?? 0) > 0 &&
                (!expectsGPU || (sample.webview_gpu_samples_1s ?? 0) > 0)
        }
        try await captureMonitor(desktop: desktop, window: window)
        if ProcessInfo.processInfo.environment["AGENTICOS_CHECK_GUEST_VISIBILITY"] == "1" {
            try await verifyGuestWindows()
        }
        try await verifyHiddenLayout(video: desktop.video)
    }

    private func verifyHiddenLayout(video: AppleMetalFrames) async throws {
        // 隔離測試圖層，不改變使用者視窗大小，也不向客體佇列取畫格。
        let layer = CAMetalLayer()
        layer.device = video.device
        let renderer = AppleDesktopPresenter(video: video, layer: layer, canPresent: { false }, firstFrame: { _ in })
        func layout(_ width: Int) {
            renderer.layout(in: CGRect(x: 0, y: 0, width: width, height: width * 9 / 16),
                            scale: 1, fillsScreen: false)
        }
        layout(640)
        renderer.resume()
        guard renderer.drawableSize == CGSize(width: 640, height: 360) else { throw SmokeError.event }
        layout(800)
        renderer.suspend()
        renderer.suspend()
        try await wait { renderer.drawableTrims == 1 }
        layout(960)
        try await Task.sleep(for: .milliseconds(200))
        guard renderer.drawableSize == CGSize(width: 1, height: 1) else { throw SmokeError.event }
        renderer.resume()
        guard renderer.drawableSize == CGSize(width: 960, height: 540) else { throw SmokeError.event }
    }

    private func verifyDesktopFolder(state: DesktopWorkspaceState) async throws {
        guard let guest = state.current?.installation.guestRoot else { throw SmokeError.noWindow }
        let folder = guest.appending(path: "home/agenticos/Desktop", directoryHint: .isDirectory)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        state.post(64, "desktop")
        try await Task.sleep(for: .seconds(2))
        if phase == "themes-a" { try await requireWallpaperMotion(state) }

        func hasChanged(from first: NSBitmapImageRep) -> Bool {
            guard let current = screenshot(state),
                  current.pixelsWide == first.pixelsWide, current.pixelsHigh == first.pixelsHigh else { return false }
            var changed = 0
            for y in stride(from: first.pixelsHigh / 3, to: first.pixelsHigh * 2 / 3, by: 4) {
                for x in stride(from: first.pixelsWide / 15, to: first.pixelsWide / 4, by: 4) {
                    if first.colorAt(x: x, y: y) != current.colorAt(x: x, y: y) { changed += 1 }
                }
            }
            return changed > 40
        }

        var empty: NSBitmapImageRep?
        try await wait {
            empty = screenshot(state)
            return empty != nil
        }
        guard let initial = empty else { throw SmokeError.noWindow }
        try initial.representation(using: .png, properties: [:])?.write(to: root.appending(path: "desktop-empty.png"))
        let file = folder.appending(path: "工作摘要.txt")
        try "桌面資料夾 Smoke\n".write(to: file, atomically: true, encoding: .utf8)
        try await wait { hasChanged(from: initial) }
        guard let populated = screenshot(state) else { throw SmokeError.noWindow }
        try populated.representation(using: .png, properties: [:])?.write(to: root.appending(path: "desktop-folder.png"))
        try FileManager.default.removeItem(at: file)
        try await wait { hasChanged(from: populated) }
    }

    private func verifyDailyWorkspace(canvas: DesktopCanvas, state: DesktopWorkspaceState, window: NSWindow) async throws {
        guard let guest = state.current?.installation.guestRoot else { throw SmokeError.noWindow }
        try await wait { state.linuxDesktop != nil && screenshot(state) != nil }
        state.post(71, "zh-TW")
        func pages(in view: NSView) -> [WKWebView] {
            if let web = view as? WKWebView, web.url?.scheme == "agentic-app" { return [web] }
            return view.subviews.flatMap { pages(in: $0) }
        }
        func waitFor(_ expression: String, _ label: String, excluding background: WKWebView? = nil) async throws -> WKWebView {
            var diagnostic = ""
            for _ in 0..<180 {
                for web in NSApp.windows.compactMap(\.contentView).flatMap({ pages(in: $0) }) where web !== background {
                    if (try? await web.evaluateJavaScript(expression)) as? Bool == true { return web }
                    diagnostic = (try? await web.evaluateJavaScript("JSON.stringify([innerWidth, document.documentElement.scrollWidth, document.querySelector('#metrics')?.getBoundingClientRect().top, document.querySelector('#days')?.getBoundingClientRect().bottom]) + document.body.innerText.slice(0, 240)")) as? String ?? ""
                }
                try await Task.sleep(for: .milliseconds(200))
            }
            throw SmokeError.wallpaper(label + "：" + diagnostic)
        }
        func capture(_ web: WKWebView, _ name: String) async throws {
            let image = try await web.takeSnapshot(configuration: nil)
            guard let tiff = image.tiffRepresentation, let bitmap = NSBitmapImageRep(data: tiff),
                  let data = bitmap.representation(using: .png, properties: [:]) else { throw SmokeError.noWindow }
            try data.write(to: root.appending(path: name + ".png"))
        }
        func verifyTableSave(_ web: WKWebView) async throws {
            for (button, ext) in [("export","tsv"),("save","json")] {
                _ = try await web.evaluateJavaScript("document.getElementById('\(button)').click()")
                try await Task.sleep(for: .seconds(2))
                if let image = screenshot(state) {
                    try image.representation(using: .png, properties: [:])?.write(to: root.appending(path: "picker-\(ext).png"))
                }
                // 上面直接呼叫網頁按鈕，補上實際點擊桌面時 mouseDown 會取得的鍵盤焦點。
                guard window.makeFirstResponder(canvas) else { throw SmokeError.event }
                try key("\r", code: 36, window: window)
                _ = try await waitFor("document.getElementById('status')?.textContent.includes('.\(ext)')",
                                      "驗證表單另存 \(ext)")
            }
        }
        func launch(_ id: String) throws {
            guard state.linuxDesktop?.send(["app-library",76,id,"zh-TW"]) == true else { throw SmokeError.event }
        }

        // 選檔器按名稱排序，測試以 End 選取最後一筆。只在本次隔離環境建立樣本。
        func pickerSample(_ filename: String, contents: String) throws -> URL {
            let home = guest.appending(path: "home/agenticos").resolvingSymlinksInPath()
            guard home.path.hasPrefix(root.resolvingSymlinksInPath().path + "/") else { throw SmokeError.event }
            let source = home.appending(path: "zz-" + filename)
            try Data(contents.utf8).write(to: source, options: .withoutOverwriting)
            return source
        }

        // 各情境分開編譯，避免建立跨越所有應用程式等待點的單一非同步函式。
        func checkDirectorySpace() async throws {
            let id = "development.agent-workflows"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let web = try await waitFor("!!document.querySelector('[data-name=directory-space]')", "等待資料夾空間範本")
            _ = try await web.evaluateJavaScript("""
                (() => {
                    document.querySelector('[data-name=directory-space]').click()
                    const path = document.querySelector('#arg-path')
                    path.value = '/etc/agenticos'
                    path.dispatchEvent(new Event('input', {bubbles:true}))
                    document.querySelector('#run').click()
                })()
                """)
            _ = try await waitFor("!!document.querySelector('.directory-space summary')", "等候資料夾用量")
            guard try await web.evaluateJavaScript("""
                (() => {
                    const view = document.querySelector('.directory-space')
                    const group = view.querySelector('select')
                    for(const field of ['period','range','kind']) {
                        group.value = field
                        group.dispatchEvent(new Event('change'))
                        if(group.value !== field || !view.querySelector('.file bdi')) return false
                    }
                    view.querySelector('summary').click()
                    return view.querySelector('details').open && view.querySelectorAll('dd').length===4
                })()
                """) as? Bool == true else { throw SmokeError.event }
            try await capture(web, "directory-space")
        }

        func checkContextCompare() async throws {
            let id = "development.agent-workflows"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let web = try await waitFor("!!document.querySelector('[data-name=context-review]')", "等待對話容量範本")
            _ = try await web.evaluateJavaScript("""
                (() => {
                    document.querySelector('[data-name=context-review]').click()
                    document.querySelector('#sample').click()
                    document.querySelector('#run').click()
                })()
                """)
            _ = try await waitFor("!!document.querySelector('.context-report tbody tr')", "等候對話容量比較")
            guard try await web.evaluateJavaScript("""
                (() => {
                    const rows = document.querySelectorAll('.context-report tbody tr')
                    return rows.length>=3 && document.querySelector('.context-report [data-plan=ready]')!==null &&
                        document.querySelector('.context-report [data-plan=fits]')!==null &&
                        !document.querySelector('#output').textContent.includes('早期紀錄')
                })()
                """) as? Bool == true else { throw SmokeError.event }
            try await capture(web, "context-compare")
        }

        func checkSceneIdle() async throws {
            // 只比對模型三個面的取樣點，略過桌布、時鐘與其他桌面元件。
            func model(_ frame: NSBitmapImageRep?) -> Set<Int> {
                guard let frame else { return [] }
                var pixels = Set<Int>()
                for y in stride(from: frame.pixelsHigh / 4, to: 3 * frame.pixelsHigh / 4, by: 6) {
                    for x in stride(from: frame.pixelsWide / 4, to: 3 * frame.pixelsWide / 4, by: 6) {
                        guard let color = frame.colorAt(x: x, y: y)?.usingColorSpace(.sRGB) else { continue }
                        let r = color.redComponent, g = color.greenComponent, b = color.blueComponent
                        if (abs(r-0.40) < 0.04 && abs(g-0.74) < 0.04 && abs(b-0.97) < 0.04) ||
                           (abs(r-0.20) < 0.04 && abs(g-0.56) < 0.04 && abs(b-0.83) < 0.04) ||
                           (abs(r-0.15) < 0.04 && abs(g-0.35) < 0.04 && abs(b-0.72) < 0.04) {
                            pixels.insert(y * frame.pixelsWide + x)
                        }
                    }
                }
                return pixels
            }
            func captureModel(_ name: String) throws -> Set<Int> {
                guard let frame = screenshot(state), let png = frame.representation(using: .png, properties: [:])
                else { throw SmokeError.noWindow }
                try png.write(to: root.appending(path: "scene-" + name + ".png"))
                return model(frame)
            }
            guard window.makeFirstResponder(canvas),
                  state.linuxDesktop?.send(["app-library", 73, "system.solid", "zh-TW"]) == true
            else { throw SmokeError.event }
            try launch("system.solid")
            try await wait { model(screenshot(state)).count > 200 }
            let before = try captureModel("before")
            try await Task.sleep(for: .seconds(3))
            guard try captureModel("idle") == before else { throw SmokeError.event }
            try key("", code: 124, window: window)
            try await wait {
                let turned = model(screenshot(state))
                return turned.count > 200 && turned.symmetricDifference(before).count > 30
            }
            _ = try captureModel("turned")
            try key("", code: 123, window: window)
            try await wait { model(screenshot(state)) == before }
            guard try captureModel("restored") == before else { throw SmokeError.event }
        }

        func checkAppOrMahjong() async throws {
            let generic = phase == "app-preview-a"
            let id = generic ? ProcessInfo.processInfo.environment["AGENTICOS_SMOKE_APP_ID"] ?? "" : "games.mahjong"
            guard !id.isEmpty, let desktop = state.linuxDesktop else { throw SmokeError.event }
            // 透過正式匯入、安裝及啟動訊框連續送出，保留發行套件與客體的原始檔案。
            let environment = ProcessInfo.processInfo.environment
            if let path = environment["AGENTICOS_SMOKE_PACKAGE_PATH"] {
                guard let digest = environment["AGENTICOS_SMOKE_PACKAGE_SHA256"], path.hasPrefix("/") else {
                    throw SmokeError.package("缺少套件檔案或檢查摘要。")
                }
                // 預檢、匯入、比對客體套件庫均以同一份內容為準，無需複製到暫存目錄。
                let raw = try LinuxDesktopProcess.readPackage(URL(filePath: path), expectedSHA256: digest)
                guard desktop.send(["app-library", 15, raw, "zh-TW"]) else { throw SmokeError.package("無法送出套件匯入指令。") }
            }
            guard desktop.send(["app-library", 73, id, "zh-TW"]) else { throw SmokeError.package("無法送出安裝指令。") }
            try launch(id)
            if generic {
                let web = try await waitFor("""
                    document.readyState === 'complete' && innerWidth > 0 && innerHeight > 0 &&
                    !!document.body && (document.body.childElementCount > 0 || document.body.innerText.trim().length > 0)
                    """, "等候 \(id) 顯示網頁")
                try await capture(web, "app-preview")
                return
            }
            let web = try await waitFor("!!document.querySelector('[data-do=start]')", "開啟麻將")
            if phase == "mahjong-preview-a" {
                // 只取預覽，不強制改寫 WebKit 的可見狀態或觸發遊戲輸入。
                _ = try await waitFor("""
                    (() => {
                        const r = document.querySelector('#mj')?.getBoundingClientRect()
                        return r && r.width>0 && r.height>0 && r.left>=-0.5 && r.top>=-0.5 &&
                            Math.abs(2*r.left+r.width-innerWidth)<1 && Math.abs(2*r.top+r.height-innerHeight)<1 &&
                            (Math.abs(r.width-innerWidth)<1 || Math.abs(r.height-innerHeight)<1)
                    })()
                    """, "檢查麻將首頁預覽範圍")
                try await capture(web, "mahjong-preview")
                try await captureMahjongPanel(state)
                return
            }
            // 牌桌會在 WebKit 遮蔽時停止收取輸入，先確定測試視窗在前景。
            let previousLevel = window.level
            defer { window.level = previousLevel }
            window.level = .floating
            window.makeKeyAndOrderFront(nil)
            NSApp.activate(ignoringOtherApps: true)
            _ = try await waitFor("""
                !document.hidden && innerWidth>44 && innerHeight>44 &&
                document.querySelector('[data-do=start]')?.getBoundingClientRect().width>20
                """, "等候麻將視窗顯示")
            _ = try await web.evaluateJavaScript("""
                (() => {
                    let seed = 115
                    Math.random = () => ((seed = (Math.imul(seed,1664525)+1013904223)>>>0)/4294967296)
                    const tap = id => document.querySelector('[data-do='+id+']').click()
                    tap('start'); tap('audio'); tap('tip')
                })()
                """)
            _ = try await waitFor("!!document.querySelector('.coached') && !!document.querySelector('.lesson .why')", "等候教學首張建議")
            _ = try await web.evaluateJavaScript("""
                (() => {
                    window.suggested = document.querySelector('.coached').title
                    window.reason = document.querySelector('.lesson .why').textContent
                    document.querySelector('[data-do=tip]').click()
                })()
                """)
            _ = try await waitFor("""
                !!window.reason && document.querySelector('.lesson .why')?.textContent===window.reason &&
                document.querySelector('[data-do=tip]')?.textContent==='代打' && !!document.querySelector('[data-do=takeOver]')
                """, "核對教學與代打建議")
            try await capture(web, "mahjong-auto")
            _ = try await web.evaluateJavaScript("""
                (() => {
                    document.querySelector('[data-do=explain]').click()
                    const start = performance.now()
                    document.querySelector('.analysis[open]').addEventListener('close',() => { window.readTime = performance.now()-start })
                    new MutationObserver((_, observer) => {
                        const tile = document.querySelector('.river .tile')
                        if(!tile)return
                        observer.disconnect()
                        window.played = tile.title
                        document.querySelector('[data-do=takeOver]').click()
                    }).observe(document.querySelector('#mj'),{subtree:true,childList:true})
                })()
                """)
            // 詳解可能第一次顯示手牌以外的向量牌面，等 WebKit 把新牌面畫入快照。
            try await Task.sleep(for: .milliseconds(250))
            try await capture(web, "mahjong-details")
            try await Task.sleep(for: .seconds(5))
            guard try await web.evaluateJavaScript("!!document.querySelector('.analysis[open]') && !window.played") as? Bool == true
            else { throw SmokeError.event }
            _ = try await web.evaluateJavaScript("document.querySelector('.analysis button').click()")
            _ = try await waitFor("!!window.played", "手動關閉詳解後等候代打出牌")
            guard try await web.evaluateJavaScript("""
                window.played===window.suggested && window.readTime>=5000 &&
                !document.querySelector('.analysis') && document.querySelector('[data-do=tip]').textContent==='教學'
                """) as? Bool == true else { throw SmokeError.event }
            // 只縮短摸打與吃碰的等待。結算與下一局沿用原本的實際計時。
            _ = try await web.evaluateJavaScript("""
                (() => {
                    const later = window.setTimeout.bind(window)
                    window.setTimeout = (fn, ms, ...args) => later(fn, document.querySelector('.overlay') ? ms : 0, ...args)
                    new MutationObserver((_, observer) => {
                        if(!document.querySelector('.countdown'))return
                        window.setTimeout = later
                        window.began = performance.now()
                        observer.disconnect()
                    }).observe(document.querySelector('#mj'),{subtree:true,childList:true})
                    document.querySelector('[data-do=tip]').click()
                })()
                """)
            _ = try await waitFor("!!window.began", "代打進入結算")
            try await capture(web, "mahjong-next")
            _ = try await waitFor("!document.querySelector('.overlay') && !!document.querySelector('[data-do=takeOver]')", "代打續局")
            guard try await web.evaluateJavaScript("performance.now()-window.began>=2800 && performance.now()-window.began<4200") as? Bool == true
            else { throw SmokeError.event }
            _ = try await web.evaluateJavaScript("""
                for (const id of ['takeOver','leave','exit','level4']) document.querySelector('[data-do='+id+']').click()
                """)
            _ = try await waitFor("!!document.querySelector('[data-do=level4].chosen')", "選擇巔峰難度")
            try await capture(web, "mahjong-peak")
            guard try await web.evaluateJavaScript("""
                (() => {
                    document.querySelector('[data-do=start]').click()
                    const tip = document.querySelector('[data-do=tip]')
                    for (const mode of ['提示開','提示關','提示開']) {
                        if (tip.textContent!==mode || document.querySelector('.lesson,[data-do=takeOver],[data-do=explain]')) return false
                        tip.click()
                    }
                    return document.querySelector('.keys').textContent.includes('巔峰') && !!document.querySelector('[data-do=hand0]') &&
                        !document.querySelector('[data-do=atlas]') && !!document.querySelector('[data-do=records]')
                })()
                """) as? Bool == true else { throw SmokeError.event }
        }

        func checkFlowExecution() async throws {
            let id = "development.flow-studio"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let web = try await waitFor("!!document.querySelector('#retryRows')", "開啟流程工作台")
            if phase == "flow-conditions-a" {
                _ = try await web.evaluateJavaScript("""
                    (()=>{const el=id=>document.getElementById(id);
                    el('example').value='trace';el('load').click();el('check').click()})()
                    """)
                _ = try await waitFor("document.querySelector('#steps li:last-child small').textContent.includes('符合條件時')", "預檢條件步驟")
                _ = try await web.evaluateJavaScript("document.getElementById('run').click()")
                _ = try await waitFor("""
                    (()=>{const out=JSON.parse(document.getElementById('json').textContent);
                    return out['首筆單號']==='B' && out['未配對明細'].length===2 &&
                        document.querySelectorAll('#batchTable tbody tr').length===2})()
                    """, "追查首筆未配對明細")
                try await capture(web, "flow-trace")
                _ = try await web.evaluateJavaScript("""
                    (()=>{const el=id=>document.getElementById(id);
                    el('field1').value=el('field0').value;el('field1').dispatchEvent(new Event('input',{bubbles:true}));
                    el('run').click()})()
                    """)
                _ = try await waitFor("""
                    (()=>{const out=JSON.parse(document.getElementById('json').textContent);
                    return out['待核對']===0 && out['未配對明細'].length===0 &&
                        document.querySelector('#steps [data-state=skipped] small').textContent.includes('0 次呼叫') &&
                        document.querySelector('#batchTable').hidden})()
                    """, "核對相符時略過明細查詢")
                try await capture(web, "flow-skipped")
                return
            }
            _ = try await web.evaluateJavaScript("""
                (()=>{const el=id=>document.getElementById(id);
                el('example').value='quotes';el('load').click();
                const rate=el('shared-0');rate.value='8';rate.dispatchEvent(new Event('input',{bubbles:true}));
                el('check').click()})()
                """)
            _ = try await waitFor("document.querySelector('#steps li:last-child summary').textContent.includes('共用設定') && document.querySelector('#resultNote').textContent.includes('最多呼叫 8 次')", "核對共用參數與預檢次數")
            _ = try await web.evaluateJavaScript("document.getElementById('run').click()")
            _ = try await waitFor("""
                (()=>{const rows=JSON.parse(document.getElementById('json').textContent);
                return rows.length===4 && rows[0].result['含稅金額']==='1166.40' &&
                    rows[3].result['含稅金額']==='961.20' && document.querySelectorAll('#batchTable tbody tr').length===4})()
                """, "修改共用稅率並核對四筆報價")
            try await capture(web, "flow-shared")
            _ = try await web.evaluateJavaScript("""
                (()=>{const el=id=>document.getElementById(id);
                el('clear').click();el('example').value='quotes';el('load').click();el('continueRows').click();
                el('timeout').value='0';el('check').click()})()
                """)
            _ = try await waitFor("document.getElementById('timeout').getAttribute('aria-invalid')==='true'", "攔下無效時限")
            _ = try await web.evaluateJavaScript("""
                (()=>{const el=id=>document.getElementById(id);
                el('timeout').value='30000';el('timeout').dispatchEvent(new Event('input',{bubbles:true}));
                const price=el('entry2-1');price.value='x';price.dispatchEvent(new Event('input',{bubbles:true}));
                el('run').click()})()
                """)
            _ = try await waitFor("!!document.querySelector('tr[data-error=true] button')", "取得部分結果")
            _ = try await web.evaluateJavaScript("""
                (()=>{const el=id=>document.getElementById(id);
                document.querySelector('tr[data-error=true] button').click();
                const price=el('entry2-1');price.value='100';price.dispatchEvent(new Event('input',{bubbles:true}));
                el('retryRows').click();el('check').click()})()
                """)
            _ = try await waitFor("['最多呼叫 2 次','30000 毫秒'].every(s=>document.querySelector('#resultNote').textContent.includes(s))", "檢查單筆呼叫上限與流程時限")
            _ = try await web.evaluateJavaScript("document.getElementById('run').click()")
            _ = try await waitFor("""
                (()=>{const rows=JSON.parse(document.getElementById('json').textContent);
                return rows.length===1 && rows[0].index===2 && rows[0].result['含稅金額']==='89.25' &&
                    document.getElementById('status').textContent.includes('30000 毫秒')})()
                """, "檢查原始索引及修正後的含稅金額")
            try await capture(web, "flow-retry")
            _ = try await web.evaluateJavaScript("document.getElementById('status').scrollIntoView({block:'end'})")
            _ = try await waitFor("document.getElementById('timeout').getBoundingClientRect().top >= 0 && document.getElementById('status').getBoundingClientRect().bottom <= innerHeight + 1", "核對時限欄位與執行摘要")
            try await capture(web, "flow-limit")
        }

        func checkCalendarImport() async throws {
            let source = try pickerSample("calendar.ics", contents: """
                BEGIN:VCALENDAR
                VERSION:2.0
                BEGIN:VEVENT
                UID:milestone-2028@smoke
                SUMMARY:專案里程碑
                DTSTART:20280229T010000Z
                DTEND:20280229T020000Z
                END:VEVENT
                BEGIN:VEVENT
                SUMMARY:文件校對
                DTSTART;TZID=Asia/Tokyo:20280229T104500
                DTEND;TZID=Asia/Tokyo:20280229T111500
                END:VEVENT
                BEGIN:VEVENT
                SUMMARY:產品發表日
                DTSTART;VALUE=DATE:20280301
                END:VEVENT
                BEGIN:VEVENT
                SUMMARY:產品發表日
                DTSTART;VALUE=DATE:20280301
                END:VEVENT
                END:VCALENDAR
                """)
            defer { try? FileManager.default.removeItem(at: source) }
            try launch("office.calendar")
            let web = try await waitFor("document.querySelector('#import-open')?.hidden===false", "日曆匯入入口")
            _ = try await web.evaluateJavaScript("""
                (()=>{
                    document.getElementById('import-open').click();
                    document.getElementById('import-category').value='2';
                    document.getElementById('import-zone').value='Asia/Taipei';
                    document.getElementById('import-file').click();
                })()
                """)
            guard let desktop = state.linuxDesktop else { throw SmokeError.noWindow }
            func press(_ code: Int) throws {
                guard desktop.send(["key", code, 1]), desktop.send(["key", code, 0]) else { throw SmokeError.event }
            }
            try await Task.sleep(for: .seconds(2))
            try press(107) // End
            try await Task.sleep(for: .milliseconds(500))
            if let image = screenshot(state) {
                try image.representation(using: .png, properties: [:])?.write(to: root.appending(path: "calendar-picker.png"))
            }
            try press(28) // Enter
            _ = try await waitFor("""
                document.querySelector('#import-rows')?.textContent.includes('09:00 – 10:00') &&
                document.querySelectorAll('#import-rows input:disabled').length === 1 &&
                document.querySelectorAll('#import-rows input:checked').length === 1
                """, "檢查日曆選檔、時區、重複與重疊")
            _ = try await web.evaluateJavaScript("document.getElementById('import-row-1').click()")
            try await capture(web, "calendar-preview")
            _ = try await web.evaluateJavaScript("document.getElementById('import-apply').click()")
            _ = try await waitFor("""
                !document.getElementById('ics-import').open &&
                document.querySelector('#summary')?.textContent.includes('專案里程碑') &&
                document.querySelector('#grid')?.textContent.includes('產品發表日') &&
                !document.querySelector('#grid').textContent.includes('文件校對')
                """, "確認只匯入勾選的兩筆")
            try await capture(web, "calendar-result")
        }

        func checkWebRectangles() async throws {
            guard let desktop = state.linuxDesktop else { throw SmokeError.noWindow }
            try launch("office.calendar")
            let web = try await waitFor("document.querySelector('#grid .cell') != null", "開啟日曆")
            try key("", code: 126, modifiers: [.control, .command], window: window)
            try await wait { (desktop.frameSample().webview_frames ?? 0) > 0 }
            try await Task.sleep(for: .seconds(1))
            let initial = desktop.frameSample()
            func change(_ script: String) async throws {
                let prior = desktop.frameSample().webview_row_frames ?? 0
                _ = try await web.evaluateJavaScript(script)
                try await wait { (desktop.frameSample().webview_row_frames ?? 0) > prior }
            }
            try await change("""
                (() => {
                    const strip = document.createElement('div');
                    strip.id = 'smoke-strip';
                    strip.style.cssText = 'position:fixed;left:24px;top:20px;width:20px;height:70vh;background:#d72944;z-index:2147483647';
                    document.body.appendChild(strip);
                })()
                """)
            try await change("document.getElementById('smoke-strip').style.left='75vw'")
            try await change("document.getElementById('smoke-strip').remove()")
            let result = desktop.frameSample()
            guard let start = initial.webview_payload_bytes, let end = result.webview_payload_bytes,
                  let rawStart = initial.webview_full_bytes, let rawEnd = result.webview_full_bytes,
                  end > start, rawEnd > rawStart, end - start < (rawEnd - rawStart) / 2 else {
                throw SmokeError.event
            }
            try JSONEncoder().encode([initial, result])
                .write(to: root.appending(path: "web-transfer.json"), options: .atomic)
            // 在日曆上依序增刪兩條高度不同的色帶及五條細軌跡，驗證來回傳輸量。
            var samples = [result]
            for tracks in [false, true] {
                let script = """
                    (() => {
                        const box = document.createElement('div');
                        box.id = 'smoke-columns';
                        function mark(x,y,w,h) {
                            const node = document.createElement('div');
                            Object.assign(node.style, {position:'fixed',left:x+'px',top:y+'px',
                                width:w+'px',height:h+'px',background:'#ec4b3a',zIndex:2147483647});
                            box.appendChild(node);
                        }
                        if (\(tracks)) {
                            for(let row=0;row<36;row++) for(let col=0;col<5;col++)
                                mark(100+col*180+(row%2)*3,32+16*row,8,16);
                        } else {
                            mark(160,40,12,320);
                            mark(460,80,12,240);
                        }
                        document.body.appendChild(box);
                    })()
                    """
                for command in [script, "document.getElementById('smoke-columns').remove()"] {
                    try await change(command)
                    let sample = desktop.frameSample()
                    guard let before = samples.last?.webview_payload_bytes, let after = sample.webview_payload_bytes,
                          after > before, after - before < (tracks ? 192 : 48) * 1024 else { throw SmokeError.event }
                    samples.append(sample)
                }
            }
            try JSONEncoder().encode(samples)
                .write(to: root.appending(path: "web-columns.json"), options: .atomic)
            if ProcessInfo.processInfo.environment["AGENTICOS_CHECK_PANEL_WRITES"] == "1" {
                try await wait { FileManager.default.fileExists(atPath: root.appending(path: "queried").path) }
                try key("f", code: 3, modifiers: [.control, .option, .shift], window: window)
                try await wait { desktop.frameCounter.visible && desktop.frameCounter.points.count >= 4 }
                try await captureMonitor(desktop: desktop, window: window)
            } else {
                try await Task.sleep(for: .seconds(3))
            }
        }

        func checkEnvCompare() async throws {
            let id = "development.env-compare"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let web = try await waitFor("""
                document.querySelectorAll('tbody tr').length === 5 &&
                document.querySelector('[data-filter=duplicates] strong')?.textContent === '1' &&
                document.querySelector('tr[data-key=PORT] td:last-child')?.textContent === '2 · 3'
                """, "檢查環境設定比對")
            try await capture(web, "env-compare")
            _ = try await web.evaluateJavaScript("document.querySelector('[data-filter=missing]').click()")
            _ = try await waitFor("""
                document.querySelectorAll('tbody tr').length === 1 && !!document.querySelector('tr[data-key=REGION]')
                """, "檢查缺少的變數")
            _ = try await web.evaluateJavaScript("document.querySelector('tbody button').click()")
            _ = try await waitFor("""
                (()=>{const e=document.getElementById('base');return e.value.slice(e.selectionStart,e.selectionEnd)==='REGION'})()
                """, "定位設定名稱")
            _ = try await web.evaluateJavaScript("document.getElementById('swap').click()")
            _ = try await waitFor("""
                document.querySelector('[data-filter=all]').getAttribute('aria-pressed')==='true' &&
                document.querySelector('tr[data-key=REGION]')?.dataset.state==='extra'
                """, "檢查對調後的環境差異")
        }

        func openCalendarAlongside() async throws {
            try launch("office.calendar")
            _ = try await waitFor("document.querySelector('#grid .cell') != null", "開啟日曆")
            try key("", code: 123, modifiers: [.control, .command], window: window)
            try await Task.sleep(for: .milliseconds(300))
        }

        func checkSheetDistinct() async throws {
            let id = "office.spreadsheet"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let ready = "!!document.querySelector('#distinct-rows:enabled') && "
            let web = try await waitFor(ready + "!!document.querySelector('#rows td')", "開啟試算表")
            _ = try await web.evaluateJavaScript("""
                (()=>{
                  const cell=(r,c)=>document.querySelector('td[data-row="'+r+'"][data-column="'+c+'"]');
                  document.querySelector('#home-tab').click();
                  const rows=[['門市','商品','數量'],['信義店','筆記本','24'],['中山店','鉛筆','36'],
                    ['信義店','筆記本','48'],['信義店','鉛筆','12'],['中山店','鉛筆','60']];
                  rows.forEach((row,r)=>row.forEach((value,c)=>{
                    cell(r,c).click();document.querySelector('#input').value=value;
                  }));
                  cell(0,0).click();
                  cell(5,2).dispatchEvent(new MouseEvent('click',{bubbles:true,shiftKey:true}));
                  document.querySelector('#distinct-rows').click();
                  document.querySelector('#distinct-header').click();
                  document.querySelector('#distinct-columns input[value="3"]').click();
                  const keep=document.querySelector('#distinct-keep');
                  keep.value='last';
                  keep.dispatchEvent(new Event('input',{bubbles:true}));
                })()
                """)
            _ = try await waitFor("""
                !!document.querySelector('#split-apply:enabled') && document.querySelectorAll('#split-rows td').length===12 &&
                document.querySelector('#split-rows tr:nth-child(2) td:last-child').textContent==='48'
                """, "核對複合欄位和最後一筆數量")
            try await capture(web,"distinct-preview")
            _ = try await web.evaluateJavaScript("document.querySelector('#split-apply').click()")
            let quantity = "document.querySelector('td[data-row=\"1\"][data-column=\"5\"]').textContent"
            _ = try await waitFor(ready + quantity + "==='48' && document.querySelector('td[data-row=\"1\"][data-column=\"2\"]').textContent==='24'", "核對輸出和原始資料")
            try await capture(web,"distinct-result")
            _ = try await web.evaluateJavaScript("document.querySelector('#undo').click()")
            _ = try await waitFor(ready + quantity + "===''", "整批復原不重複清單")
            _ = try await web.evaluateJavaScript("document.querySelector('#redo').click()")
            _ = try await waitFor(ready + quantity + "==='48'", "重做不重複清單")
        }

        func checkSheetSplit() async throws {
            let id = "office.spreadsheet"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let ready = "!!document.querySelector('#split-text:enabled') && "
            let web = try await waitFor(ready + "!!document.querySelector('#rows td')", "啟動試算表分欄")
            _ = try await web.evaluateJavaScript("""
                (()=>{
                  const cell=(r,c)=>document.querySelector('td[data-row="'+r+'"][data-column="'+c+'"]');
                  document.querySelector('#home-tab').click();
                  const rows=[['匯入清單','編號','品項','門市'],['001,筆記本,信義店'],['002,"鉛筆, 2B",中山店'],
                    ['003,便利貼,松山店'],['004,資料夾,大安店']];
                  rows.forEach((row,r)=>row.forEach((value,c)=>{
                    cell(r,c).click();document.querySelector('#input').value=value;
                  }));
                  cell(1,0).click();
                  cell(4,0).dispatchEvent(new MouseEvent('click',{bubbles:true,shiftKey:true}));
                  document.querySelector('#split-text').click();
                })()
                """)
            _ = try await waitFor("""
                !!document.querySelector('#split-apply:enabled') && document.querySelectorAll('#split-rows td').length===12 &&
                document.querySelector('#split-rows tr:nth-child(2) td:nth-child(3)').textContent==='鉛筆, 2B'
                """, "核對引號、資料列和輸出寬度")
            try await capture(web,"split-preview")
            _ = try await web.evaluateJavaScript("document.querySelector('#split-apply').click()")
            let first = "document.querySelector('td[data-row=\"1\"][data-column=\"1\"]').textContent"
            _ = try await waitFor(ready + first + "==='001' && document.querySelector('td[data-row=\"4\"][data-column=\"3\"]').textContent==='大安店'", "核對前導零與輸出範圍")
            try await capture(web,"split-result")
            _ = try await web.evaluateJavaScript("document.querySelector('#undo').click()")
            _ = try await waitFor(ready + first + "===''", "復原整批分欄")
            _ = try await web.evaluateJavaScript("document.querySelector('#redo').click()")
            _ = try await waitFor(ready + first + "==='001'", "重做整批分欄")
        }

        func checkSheetSpecial() async throws {
            let id = "office.spreadsheet"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let ready = "!!document.querySelector('#paste-special:enabled') && "
            let web = try await waitFor(ready + "!!document.querySelector('#rows td')", "啟動試算表")
            _ = try await web.evaluateJavaScript("""
                (()=>{const cell=(r,c)=>document.querySelector('td[data-row="'+r+'"][data-column="'+c+'"]');
                  document.querySelector('#home-tab').click();
                  const rows=[['文具採購','單價','數量','小計','調整倍率'],['筆記本','120','4','=B2*C2','1.05'],
                    ['資料夾','60','10','=B3*C3'],['便利貼','40','8','=B4*C4'],['合計','','','=SUM(D2:D4)']];
                  rows.forEach((row,r)=>row.forEach((value,c)=>{
                    cell(r,c).click();document.querySelector('#input').value=value;
                  }));
                  document.querySelector('#apply').click();
                })()
                """)
            _ = try await waitFor(ready + "document.querySelector('td[data-row=\"4\"][data-column=\"3\"]').textContent==='1400'", "計算採購小計")
            _ = try await web.evaluateJavaScript("""
                document.querySelector('td[data-row="1"][data-column="4"]').click();
                document.querySelector('#copy').click()
                """)
            _ = try await waitFor(ready + "document.querySelector('#address').value==='E2'", "複製調整倍率")
            _ = try await web.evaluateJavaScript("""
                document.querySelector('td[data-row="1"][data-column="1"]').click();
                document.querySelector('td[data-row="3"][data-column="1"]').dispatchEvent(new MouseEvent('click',{bubbles:true,shiftKey:true}));
                document.querySelector('#paste-special').click();
                const op=document.querySelector('#special-operation');
                op.value='multiply';op.dispatchEvent(new Event('change',{bubbles:true}));void 0
                """)
            _ = try await waitFor("""
                !!document.querySelector('#special-apply:enabled') &&
                document.querySelector('#special-list').innerText.includes('126') &&
                document.querySelector('#special-list').children.length===3
                """, "核對三格運算預覽")
            try await capture(web,"sheet-preview")
            _ = try await web.evaluateJavaScript("document.querySelector('#special-apply').click()")
            let total = "document.querySelector('td[data-row=\"4\"][data-column=\"3\"]').textContent"
            _ = try await waitFor(ready + total + "==='1470'", "核對採購單重算")
            try await capture(web,"sheet-result")
            _ = try await web.evaluateJavaScript("document.querySelector('#undo').click()")
            _ = try await waitFor(ready + total + "==='1400'", "整批復原")
            _ = try await web.evaluateJavaScript("document.querySelector('#redo').click()")
            _ = try await waitFor(ready + total + "==='1470'", "整批重做")
        }

        func checkTableStack() async throws {
            let id = "office.table-stack"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let ready = "document.querySelector('#copy:enabled') && "
            let web = try await waitFor(ready + """
                document.querySelectorAll('#rows tr').length===9 && document.querySelector('#rows').innerText.includes('001')
                """, "核對多表彙整範例與來源")
            try await capture(web, "tables")
            _ = try await web.evaluateJavaScript("document.querySelector('#matrix').click()")
            _ = try await waitFor("document.querySelectorAll('#rows tr').length===3 && document.querySelectorAll('#rows .missing').length===1", "核對缺欄")
            try await capture(web, "columns")
            _ = try await web.evaluateJavaScript("document.querySelector('#matrix').click();document.querySelector('#dedup').click()")
            _ = try await waitFor(ready + "document.querySelectorAll('#rows tr').length===8", "核對跨表去重")
            _ = try await web.evaluateJavaScript("""
                (()=>{const el=document.getElementById('mode');el.value='common';el.dispatchEvent(new Event('change'))})()
                """)
            _ = try await waitFor(ready + "document.querySelectorAll('#fields th').length===5", "核對共用欄")
            try await capture(web, "common")
            _ = try await web.evaluateJavaScript("document.querySelector('#edit').click()")
            _ = try await waitFor("!!document.querySelector('dialog[open] textarea')", "編輯表格來源")
            try await capture(web, "source")
            _ = try await web.evaluateJavaScript("document.querySelector('#cancel').click();document.querySelector('#save').click()")
            try await Task.sleep(for: .seconds(2))
            guard window.makeFirstResponder(canvas) else { throw SmokeError.event }
            try key("\r", code: 36, window: window)
            _ = try await waitFor(ready + "document.getElementById('status').textContent.includes('.csv')", "另存整份彙整表")
            _ = try await web.evaluateJavaScript("document.getElementById('open').click()")
            try await Task.sleep(for: .seconds(2))
            guard let desktop = state.linuxDesktop, desktop.send(["key", 107, 1]), desktop.send(["key", 107, 0]) else {
                throw SmokeError.event
            }
            try await Task.sleep(for: .milliseconds(450))
            if let image = screenshot(state) {
                try image.representation(using: .png, properties: [:])?.write(to: root.appending(path: "table-picker.png"))
            }
            try key("\r", code: 36, window: window)
            _ = try await waitFor("""
                document.querySelector('#editor[open]') != null &&
                document.getElementById('data').value.trim().split('\\n').length===9 &&
                document.getElementById('data').value.includes('001') &&
                document.getElementById('data').value.includes('008')
                """, "透過系統選檔器重開彙整的八筆資料")
            try await capture(web, "reopened")
        }

        func checkTestStability() async throws {
            let source = try pickerSample("stability.xml", contents: """
                <testsuite name="smoke"><testcase name="sample-from-picker"/></testsuite>
                """)
            defer { try? FileManager.default.removeItem(at: source) }
            let id = "development.test-stability"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let ready = "document.querySelector('#copy:enabled') && "
            let web = try await waitFor(ready + "document.querySelectorAll('tbody tr').length===7", "核對測試穩定度範例")
            try await capture(web, "stability")
            _ = try await web.evaluateJavaScript("document.querySelector('[data-filter=unstable]').click()")
            _ = try await waitFor(ready + "document.querySelectorAll('tbody tr').length===2", "只列反覆變化案例")
            try await capture(web, "unstable")
            _ = try await web.evaluateJavaScript("document.querySelector('tbody button[data-state=failed]').click()")
            _ = try await waitFor("!!document.querySelector('#editor[open]') && document.querySelector('#xml').value.includes('failure')", "開啟失敗輪次原文")
            try await capture(web, "source")
            _ = try await web.evaluateJavaScript("document.querySelector('#open').click()")
            try await Task.sleep(for: .seconds(2))
            guard window.makeFirstResponder(canvas), let desktop = state.linuxDesktop,
                  desktop.send(["key", 107, 1]), desktop.send(["key", 107, 0]) else { throw SmokeError.event }
            try await Task.sleep(for: .milliseconds(400))
            try key("\r", code: 36, window: window)
            _ = try await waitFor("document.querySelector('#xml').value.includes('sample-from-picker')", "選取 XML 報告")
            try await capture(web, "picked")
            _ = try await web.evaluateJavaScript("document.querySelector('#cancel').click();document.querySelector('[data-filter=streak]').click()")
            _ = try await waitFor(ready + "document.querySelectorAll('tbody tr').length===1 && document.querySelector('tbody').textContent.includes('refund')", "核對連續失敗")
        }

        func checkTraceReport() async throws {
            let id = "development.trace-report"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let ready = "document.querySelector('#copy:enabled') && "
            let web = try await waitFor(ready + "document.querySelectorAll('tbody tr').length===10 && document.querySelector('#span').textContent.includes('64')", "核對事件時間軸")
            try await capture(web, "trace-events")
            _ = try await web.evaluateJavaScript("document.querySelector('[data-filter=regressed]').click()")
            _ = try await waitFor(ready + "document.querySelectorAll('tbody tr').length===2 && document.querySelector('tbody').textContent.includes('Paint')", "比對耗時增加的群組")
            try await capture(web, "trace-compare")
            _ = try await web.evaluateJavaScript("document.querySelector('tbody button').click()")
            _ = try await waitFor(ready + "!document.querySelector('#scope').hidden && document.querySelectorAll('tbody tr').length===2", "深入群組事件")
            _ = try await web.evaluateJavaScript("document.querySelector('#threads').click()")
            _ = try await waitFor(ready + "document.querySelectorAll('tbody tr').length===3", "依執行緒統計")
            try await capture(web, "trace-threads")
        }

        func checkHarReport() async throws {
            let id = "development.har-report"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let ready = "document.querySelector('#copy:enabled') && "
            let web = try await waitFor(ready + """
                document.querySelectorAll('tbody tr').length===8 && document.querySelector('#p95').textContent.includes('1,480')
                """, "核對網路請求及 P95")
            try await capture(web, "har-waterfall")
            _ = try await web.evaluateJavaScript("document.querySelector('[data-filter=failed]').click()")
            _ = try await waitFor(ready + "document.querySelectorAll('tbody tr').length===1 && document.querySelector('tbody').innerText.includes('429')", "找出失敗請求")
            _ = try await web.evaluateJavaScript("document.querySelector('tbody button').click()")
            _ = try await waitFor("!!document.querySelector('tbody dl')", "核對分段耗時")
            try await capture(web, "har-timings")
            _ = try await web.evaluateJavaScript("document.querySelector('[data-filter=regressed]').click()")
            _ = try await waitFor(ready + "document.querySelectorAll('tbody tr').length===1 && document.querySelector('tbody td:last-child').textContent==='+660 ms'", "比較端點 P95")
            try await capture(web, "har-compare")
            _ = try await web.evaluateJavaScript("document.querySelector('tbody button').click()")
            _ = try await waitFor(ready + "document.querySelectorAll('tbody tr').length===2 && !document.querySelector('#scope').hidden", "深入端點的兩次請求")
        }

        func checkCoverageReport() async throws {
            let id = "development.coverage-report"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let web = try await waitFor("""
                document.querySelectorAll('tbody tr').length === 5 &&
                document.querySelector('#score')?.textContent === '70.00%' &&
                ['regressed','gained','new_uncovered'].every(k =>
                    document.querySelector('[data-key='+k+'] strong')?.textContent === '1')
                """, "核對檔案與行覆蓋率")
            try await capture(web, "coverage-report")
            _ = try await web.evaluateJavaScript("document.querySelector('[data-key=regressed]').click()")
            _ = try await waitFor("document.querySelectorAll('tbody tr').length===1 && document.querySelector('tbody button')?.textContent==='src/cart.ts'", "找出失去覆蓋的檔案")
            _ = try await web.evaluateJavaScript("document.querySelector('tbody button').click()")
            _ = try await waitFor("document.querySelector('tbody [data-change=regressed] button')?.textContent==='8'","核對失去覆蓋的行號")
            _ = try await web.evaluateJavaScript("document.querySelector('tbody button').click()")
            _ = try await waitFor("(()=>{const e=document.getElementById('current');return e.value.slice(e.selectionStart,e.selectionEnd)==='DA:8,0'})()", "定位逐行紀錄")
            try await capture(web, "coverage-line")
            _ = try await web.evaluateJavaScript("document.querySelector('#swap').click()")
            _ = try await waitFor("document.querySelector('#score')?.textContent==='77.78%' && document.querySelectorAll('tbody tr').length===10 && !document.querySelector('#next').disabled", "對調基準與本次")
        }

        func checkJunitReport() async throws {
            let id = "development.junit-report"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let web = try await waitFor("""
                document.querySelectorAll('tbody tr').length === 6 &&
                ['regressed','fixed','missing','slower'].every(k =>
                    document.querySelector('[data-key='+k+'] strong')?.textContent === '1')
                """, "核對測試結果與基準差異")
            try await capture(web, "junit-report")
            _ = try await web.evaluateJavaScript("document.querySelector('[data-key=regressed]').click()")
            _ = try await waitFor("""
                document.querySelectorAll('tbody tr').length === 1 &&
                document.querySelector('tbody button')?.textContent === 'checkout'
                """, "篩出新失敗")
            _ = try await web.evaluateJavaScript("document.querySelector('tbody button').click()")
            _ = try await waitFor("""
                (()=>{const e=document.getElementById('current');return e.value.slice(e.selectionStart,e.selectionEnd).includes('<failure')})()
                """, "定位失敗案例")
            _ = try await web.evaluateJavaScript("document.querySelector('#swap').click()")
            _ = try await waitFor("""
                !document.querySelector('#copy').disabled &&
                document.querySelector('tbody tr[data-change=regressed] button')?.textContent === 'cart'
                """, "對調兩份報告")
            try await capture(web, "junit-swapped")
        }

        func checkSchemaMigration() async throws {
            let id = "development.schema-migration"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let web = try await waitFor("""
                document.querySelectorAll('tbody tr').length === 6 &&
                document.querySelector('tbody tr:nth-child(2) code')?.textContent === '/qty' &&
                document.querySelector('[data-state=regressed] strong')?.textContent === '1'
                """, "檢查遷移範例")
            if phase == "web-idle-a" {
                guard let desktop = state.linuxDesktop else { throw SmokeError.noWindow }
                try key("", code: 124, modifiers: [.control, .command], window: window)
                try await verifyIdleWebViews(state: state, desktop: desktop)
                return
            }
            try await capture(web, "schema-migration")
            _ = try await web.evaluateJavaScript("document.querySelector('button[data-state=regressed]').click()")
            _ = try await waitFor("""
                document.querySelectorAll('tbody tr').length === 1 &&
                document.querySelector('tbody button')?.textContent === '2'
                """, "檢查新拒絕篩選")
            _ = try await web.evaluateJavaScript("document.querySelector('tbody button').click()")
            guard try await web.evaluateJavaScript("""
                (()=>{const box=document.querySelector('#samples');
                return JSON.parse(box.value.slice(box.selectionStart,box.selectionEnd)).qty===0})()
                """) as? Bool == true else { throw SmokeError.event }
            _ = try await web.evaluateJavaScript("document.querySelector('#swap').click()")
            _ = try await waitFor("""
                document.querySelectorAll('tbody tr').length === 6 &&
                document.querySelector('tbody tr:nth-child(2) [data-state=accepted]') !== null
                """, "檢查對調後的遷移結果")
        }

        func checkExpenseOrQuote() async throws {
            let claim = phase == "expense-claim-a"
            let id = claim ? "office.expense-claim" : "office.sales-quote"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let web: WKWebView
            if claim {
                web = try await waitFor("""
                    document.querySelectorAll('#rows tr').length === 3 &&
                    document.getElementById('due').textContent === '150.00' &&
                    document.getElementById('pending').textContent === '180.00'
                    """, "核對代墊款與缺憑證金額")
                try await capture(web, "expense-claim")
                _ = try await web.evaluateJavaScript("""
                    (()=>{const receipt=document.querySelector('#rows tr:last-child input[name=receipt]')
                    document.getElementById('missing').click()
                    if(document.activeElement!==receipt)throw Error('沒有移至待補憑證')
                    receipt.value='T-008'
                    receipt.dispatchEvent(new Event('input',{bubbles:true}))
                    if(!document.getElementById('export').disabled)throw Error('仍可匯出舊金額')
                    document.getElementById('run').click()})()
                    """)
                _ = try await waitFor("""
                    document.getElementById('due').textContent === '330.00' &&
                    document.getElementById('pending').textContent === '0.00'
                    """, "補齊報銷憑證")
                try await capture(web, "claim-ready")
            } else {
                web = try await waitFor("""
                    document.querySelectorAll('#rows tr').length === 3 &&
                    document.getElementById('total').textContent === '2646.00' &&
                    document.getElementById('discount').textContent === '200.00'
                    """, "核對報價折扣和外加稅")
                try await capture(web, "sales-quote")
                _ = try await web.evaluateJavaScript("""
                    (()=>{document.getElementById('inclusive').click()
                    if(!document.getElementById('export').disabled)throw Error('仍可匯出過期報價')
                    document.getElementById('run').click()})()
                    """)
                _ = try await waitFor("""
                    document.getElementById('total').textContent === '2520.00' &&
                    document.getElementById('tax').textContent === '120.00' &&
                    document.getElementById('net').textContent === '2400.00'
                    """, "核對含稅單價")
                try await capture(web, "quote-included")
            }
            try await verifyTableSave(web)
        }

        func checkTeamPlan() async throws {
            let id = "office.team-plan"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let web = try await waitFor("""
                document.querySelectorAll('#teams article').length === 4 &&
                Array.from(document.querySelectorAll('#teams article')).every(a =>
                    new Set(Array.from(a.querySelectorAll('li span'), s => s.textContent)).size === 3)
                """, "四組均有設計、研發與行銷成員")
            try await capture(web, "team-plan")
            _ = try await web.evaluateJavaScript("document.querySelector('#roster input').click()")
            _ = try await waitFor("""
                document.querySelectorAll('#teams article').length === 5 &&
                document.querySelector('#teams article:last-child').textContent.includes('宜庭')
                """, "取消出席後保留缺席名單")
            _ = try await web.evaluateJavaScript("""
                (() => {
                  document.getElementById('importer').open = true
                  const rows = Array.from({length:103}, (_,i) => '成員'+(i+1)+'\\t類別'+i%5)
                  document.getElementById('paste').value = JSON.stringify({size:21, mode:'capacity', rows:rows.join('\\n')})
                  document.getElementById('replace').click()
                })()
                """)
            _ = try await waitFor("""
                document.querySelectorAll('#teams li').length === 103 &&
                Array.from(document.querySelectorAll('#teams ul'),u=>u.childElementCount).join(',') === '21,21,21,20,20'
                """, "跨頁匯入並依每組人數上限分配")
            _ = try await web.evaluateJavaScript("""
                (() => {
                  const q = document.getElementById('search')
                  q.value = '成員103'
                  q.dispatchEvent(new Event('input'))
                })()
                """)
            _ = try await waitFor("""
                document.querySelectorAll('#teams article').length === 1 &&
                document.getElementById('teams').textContent.includes('成員103')
                """, "依姓名尋找整組")
            try await capture(web, "team-search")
            try await verifyTableSave(web)
        }

        func checkShiftPlan() async throws {
            let id = "office.shift-plan"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let web = try await waitFor("""
                document.querySelectorAll('#segments tr').length === 5 &&
                document.getElementById('work').textContent === '14:00' &&
                document.getElementById('short').textContent === '2:00' &&
                document.getElementById('clashes').textContent === '1:00'
                """, "核對跨夜缺班和重疊時段")
            try await capture(web, "shift-plan")
            _ = try await web.evaluateJavaScript("document.getElementById('start').click()")
            _ = try await waitFor("document.activeElement.matches('dialog[data-aos-clock][open] input')",
                                  "開啟桌面日期時間編輯器")
            try await capture(web, "shift-clock")
            _ = try await web.evaluateJavaScript("document.querySelector('dialog[data-aos-clock] button').click()")
            _ = try await waitFor("!document.querySelector('dialog[data-aos-clock]') && !document.getElementById('report').hidden",
                                  "取消後保留檢查結果")
            _ = try await web.evaluateJavaScript("""
                (()=>{document.querySelector('#jump').click()
                document.querySelector('#segments button').click()
                const name=document.querySelector('#roster tr:last-child input')
                name.value='嘉玲'
                name.dispatchEvent(new Event('input',{bubbles:true}))
                document.querySelector('#run').click()})()
                """)
            _ = try await waitFor("""
                document.querySelectorAll('#segments tr').length === 1 &&
                document.querySelectorAll('#roster tr').length === 6 &&
                document.getElementById('short').textContent === '1:00' &&
                document.getElementById('gap').textContent === '1:00' &&
                document.querySelector('#segments tr').textContent.includes('1, 3')
                """, "補足午夜一班並保留另一時段的衝突")
            _ = try await web.evaluateJavaScript("document.querySelector('#report').scrollIntoView({block:'end'})")
            try await Task.sleep(for: .milliseconds(200))
            try await capture(web, "shift-filled")
            try await verifyTableSave(web)
        }

        func checkPurchasePlan() async throws {
            let id = "office.purchase-plan"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let web = try await waitFor("""
                document.querySelectorAll('#lines tr').length === 4 &&
                document.getElementById('amount').textContent === '320.40'
                """, "開啟採購清單")
            try await capture(web, "purchase-plan")
            _ = try await web.evaluateJavaScript("""
                (()=>{const select=document.getElementById('supplier');
                select.value=document.querySelector('#rows input').value;
                select.dispatchEvent(new Event('change'));
                document.getElementById('only').click()})()
                """)
            _ = try await waitFor("""
                document.querySelectorAll('#lines tr').length === 1 &&
                document.getElementById('amount').textContent === '30.00' &&
                document.querySelector('#lines td').textContent === 'A4-80'
                """, "確認供應商與最低箱數")
            try await capture(web, "purchase-supplier")
            for (button, ext) in [("export","tsv"),("backup","json")] {
                _ = try await web.evaluateJavaScript("document.getElementById('\(button)').click()")
                try await Task.sleep(for: .seconds(2))
                if let image = screenshot(state) {
                    try image.representation(using: .png, properties: [:])?.write(to: root.appending(path: "picker-\(ext).png"))
                }
                try key("\r", code: 36, window: window)
                _ = try await waitFor("document.getElementById('status')?.textContent.includes('.\(ext)')",
                                      "驗證採購清單另存 \(ext)")
            }
        }

        func checkSubscriptions() async throws {
            let id = "utilities.subscriptions"
            guard state.linuxDesktop?.send(["app-library", 73, id, "zh-TW"]) == true else { throw SmokeError.event }
            try launch(id)
            let web = try await waitFor("""
                document.querySelectorAll('#months button').length === 12 &&
                document.querySelector('#events time') && document.getElementById('annual').textContent === '4,148.00'
                """, "開啟訂閱行事曆")
            try await capture(web, "subscriptions")
            _ = try await web.evaluateJavaScript("""
                document.querySelector('details').open=true;
                document.getElementById('json').value=JSON.stringify({year:2028,items:[
                    {name:'月繳',start:'2028-01-31',through:'2028-03-31',cycle:'monthly',amount:'0.10'},
                    {name:'年繳',start:'2024-02-29',cycle:'yearly',amount:'0.20'}
                ]});
                document.getElementById('load').click();
                """)
            _ = try await waitFor("document.getElementById('annual').textContent === '0.50'", "核對全年扣款")
            _ = try await web.evaluateJavaScript("document.querySelectorAll('#months button')[1].click()")
            _ = try await waitFor("""
                document.getElementById('subtotal').textContent === '0.30' &&
                Array.from(document.querySelectorAll('#events time'), t=>t.textContent).join() === '2028-02-29,2028-02-29'
                """, "核對閏年二月的訂閱明細")
            try await capture(web, "subscriptions-month")
        }

        func checkDaybook() async throws {
            try launch("office.daybook")
            let ready = "!!document.querySelector('main:not([aria-busy]) #today[datetime]') && "
            let web = try await waitFor(ready + "!!document.querySelector('#empty:not([hidden])')", "開啟今日總覽")
            guard let dates = try await web.evaluateJavaScript("""
                [-5,-1,0,1,2,3,5].map(n=>{const d=new Date(document.getElementById('today').dateTime+'T00:00:00Z');
                    d.setUTCDate(d.getUTCDate()+n);return d.toISOString().slice(0,10)})
                """) as? [String], dates.count == 7 else { throw SmokeError.event }
            // 僅使用獨立的空白測試環境，依客體今天的日期準備四種日常記錄。
            let dir = guest.appending(path: "home/agenticos/.local/share/agenticos")
            guard dir.resolvingSymlinksInPath().path.hasPrefix(root.resolvingSymlinksInPath().path + "/") else { throw SmokeError.event }
            try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            func seed(_ name: String, _ items: [[String:Any]]) throws {
                let values = items.map { $0.merging(["id": UUID().uuidString]) { _, new in new } }
                let doc: Any = name == "calendar" ? values as Any : ["revision": UUID().uuidString, "items": values] as Any
                try JSONSerialization.data(withJSONObject: doc).write(to: dir.appending(path: name+".json"), options: .withoutOverwriting)
            }
            try seed("calendar", [
                ["date":dates[2],"time":"09:30","end":"10:30","title":"產品設計週會","category":1],
                ["date":dates[2],"time":"10:00","end":"10:45","title":"新進同事導覽","category":2],
                ["date":dates[5],"time":"13:00","end":"14:00","title":"專案進度回顧","category":1]])
            try seed("tasks", [
                ["title":"寄出修訂版簡報","list":"季度發表","due":dates[2],"important":true,"note":"私人備註"],
                ["title":"整理報價單","list":"採購","due":dates[1],"important":false,"note":""],
                ["title":"確認出席名單","list":"季度發表","due":dates[3],"important":false,"note":""],
                ["title":"預約會議室","list":"行政","due":dates[6],"important":true,"note":""]])
            try seed("inventory", [["name":"濾掛咖啡","location":"茶水間","lot":"A15","expires":dates[4],"quantity":8,"unit":"包"]])
            try seed("lending", [["direction":"lent","name":"攝影腳架","person":"攝影社","unit":"支",
                "start":dates[0],"due":dates[1],"quantity":3,"note":"","returns":[["date":dates[1],"amount":1]]]])
            _ = try await web.evaluateJavaScript("document.getElementById('refresh').click()")
            _ = try await waitFor(ready + "document.querySelectorAll('#items li').length===8 && document.querySelectorAll('.conflict').length===2 && document.querySelector('#next:enabled')!==null", "行程重疊與四個來源")
            try await capture(web, "daybook")
            _ = try await web.evaluateJavaScript("document.getElementById('next').click()")
            _ = try await waitFor(ready + "document.querySelector('#items')?.textContent.includes('預約會議室')", "續頁")
            _ = try await web.evaluateJavaScript("document.querySelector('[data-view=overdue]').click()")
            _ = try await waitFor(ready + "document.querySelectorAll('#items li').length===2 && document.querySelector('#items').textContent.includes('2 支')", "逾期借還與部分歸還")
            try await capture(web, "daybook-overdue")
            _ = try await web.evaluateJavaScript("document.querySelectorAll('#week button')[2].click()")
            _ = try await waitFor(ready + "document.querySelector('#items')?.textContent.includes('濾掛咖啡') && document.querySelectorAll('#items li').length===1", "指定日期的庫存")
            try await capture(web, "daybook-date")
            _ = try await web.evaluateJavaScript("document.querySelector('#items .open').click()")
            _ = try await waitFor("!!document.querySelector('#add:enabled') && !!document.querySelector('#items li') && document.body.innerText.includes('濾掛咖啡')", "從總覽開啟物品庫存")
        }

        func checkMatter() async throws {
            guard let home = Self.matterTestHome else { throw SmokeError.wallpaper("找不到獨立的 Matter 測試環境") }
            let code = try String(contentsOf: home.appending(path: "fixture"), encoding: .utf8)
                .trimmingCharacters(in: .whitespacesAndNewlines)
            guard code.count == 11 && code.allSatisfy({ $0.isNumber }) else { throw SmokeError.event }
            try launch("utilities.matter")
            let ready = "document.querySelector('main')?.getAttribute('aria-busy')==='false' && "
            let web = try await waitFor(ready + "document.querySelector('#add:enabled') && !document.getElementById('empty').hidden", "智慧家庭連線")
            try await capture(web, "matter-start")
            _ = try await web.evaluateJavaScript("document.getElementById('add').click();document.getElementById('discover').click()")
            _ = try await waitFor("!!document.querySelector('#nearby li')", "找到虛擬燈具")
            try await capture(web, "matter-pair")
            _ = try await web.callAsyncJavaScript("""
                const field=document.getElementById('code');
                field.value=pairing;
                field.dispatchEvent(new Event('input',{bubbles:true}));
                document.getElementById('pairButton').click();
                """, arguments: ["pairing": code], in: nil, contentWorld: .page)
            let control = "document.querySelector('#devices input[switch]:enabled')"
            _ = try await waitFor(ready + control + "?.checked===false", "載入已配對的端點")
            _ = try await web.evaluateJavaScript(control + ".click()")
            _ = try await waitFor(ready + control + "?.checked===true", "訂閱確認開燈")
            let dimmer = "document.querySelector('#devices input[type=range]')"
            _ = try await waitFor(ready + dimmer + "?.disabled===false", "燈具支援調光")
            _ = try await web.evaluateJavaScript("""
                (()=>{
                   const control=document.querySelector('#devices input[type=range]')
                   control.value='45'
                   for(const name of ['input','change'])control.dispatchEvent(new Event(name,{bubbles:true}))
                })()
                """)
            _ = try await waitFor(ready + dimmer + "?.value==='45' && document.querySelector('#devices').textContent.includes('23.75') && document.querySelector('#devices').textContent.includes('56.5')","核對亮度、溫度和相對濕度")
            try await capture(web, "matter-on")
            _ = try await web.evaluateJavaScript(control + ".click()")
            _ = try await waitFor(ready + control + "?.checked===false", "訂閱確認關燈")
            guard try await web.evaluateJavaScript(dimmer + "?.disabled===true") as? Bool == true else { throw SmokeError.event }
            _ = try await web.evaluateJavaScript("document.querySelector('.remove').click()")
            _ = try await waitFor("document.querySelector('#forget[open]') && document.activeElement.id==='keep'", "解除配對前預設取消")
            try await capture(web, "matter-remove")
            _ = try await web.evaluateJavaScript("document.getElementById('removeButton').click()")
            _ = try await waitFor(ready + "document.querySelector('#add:enabled') && !document.getElementById('empty').hidden && !document.querySelector('#devices article')","解除虛擬燈具配對")
        }

        func checkShopping() async throws {
            try launch("office.shopping")
            let ready = "!!document.querySelector('main:not([aria-busy])') && "
            let web = try await waitFor(ready + "!!document.querySelector('#first:not([hidden]):enabled')", "開啟採買清單")
            _ = try await web.evaluateJavaScript("""
            (()=>{
                const f=id=>document.getElementById(id);
                f('first').click();
                f('name').value='週末早午餐';
                f('budget').value='350';
                f('save').click();
            })()
            """)
            _ = try await waitFor(ready + "!!document.querySelector('#lists option')", "建立週末採買清單")
            _ = try await web.evaluateJavaScript("""
            (()=>{
                const f=id=>document.getElementById(id);
                f('paste').click();
                f('source').value='名稱\\t需採買\\t單位\\t每包用量\\t採買包數\\t每包價格\\t採買金額\\n雞蛋\\t8\\t顆\\t6\\t2\\t58\\t116.00\\n鮮奶\\t900\\tml\\t1000\\t1\\t92\\t92.00\\n全麥吐司\\t8\\t片\\t10\\t1\\t75\\t75.00\\n番茄\\t300\\tg\\t300\\t1\\t65\\t65.00';
                f('source').dispatchEvent(new Event('input'));
                f('save').click();
            })()
            """)
            _ = try await waitFor(ready + "document.querySelectorAll('#items .row').length===4 && document.querySelector('#projected').textContent.includes('348.00')", "核對食譜包數和總價")
            _ = try await web.evaluateJavaScript("""
            (()=>{
                const f=id=>document.getElementById(id);
                document.querySelector('#items button').click();
                f('bought').value='1';
                f('bought').dispatchEvent(new Event('input'));
                f('paid').value='63';
                f('save').click();
            })()
            """)
            _ = try await waitFor(ready + "document.querySelector('#progress').value===1 && document.querySelector('#projected').textContent.includes('353.00') && !!document.querySelector('#items input:indeterminate')", "核對實付、部分採買與超支")
            try await capture(web, "shopping-main")
            _ = try await web.evaluateJavaScript("document.querySelector('#items button').click()")
            _ = try await waitFor("!!document.querySelector('#editor[open]') && document.querySelector('#name').value==='雞蛋'", "編輯品項")
            try await capture(web, "shopping-editor")
            _ = try await web.evaluateJavaScript("""
            (()=>{
                const f=id=>document.getElementById(id);
                f('cancel').click();
                f('duplicate').click();
                f('name').value='下週早午餐';
                f('save').click();
            })()
            """)
            _ = try await waitFor(ready + "document.querySelector('#lists').length===2 && document.querySelector('#progress').value===0 && document.querySelector('#projected').textContent.includes('348.00')", "確認複製後重設實付且保留估價")
        }

        func checkPacking() async throws {
            try launch("office.packing")
            let ready = "!!document.querySelector('main:not([aria-busy])') && "
            let web = try await waitFor(ready + "!!document.querySelector('#first:not([hidden]):enabled')", "開啟行李清單")
            _ = try await web.evaluateJavaScript("""
            (()=>{
                const f=id=>document.getElementById(id);
                f('first').click();
                f('name').value='花蓮週末小旅行';
                f('date').value='2027-03-06';
                f('template').value='weekend';
                f('carryLimit').value=2000;
                f('checkedLimit').value=12000;
                f('save').click();
            })()
            """)
            _ = try await waitFor(ready + "document.querySelectorAll('#items .row').length===6", "新增週末行李")
            _ = try await web.evaluateJavaScript("document.querySelector('#items input').click()")
            _ = try await waitFor(ready + "document.querySelector('#progress').value===1", "勾選已裝物品")
            _ = try await web.evaluateJavaScript("""
            (()=>{
                const f=id=>document.getElementById(id);
                f('add').click();
                f('name').value='相機鏡頭';
                f('quantity').value=3;
                f('packed').value=1;
                f('grams').value=720;
                f('note').value='相機包內側';
                f('save').click();
            })()
            """)
            _ = try await waitFor(ready + "document.querySelector('#progress').value===2 && !!document.querySelector('#carry.over') && !!document.querySelector('#items input:indeterminate')", "核對部分裝箱和限重")
            try await capture(web, "packing-main")
            _ = try await web.evaluateJavaScript("document.querySelector('#items .row:last-child button').click()")
            _ = try await waitFor("!!document.querySelector('#editor[open]') && document.querySelector('#name').value==='相機鏡頭'", "編輯物品")
            try await capture(web, "packing-editor")
            _ = try await web.evaluateJavaScript("""
            (()=>{
                const f=id=>document.getElementById(id);
                f('cancel').click();
                f('duplicate').click();
                f('name').value='下次旅行';
                f('save').click();
            })()
            """)
            _ = try await waitFor(ready + "document.querySelector('#trips').length===2 && document.querySelector('#progress').value===0 && document.querySelectorAll('#items .row').length===7", "複製行李並重設裝箱進度")
            _ = try await web.evaluateJavaScript("""
            (()=>{const s=document.querySelector('#trips');s.selectedIndex=1;s.dispatchEvent(new Event('change'))})()
            """)
            _ = try await waitFor(ready + "document.querySelector('#progress').value===2", "確認原旅程進度")
        }

        func checkOccasions() async throws {
            try launch("office.occasions")
            let ready = "!!document.querySelector('main:not([aria-busy])') && "
            let web = try await waitFor(ready + "!!document.querySelector('#leap') && !!document.querySelector('#empty:not([hidden])')", "開啟紀念日與倒數")
            for (i, name) in ["搬進新家", "小晴生日", "花蓮小旅行", "閱讀社成立", "看展覽"].enumerated() {
                _ = try await web.evaluateJavaScript("""
                (()=>{
                    const f=id=>document.getElementById(id), n=\(i);
                    f('add').click();
                    f('name').value='\(name)';
                    f('kind').value=['anniversary','birthday','once','anniversary','once'][n];
                    const d=f('date');
                    d.stepUp([0,3,6,15,28][n]);
                    const years=[5,25,0,3,0][n];
                    if(years && !d.value.endsWith('-02-29'))d.value=(Number(d.value.slice(0,4))-years)+d.value.slice(4);
                    f('daybook').checked=n<2;
                    f('note').value='私人備註只留在原程式';
                    f('save').click();
                })()
                """)
                _ = try await waitFor(ready + "document.querySelectorAll('#items .row').length===\(i+1)", "儲存紀念日第 \(i+1) 筆")
            }
            try await capture(web, "occasions")
            _ = try await web.evaluateJavaScript("document.querySelector('#items .birthday').click()")
            _ = try await waitFor("!!document.querySelector('#editor[open] #daybook:checked')", "編輯生日")
            try await capture(web, "occasion-editor")
            _ = try await web.evaluateJavaScript("document.querySelector('#cancel').click()")
            try launch("office.daybook")
            let overview = try await waitFor(ready + "!!document.querySelector('#source option[value=occasions]')", "查看總覽來源")
            _ = try await overview.evaluateJavaScript("""
                (()=>{const s=document.querySelector('#source');s.value='occasions';s.dispatchEvent(new Event('change'))})()
                """)
            _ = try await waitFor(ready + "document.querySelectorAll('[data-source=occasions]').length===2 && document.body.innerText.includes('小晴生日') && !document.body.innerText.includes('私人備註') && !document.body.innerText.includes('花蓮小旅行')", "只列出已分享的日期")
            try await capture(overview, "occasions-daybook")
            _ = try await overview.evaluateJavaScript("document.querySelector('[data-source=occasions] .open').click()")
            let reopened = try await waitFor(ready + "document.querySelectorAll('#items .row').length===5 && !!document.querySelector('#leap')", "從總覽開啟已儲存資料", excluding: web)
            _ = try await reopened.evaluateJavaScript("document.querySelector('#items .birthday').click(); document.querySelector('#daybook').checked=false; document.querySelector('#save').click()")
            _ = try await waitFor(ready + "!!document.querySelector('#items .birthday') && !document.querySelector('#items .birthday .meta svg') && !document.querySelector('#editor[open]')", "關閉生日分享")
            try launch("office.daybook")
            _ = try await waitFor(ready + "document.querySelectorAll('[data-source=occasions]').length===1 && document.querySelector('[data-source=occasions]').innerText.includes('搬進新家')", "關閉分享後再查總覽")
        }

        func checkHabits() async throws {
            try launch("office.habits")
            let ready = "!!document.querySelector('main:not([aria-busy])') && "
            let web = try await waitFor(ready + "!!document.querySelector('#add:enabled') && !document.getElementById('empty').hidden", "開啟習慣追蹤")
            for (i, title) in ["晨間散步","閱讀二十分鐘","整理工作桌","記錄今日開支"].enumerated() {
                _ = try await web.evaluateJavaScript("""
                (()=>{
                    const f=id=>document.getElementById(id), n=\(i);
                    f('add').click();
                    const start=new Date(f('today').dateTime+'T00:00:00Z');
                    start.setUTCDate(start.getUTCDate()-14);
                    f('since').value=start.toISOString().slice(0,10);
                    f('name').value='\(title)';
                    f('daybook').checked=n===0;
                    if(n===2)for(const b of document.querySelectorAll('#days input'))b.checked=b.value%2===1;
                    f('save').click();
                })()
                """)
                _ = try await waitFor(ready + "document.querySelectorAll('#items .row').length===\(i+1)", "新增習慣第 \(i+1) 筆")
            }
            for (index, row) in [1, 3].enumerated() {
                _ = try await web.evaluateJavaScript("document.querySelector('#items .row:nth-child(\(row+1)) .current .tick').click()")
                _ = try await waitFor(ready + "document.querySelectorAll('#items .current .done').length===\(index+1)", "記錄今天完成")
            }
            _ = try await web.evaluateJavaScript("document.getElementById('earlier').click()")
            _ = try await waitFor(ready + "!document.querySelector('#items .current')", "翻到上週")
            for (i, column) in [0, 1, 2, 4].enumerated() {
                _ = try await web.evaluateJavaScript("document.querySelectorAll('#items .row:first-child .tick')[\(column)].click()")
                _ = try await waitFor(ready + "document.querySelectorAll('#items .done').length===\(i+1)", "補登上週")
            }
            try await capture(web, "habits-week")
            _ = try await web.evaluateJavaScript("document.getElementById('now').click()")
            _ = try await waitFor(ready + "document.querySelectorAll('#items .current .done').length===2", "回本週對照打卡")
            try await capture(web, "habits")
            _ = try await web.evaluateJavaScript("document.querySelector('#items .edit').click()")
            _ = try await waitFor("!!document.querySelector('#editor[open] #daybook:checked')", "查看習慣排程")
            try await capture(web, "habits-editor")
            _ = try await web.evaluateJavaScript("document.getElementById('cancel').click()")
            try launch("office.daybook")
            let overview = try await waitFor(ready + "!!document.querySelector('option[value=habits]')", "開啟今日總覽")
            _ = try await overview.evaluateJavaScript("""
                (()=>{const select=document.querySelector('#source');select.value='habits';select.dispatchEvent(new Event('change'))})()
                """)
            _ = try await waitFor(ready + "document.querySelectorAll('[data-source=habits]').length===7 && document.querySelector('[data-source=habits]').innerText.includes('晨間散步')", "核對總覽只顯示指定習慣")
            try await capture(overview, "habits-daybook")
            _ = try await overview.evaluateJavaScript("document.querySelector('[data-source=habits] .open').click()")
            // 原本的習慣視窗仍可能在背景顯示同一份資料。只操作從總覽開啟的頁面。
            let reopened = try await waitFor(ready + "document.querySelectorAll('#items .current .done').length===2", "從總覽重開習慣追蹤", excluding: web)
            _ = try await reopened.evaluateJavaScript("document.querySelector('#items .row .current .tick').click()")
            _ = try await waitFor(ready + "document.querySelectorAll('#items .current .done').length===3", "完成總覽內的習慣")
            try launch("office.daybook")
            _ = try await waitFor(ready + "document.querySelectorAll('[data-source=habits]').length===6", "確認今日打卡後總覽只剩接下來六天")
        }

        func checkLending() async throws {
            try launch("office.lending")
            let ready = "!!document.querySelector('main:not([aria-busy])') && "
            let web = try await waitFor(ready + "!!document.querySelector('#add:enabled') && !document.getElementById('empty').hidden", "開啟物品借還")
            for (index, name) in ["相機腳架","行動投影機","錄音筆","USB-C 轉接頭"].enumerated() {
                _ = try await web.evaluateJavaScript("""
                (()=>{
                    const f=id=>document.getElementById(id), n=\(index);
                    f('add').click();
                    const day=days=>{const d=new Date(f('today').dateTime+'T00:00:00Z');
                        d.setUTCDate(d.getUTCDate()+days);return d.toISOString().slice(0,10)};
                    f('name').value='\(name)';
                    f('person').value=['林怡君','攝影社','設計組','陳柏宇'][n];
                    f('side').value=n===1?'borrowed':'lent';
                    f('quantity').value=[3,1,2,6][n];f('unit').value=['支','台','支','個'][n];
                    f('note').value=['附收納袋','活動結束後歸還','訪談錄音','會議室備用'][n];
                    f('begin').value=day(-8);
                    f('begin').dispatchEvent(new Event('input',{bubbles:true}));
                    f('due').value=n===3?'':day([-1,0,4][n]);
                    f('save').click();
                })()
                """)
                _ = try await waitFor(ready + "document.querySelectorAll('#items tr').length===\(index+1)", "新增借還第 \(index+1) 筆")
            }
            _ = try await web.evaluateJavaScript("document.querySelector('#items td button').click();document.getElementById('amount').value=1;document.getElementById('record').click()")
            _ = try await waitFor(ready + "document.querySelector('#items tr').innerText.includes('2 / 3')", "部分歸還後核對餘量")
            try await capture(web, "lending")
            _ = try await web.evaluateJavaScript("document.querySelector('#items .link').click()")
            _ = try await waitFor(ready + "!!document.querySelector('#details[open]') && document.querySelector('#log li').innerText.includes('1 支')", "展開歸還紀錄")
            try await capture(web, "lending-history")
            _ = try await web.evaluateJavaScript("document.getElementById('undo').click();document.getElementById('proceed').click()")
            _ = try await waitFor(ready + "document.querySelector('#items tr').innerText.includes('3 / 3')", "撤回歸還後恢復未還數量")
            _ = try await web.evaluateJavaScript("document.querySelector('#items td button').click();document.getElementById('record').click()")
            _ = try await waitFor(ready + "document.querySelectorAll('#items tr').length===1 && document.querySelector('#items tr').innerText.includes('0 / 3')", "全部歸還後確認已還清分類")
            try await capture(web, "lending-closed")
        }

        func checkInventory() async throws {
            guard state.linuxDesktop?.send(["app-library", 73, "office.inventory", "zh-TW"]) == true else { throw SmokeError.event }
            try launch("office.inventory")
            let ready = "document.querySelector('main:not([aria-busy])') !== null && "
            let web = try await waitFor(ready + "!!document.querySelector('#add:enabled') && !document.getElementById('empty').hidden", "開啟物品庫存")
            for (index, lot) in ["未標效期", "B02", "A01", "舊批"].enumerated() {
                _ = try await web.evaluateJavaScript("""
                    (()=>{
                        const field = id => document.getElementById(id);
                        field('add').click();
                        const day = new Date(field('date').dateTime+'T00:00:00Z');
                        day.setUTCDate(day.getUTCDate()+[0,14,2,-1][\(index)]);
                        field('name').value='濾掛咖啡';
                        field('lot').value='\(lot)';
                        field('place').value='茶水間';
                        field('unit').value='包';
                        field('quantity').value=[10,8,2,1][\(index)];
                        if (\(index)) field('expires').value=day.toISOString().slice(0,10);
                        field('save').click()
                    })()
                    """)
                _ = try await waitFor(ready + "document.querySelectorAll('#items li').length === \(index+1)", "入庫第 \(index+1) 批")
            }
            _ = try await web.evaluateJavaScript("""
                document.querySelector('#items .pick').click();
                document.getElementById('amount').value=5;
                document.getElementById('preview').click()
                """)
            _ = try await waitFor(ready + "document.querySelectorAll('#plan li').length===2 && document.querySelector('#plan li').innerText.includes('A01') && !!document.querySelector('#withdraw:enabled')", "依效期預覽領用")
            try await capture(web, "inventory-pick")
            _ = try await web.evaluateJavaScript("document.getElementById('withdraw').click()")
            _ = try await waitFor(ready + "Array.from(document.querySelectorAll('#items .quantity'),q=>q.innerText).join(',')==='1 包,5 包,10 包,0 包'", "領用後核對四批數量")
            try await capture(web, "inventory")
            _ = try await web.evaluateJavaScript("""
                (()=>{
                    document.querySelector('#stocktake').click()
                    const inputs = document.querySelectorAll('#countRows input')
                    for (const [index,qty] of [[1,4],[2,10],[3,3]]) {
                        inputs[index].value=qty
                        inputs[index].dispatchEvent(new Event('input',{bubbles:true}))
                    }
                })()
                """)
            _ = try await waitFor("!!document.querySelector('#counting[open] input')", "跨批輸入實際數量")
            try await capture(web, "inventory-count")
            _ = try await web.evaluateJavaScript("document.getElementById('countReview').click()")
            _ = try await waitFor(ready + "!!document.querySelector('#countApply:enabled:not([hidden])') && Array.from(document.querySelectorAll('#countRows tr'),r=>r.lastChild.textContent).join(',')==='-1,0,+3'", "核對盤盈、盤虧與相符批次")
            try await capture(web, "inventory-review")
            _ = try await web.evaluateJavaScript("document.getElementById('countApply').click()")
            _ = try await waitFor(ready + "!document.querySelector('dialog[open]') && Array.from(document.querySelectorAll('#items .quantity'),q=>q.innerText).join(',')==='1 包,3 包,4 包,10 包'", "核對盤點後批次排序與數量")
            try await capture(web, "inventory-counted")
        }

        func checkContactsMerge() async throws {
            try launch("office.contacts")
            let ready = "document.querySelector('main:not([aria-busy])') !== null && "
            let web = try await waitFor(ready + "!!document.getElementById('noRows')", "開啟空白通訊錄")
            for (index, name) in ["林若晴", "林若晴 Sunny"].enumerated() {
                _ = try await web.evaluateJavaScript("""
                    (()=>{
                        const el=id=>document.getElementById(id);
                        el('add').click();
                        const f=el('form').elements;
                        f.name.value='\(name)';
                        f.phone.value=\(index) ? '02 2345 6789' : '(02)2345-6789';
                        f.organization.value=\(index) ? '日和設計工作室' : '日和設計';
                        f.email.value=\(index) ? 'sunny@example.test' : '';
                        f.note.value=\(index) ? '週五遠端工作。' : '平日下午方便聯絡。';
                        f.favorite.checked=\(index)===0;
                        el('save').click();
                    })()
                    """)
                _ = try await waitFor(ready + "document.querySelectorAll('.rowButton').length === \(index + 1) && document.getElementById('who').textContent === '\(name)'", "新增第 \(index + 1) 位聯絡人")
            }
            _ = try await web.evaluateJavaScript("document.getElementById('compare').click()")
            _ = try await waitFor(ready + "!!document.querySelector('#merge[open] #merge-name-other')", "比較重複聯絡人")
            _ = try await web.evaluateJavaScript("""
                document.getElementById('merge-name-other').click();
                document.getElementById('merge-organization-keep').click()
                """)
            try await capture(web, "contacts-compare")
            _ = try await web.evaluateJavaScript("document.getElementById('mergeReview').click()")
            _ = try await waitFor(ready + "!!document.querySelector('#merge[open] #mergeSave:not([hidden])') && document.getElementById('mergeResult').textContent.includes('平日下午')", "核對合併預覽")
            try await capture(web, "contacts-preview")
            _ = try await web.evaluateJavaScript("document.getElementById('mergeSave').click()")
            _ = try await waitFor(ready + """
                document.querySelectorAll('.rowButton').length===1 && !document.getElementById('merge').open &&
                document.getElementById('who').textContent==='林若晴' && document.getElementById('notice').hidden &&
                document.getElementById('org').textContent==='日和設計工作室' &&
                document.getElementById('star').getAttribute('aria-pressed')==='true' &&
                ['Sunny','平日下午','週五遠端','sunny@example.test'].every(t=>document.getElementById('fields').textContent.includes(t))
                """, "確認合併後只留一筆並保留兩筆內容")
            try await capture(web, "contacts-merged")
        }

        func checkTasksBatch() async throws {
            try launch("office.tasks")
            let ready = "document.querySelector('main:not([aria-busy])') !== null && "
            let tasks = try await waitFor(ready + "document.querySelector('#add:enabled') && !document.getElementById('empty').hidden", "開啟空白待辦清單")
            _ = try await tasks.evaluateJavaScript("""
                document.getElementById('add').click();
                document.getElementById('titles').value = ['核對需求','排定訪談','彙整文件','設計版面','確認時程','檢查翻譯','測試同步','準備簡報','交接紀錄'].join('\\n');
                document.getElementById('save').click()
                """)
            _ = try await waitFor(ready + "document.querySelectorAll('#items li').length === 8", "新增待辦")
            _ = try await tasks.evaluateJavaScript("""
                document.getElementById('select').click();
                document.querySelector('#items label').click();
                document.getElementById('next').click()
                """)
            _ = try await waitFor(ready + "document.querySelectorAll('#items li').length === 1", "跨頁選取")
            _ = try await tasks.evaluateJavaScript("""
                document.getElementById('selectPage').click();
                document.getElementById('editBatch').click();
                for (const id of ['priority','completion']) {
                    const field = document.getElementById(id);
                    field.value = 'yes'; field.dispatchEvent(new Event('change', {bubbles:true}));
                }
                """)
            _ = try await waitFor("document.querySelectorAll('#review li').length === 2", "核對跨頁選取內容")
            try await capture(tasks, "tasks-batch")
            _ = try await tasks.evaluateJavaScript("document.getElementById('saveBatch').click()")
            _ = try await waitFor(ready + "document.querySelectorAll('#items li').length === 7", "批次完成")
            _ = try await tasks.evaluateJavaScript("document.querySelector('[data-view=done]').click()")
            _ = try await waitFor(ready + "document.querySelectorAll('#items li.finished .star[aria-pressed=true]').length === 2", "核對完成和重要標記")
            try await capture(tasks, "tasks-result")
            _ = try await tasks.evaluateJavaScript("""
                document.querySelector('[data-view=recurring]').click()
                """)
            _ = try await waitFor(ready + "document.getElementById('empty').hidden===false", "開啟重複清單")
            _ = try await tasks.evaluateJavaScript("""
                document.getElementById('add').click();
                document.getElementById('titles').value = '月底盤點';
                document.getElementById('group').value = '工作';
                document.getElementById('due').value = '2096-01-31';
                document.getElementById('repeat').value = 'monthly';
                document.getElementById('repeat').dispatchEvent(new Event('change'));
                """)
            try await capture(tasks, "tasks-repeat-edit")
            _ = try await tasks.evaluateJavaScript("document.getElementById('save').click()")
            _ = try await waitFor(ready + "document.querySelector('#items').innerText.includes('2096-01-31')", "新增每月待辦")
            _ = try await tasks.evaluateJavaScript("document.querySelector('[data-view=recurring]').click()")
            _ = try await waitFor(ready + "document.querySelectorAll('#items li').length===1 && document.querySelector('#items').innerText.includes('2096-01-31')", "僅列重複待辦")
            for date in ["2096-02-29","2096-03-31"] {
                _ = try await tasks.evaluateJavaScript("document.querySelector('#items input').click()")
                _ = try await waitFor(ready + "document.querySelectorAll('#items li').length===1 && document.querySelector('#items').innerText.includes('\(date)') && document.querySelector('#status').innerText.includes('\(date)')", "核對下一期到期日 " + date)
            }
            try await capture(tasks, "tasks-repeat")
            _ = try await tasks.evaluateJavaScript("document.querySelector('[data-view=all]').click()")
            _ = try await waitFor(ready + "document.querySelectorAll('#items li.finished').length===2 && document.querySelectorAll('#items li:not(.finished)').length===1", "每個已完成日期各留一筆紀錄")
            try await capture(tasks, "tasks-series")
        }

        switch phase {
        case "directory-space-a": return try await checkDirectorySpace()
        case "context-compare-a": return try await checkContextCompare()
        case "scene-idle-a": return try await checkSceneIdle()
        case "app-preview-a", "mahjong-a", "mahjong-preview-a": return try await checkAppOrMahjong()
        case "flow-retry-a", "flow-conditions-a": return try await checkFlowExecution()
        case "calendar-import-a": return try await checkCalendarImport()
        case "web-rectangles-a": return try await checkWebRectangles()
        case "env-compare-a": return try await checkEnvCompare()
        case "web-idle-a":
            try await openCalendarAlongside()
            return try await checkSchemaMigration()
        case "sheet-distinct-a": return try await checkSheetDistinct()
        case "sheet-split-a": return try await checkSheetSplit()
        case "sheet-special-a": return try await checkSheetSpecial()
        case "table-stack-a": return try await checkTableStack()
        case "test-stability-a": return try await checkTestStability()
        case "trace-report-a": return try await checkTraceReport()
        case "har-report-a": return try await checkHarReport()
        case "coverage-report-a": return try await checkCoverageReport()
        case "junit-report-a": return try await checkJunitReport()
        case "schema-migration-a": return try await checkSchemaMigration()
        case "expense-claim-a", "sales-quote-a": return try await checkExpenseOrQuote()
        case "team-plan-a": return try await checkTeamPlan()
        case "shift-plan-a": return try await checkShiftPlan()
        case "purchase-plan-a": return try await checkPurchasePlan()
        case "subscriptions-a": return try await checkSubscriptions()
        case "daybook-a": return try await checkDaybook()
        case "matter-a": return try await checkMatter()
        case "shopping-a": return try await checkShopping()
        case "packing-a": return try await checkPacking()
        case "occasions-a": return try await checkOccasions()
        case "habits-a": return try await checkHabits()
        case "lending-a": return try await checkLending()
        case "inventory-a": return try await checkInventory()
        case "contacts-merge-a": return try await checkContactsMerge()
        case "tasks-batch-a": return try await checkTasksBatch()
        default: break
        }
        try launch("office.calendar")
        let calendar = try await waitFor("document.querySelector('#grid .cell') != null && document.getElementById('status').textContent === t[24]", "開啟本機日曆")
        for (title, time, category, offset) in [("專案進度同步","09:30",0,0),("設計評審","14:00",1,0),("部門會議","10:00",2,1),("家人聚餐","18:00",3,2)] {
            _ = try await calendar.callAsyncJavaScript("""
                document.getElementById('today').click();
                document.getElementById('add').click();
                const f = document.getElementById('form');
                document.getElementById('name').value = title;
                const date = today(); date.setDate(date.getDate() + offset);
                const allDay = document.getElementById('all-day');
                if (allDay.checked) allDay.click();
                const when = document.getElementById('when');
                when.value = key(date) + 'T' + time;
                when.dispatchEvent(new Event('input', {bubbles:true}));
                document.getElementById('category').value = category;
                f.requestSubmit();
                """,arguments: ["title":title,"time":time,"category":category,"offset":offset], in: nil, contentWorld: .page)
            _ = try await waitFor("""
                !document.getElementById('editor').open &&
                events.some(e=>e.title==='\(title)' && e.time==='\(time)' && e.category===\(category))
                """, "儲存日曆行程與時間")
        }
        _ = try await calendar.evaluateJavaScript("document.getElementById('today').click(); document.querySelector('#filters input').click();")
        guard (try await calendar.evaluateJavaScript("!document.querySelector('#grid').innerText.includes('專案進度同步')")) as? Bool == true else { throw SmokeError.event }
        _ = try await calendar.evaluateJavaScript("document.querySelector('#filters input').click(); document.querySelector('#views button:nth-child(2)').click()")
        guard (try await calendar.evaluateJavaScript("document.querySelectorAll('#grid .cell').length===7")) as? Bool == true else { throw SmokeError.event }
        _ = try await calendar.evaluateJavaScript("document.querySelector('#views button:nth-child(3)').click()")
        try await capture(calendar, "calendar")
        _ = try await calendar.evaluateJavaScript("""
            const query = document.getElementById('search');
            query.value = '設計評審'; query.dispatchEvent(new Event('input'));
            """)
        guard (try await calendar.evaluateJavaScript("document.querySelectorAll('.event-chip').length === 1")) as? Bool == true else { throw SmokeError.event }
        _ = try await calendar.evaluateJavaScript("""
            document.getElementById('search').value = '';
            document.getElementById('search').dispatchEvent(new Event('input'));
            document.querySelector('#views button:nth-child(4)').click();
            """)
        guard (try await calendar.evaluateJavaScript("document.querySelectorAll('.years button').length === 12")) as? Bool == true else { throw SmokeError.event }
        _ = try await calendar.evaluateJavaScript("document.querySelector('#views button:nth-child(5)').click()")
        guard (try await calendar.evaluateJavaScript("document.getElementById('detail').innerText.includes('設計評審')")) as? Bool == true else { throw SmokeError.event }
        _ = try await calendar.evaluateJavaScript("document.querySelector('#views button:nth-child(3)').click()")
        let calendarFrame = calendar.frame
        calendar.setFrameSize(NSSize(width: 430, height: 570))
        _ = try await waitFor("innerWidth < 500 && getComputedStyle(document.querySelector('.mini-area')).display === 'none' && document.documentElement.scrollWidth <= innerWidth","窄版日曆")
        try await capture(calendar, "calendar-compact")
        calendar.frame = calendarFrame
        let locale = try await calendar.evaluateJavaScript("navigator.language") as? String ?? "zh-TW"
        if let file = ProcessInfo.processInfo.environment["AGENTICOS_NATIVE_SMOKE_WEATHER"] {
            let data = try Data(contentsOf: URL(fileURLWithPath: file))
            var cache = try JSONSerialization.jsonObject(with: data) as? [String:Any] ?? [:]
            cache["locale"] = locale
            cache["updated"] = Int(Date().timeIntervalSince1970)
            let dir = guest.appending(path: "home/agenticos/.local/share/agenticos")
            try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            try JSONSerialization.data(withJSONObject: cache).write(to: dir.appending(path: "weather-cache.json"), options: .atomic)
        }
        try launch("utilities.weather")
        let weather = try await waitFor("document.querySelectorAll('#days li').length===7 && document.querySelectorAll('#hours .hour').length>=6", "顯示逐時與七日預報")
        let celsius = try await weather.evaluateJavaScript("document.getElementById('temp').textContent") as? String
        _ = try await weather.evaluateJavaScript("document.getElementById('f').click()")
        let fahrenheit = try await weather.evaluateJavaScript("document.getElementById('temp').textContent") as? String
        guard let celsius, celsius != "—", let fahrenheit, celsius != fahrenheit else { throw SmokeError.event }
        _ = try await weather.evaluateJavaScript("document.getElementById('c').click()")
        try await capture(weather, "weather")
        let weatherFrame = weather.frame
        weather.setFrameSize(NSSize(width: 430, height: 570))
        _ = try await waitFor("innerWidth < 500 && document.documentElement.scrollWidth <= innerWidth && document.getElementById('metrics').getBoundingClientRect().top >= document.getElementById('days').getBoundingClientRect().bottom", "窄版天氣")
        try await capture(weather, "weather-compact")
        weather.frame = weatherFrame
    }

    private func verifyAssistantWorkspace(canvas: DesktopCanvas, window: NSWindow, state: DesktopWorkspaceState) async throws {
        try await wait { state.linuxDesktop != nil && screenshot(state) != nil }
        guard let size = state.linuxDesktop?.displayMode.logicalSize else { throw SmokeError.noWindow }
        func capture(_ name: String) async throws -> NSBitmapImageRep {
            var frame: NSBitmapImageRep?
            try await wait { frame = screenshot(state); return frame != nil }
            guard let image = frame, let data = image.representation(using: .png, properties: [:])
            else { throw SmokeError.noWindow }
            try data.write(to: root.appending(path: name + ".png"))
            return image
        }
        func changed(_ image: NSBitmapImageRep, in rect: CGRect) -> Bool {
            guard let next = screenshot(state) else { return false }
            var differences = 0
            for y in stride(from: Int(rect.minY), to: Int(rect.maxY), by: 2) {
                for x in stride(from: Int(rect.minX), to: Int(rect.maxX), by: 2) {
                    let px = x*image.pixelsWide/Int(size.width), py = y*image.pixelsHigh/Int(size.height)
                    if next.colorAt(x: px, y: py) != image.colorAt(x: px, y: py) {
                        differences += 1
                        if differences > 22 { return true }
                    }
                }
            }
            return false
        }
        try await Task.sleep(for: .seconds(2))
        state.post(71, "zh-TW")
        state.post(64, "simple")
        try await Task.sleep(for: .milliseconds(500))
        let closedMenu = try await capture("mode-bar")
        try click(24,13,canvas: canvas,window: window)
        try await Task.sleep(for: .milliseconds(450))
        _ = try await capture("mode-menu")
        guard !changed(closedMenu,in: CGRect(x: 52,y: 5,width: 160,height: 20)) else {
            throw SmokeError.wallpaper("開啟選單時，上方狀態列出現額外色帶。")
        }
        // 根選單前兩列為關於及設定，接著是傳統桌面、對話模式與助理模式。
        try click(109,209,canvas: canvas,window: window)
        try await Task.sleep(for: .milliseconds(700))
        guard state.postFrames([(84,""),(73,"review\t整理專案交接"),(73,"planning\t下週工作規劃"),
                                (73,"notes\t會議紀錄摘要"),(67,"review")]) else { throw SmokeError.event }
        try await Task.sleep(for: .milliseconds(500))
        let empty = try await capture("assistant-empty")
        guard state.postFrames([(117,"請幫我整理交接文件，並列出需要確認的事項。"),
                                (97,"## 交接摘要\n目前的資料可分為三部分：\n\n- 專案目標與目前進度\n- 已完成的工作與待辦事項\n- 負責人和相關文件\n\n請提供本週的進度，我可以協助整理成一份清單。"),
                                (117,"先從這週的進度開始。")]) else { throw SmokeError.event }
        // 排除工具列、側邊欄和輸入框。否則工具列按鈕先出現時會誤認對話已畫完。
        let transcript = CGRect(x: size.width*0.35,y: 155,width: size.width*0.55,height: size.height*0.32)
        try await wait { changed(empty,in: transcript) }
        try await Task.sleep(for: .milliseconds(400))
        let populated = try await capture("assistant-workspace")
        // 預設 Dock 圖示 44、格距加 10，兩側各留邊距 8 和內距 5。
        let dockHeight: CGFloat = 44+10+2*(8+5)
        let availableH = size.height-28-dockHeight
        let framed = size.width >= 1000 && availableH >= 560
        let frameLeft = framed ? floor((size.width-min(1520,floor(size.width*0.91)))/2) : 0
        let frameTop = framed ? min(38,max(16,floor(availableH/30))) : 0
        let toolbarY = 28+frameTop+(framed ? 32 : 0)+28
        try click(frameLeft+58,toolbarY,canvas: canvas,window: window)
        let search = CGRect(x: frameLeft+16,y: toolbarY-18,width: 205,height: 88)
        try await wait { changed(populated,in: search) }
        _ = try await capture("assistant-search")
        try key("",code: 53,window: window)
        try await Task.sleep(for: .milliseconds(400))
        let panelBottom = size.height-dockHeight-frameTop
        let input = CGRect(x: size.width*0.26,y: panelBottom-154,width: size.width*0.50,height: 62)
        try click(input.midX,input.midY,canvas: canvas,window: window)
        try await Task.sleep(for: .milliseconds(300))
        guard let focused = screenshot(state) else { throw SmokeError.noWindow }
        for character in "draft" {
            guard let code = Self.macKeys[character] else { throw SmokeError.event }
            try key(String(character),code: code,window: window)
        }
        try await wait { changed(focused,in: input) }
        try await Task.sleep(for: .milliseconds(400))
        let drafted = try await capture("assistant-draft")
        try click(size.width/2-169,size.height-39,canvas: canvas,window: window)
        try await wait { changed(drafted,in: transcript) }
        try await Task.sleep(for: .milliseconds(500))
        _ = try await capture("quick-ask")
        guard let guest = state.current?.installation.guestRoot else { throw SmokeError.noWindow }
        let home = guest.appending(path: "home/agenticos",directoryHint: .isDirectory)
        for name in ["專案文件","會議紀錄","設計素材","歸檔"] {
            try FileManager.default.createDirectory(at: home.appending(path: name),withIntermediateDirectories: true)
        }
        try "交接筆記".write(to: home.appending(path: "專案文件/交接.md"),atomically: true,encoding: .utf8)
        try Data(contentsOf: root.appending(path: "assistant-workspace.png"))
            .write(to: home.appending(path: "操作畫面.png"))
        try "本週工作摘要".write(to: home.appending(path: "本週摘要.txt"),atomically: true,encoding: .utf8)
        state.post(64,"desktop")
        try await Task.sleep(for: .milliseconds(650))
        let desktop = try await capture("files-before")
        try click(size.width/2-80,size.height-39,canvas: canvas,window: window)
        try await wait { changed(desktop,in: transcript) }
        try await Task.sleep(for: .seconds(2))
        let files = try await capture("files-explorer")
        // 沿用 desktop_policy/windows.rs 的置中工作區，點擊第一個資料夾而非側欄。
        let fileWidth = min(1180, max(720, floor(size.width*5/6)))
        let fileHeight = min(820, max(470, floor(availableH*5/6)))
        let fileLeft = floor((size.width-fileWidth)/2)
        let fileTop = 28+floor((availableH-fileHeight)/2)
        let viewRight = fileLeft+fileWidth-14
        let viewY = fileTop+36+38+66
        let folderPoint = CGPoint(x: fileLeft+192+78, y: viewY+68)
        try click(folderPoint.x,folderPoint.y,canvas: canvas,window: window,secondary: true)
        try await wait { changed(files,in: transcript) }
        _ = try await capture("files-menu")
        try key("",code: 53,window: window)
        try await Task.sleep(for: .milliseconds(350))
        let segment: CGFloat = fileWidth - 196 >= 610 ? 88 : 37
        let gridArea = CGRect(x: fileLeft+196,y: viewY+24,width: fileWidth-220,height: 120)
        try click(viewRight-1.5*segment,viewY,canvas: canvas,window: window)
        try await wait { changed(files,in: gridArea) }
        let small = try await capture("files-small-icons")
        try click(viewRight-0.5*segment,viewY,canvas: canvas,window: window)
        try await wait { changed(small,in: gridArea) }
        let list = try await capture("files-list")
        try click(viewRight-2.5*segment,viewY,canvas: canvas,window: window)
        try await wait { changed(list,in: gridArea) }
        let wide = try await capture("files-wide")
        // 視窗至少需要 540 點寬，半幅放不下時以 Ctrl+Super+9 靠左佔三分之二。
        if size.width/2-6 < 540 {
            try key("9",code: 25,modifiers: [.control,.command],window: window)
        } else {
            try key("",code: 123,modifiers: [.control,.command],window: window)
        }
        let sidebar = CGRect(x: fileLeft+12,y: fileTop+80,width: 132,height: 220)
        try await wait { changed(wide,in: sidebar) }
        let compact = try await capture("files-compact")
        try key("",code: 125,modifiers: [.control,.command],window: window)
        try await wait { changed(compact,in: sidebar) }
        try click(folderPoint.x,folderPoint.y,canvas: canvas,window: window)
        try key("\r",code: 36,window: window)
        let cards = CGRect(x: size.width*0.33,y: size.height*0.34,width: size.width*0.43,height: size.height*0.22)
        try await wait { changed(files,in: cards) }
        try await Task.sleep(for: .milliseconds(400))
        let folder = try await capture("files-folder")
        try key("f",code: 3,modifiers: .command,window: window)
        try await wait { changed(folder,in: transcript) }
        _ = try await capture("files-search")
        // 隔離測試環境以掃描快取提供兩筆名稱，實際連線資訊仍由來賓網路介面讀取。
        let wifi = guest.appending(path: "run/agenticos-wifi",directoryHint: .isDirectory)
        try FileManager.default.createDirectory(at: wifi,withIntermediateDirectories: true)
        try "Smoke_Guest\nSmoke_Studio\n".write(to: wifi.appending(path: "networks"),atomically: true,encoding: .utf8)
        try click(size.width-244,13,canvas: canvas,window: window,secondary: true)
        try await Task.sleep(for: .milliseconds(400))
        let menu = try await capture("network-menu")
        try key("",code: 126,window: window)
        try key("",code: 124,window: window)
        try await wait { changed(menu,in: CGRect(x:size.width*0.48,y:45,width:size.width*0.5,height:260)) }
        try await Task.sleep(for: .milliseconds(450))
        _ = try await capture("network-submenu")
        try key("",code: 53,window: window)
        try key("",code: 53,window: window)
        try click(size.width-244,13,canvas: canvas,window: window)
        try await Task.sleep(for: .milliseconds(600))
        let overview = try await capture("network-overview")
        let networkArea = CGRect(x: size.width*0.53,y: 110,width: size.width*0.43,height: 245)
        try click(size.width*0.76,151,canvas: canvas,window: window)
        try await wait { changed(overview,in: networkArea) }
        let detail = try await capture("network-details")
        try key("",code: 53,window: window)
        try await wait { changed(detail,in: networkArea) }
        let back = try await capture("network-return")
        // 客體只提供虛擬乙太網路。測完有線頁面才在隔離目錄登記測試介面，
        // 讓網路設定頁顯示掃描快取，不操作 Mac 的網路介面或發出連線要求。
        let interface = wifi.appending(path: "interface")
        try "eth0\n".write(to: interface,atomically: true,encoding: .utf8)
        defer { try? FileManager.default.removeItem(at: interface) }
        let networkHeight = min(548,max(432,floor(availableH*2/3)))
        try click(size.width*0.58,networkHeight-37,canvas: canvas,window: window)
        try await wait { changed(back,in: networkArea) }
        try await Task.sleep(for: .milliseconds(1400))
        let setup = try await capture("wifi-settings")
        let networkWidth = min(760,max(590,floor(size.width*3/5)))
        let panelX = size.width-networkWidth-12
        try click(panelX+70,186,canvas: canvas,window: window)
        try await wait { changed(setup,in: networkArea) }
        _ = try await capture("wifi-selected")
    }

    private func verifyClipboardPause(state: DesktopWorkspaceState, canvas: DesktopCanvas, window: NSWindow) async throws {
        guard let desktop = state.linuxDesktop, window.makeFirstResponder(canvas) else { throw SmokeError.event }
        func chord(_ codes: Int...) throws {
            for code in codes {
                guard desktop.send(["key", code, 1]) else { throw SmokeError.event }
            }
            for code in codes.reversed() {
                guard desktop.send(["key", code, 0]) else { throw SmokeError.event }
            }
        }
        func capture(_ name: String) async throws -> NSBitmapImageRep {
            try await Task.sleep(for: .milliseconds(600))
            guard let image = screenshot(state), let png = image.representation(using: .png, properties: [:]) else {
                throw SmokeError.noWindow
            }
            try png.write(to: root.appending(path: name + ".png"))
            return image
        }
        // 只用鍵盤切換歷史狀態，避免讀寫主機剪貼簿。
        state.post(71, "zh-TW")
        try await Task.sleep(for: .milliseconds(400))
        try chord(29, 125, 47)
        _ = try await capture("off")
        try chord(28)
        let active = try await capture("active")
        try chord(63)
        let paused = try await capture("paused")
        try chord(42, 63)
        try chord(42, 63)
        try chord(1)
        try await Task.sleep(for: .milliseconds(350))
        try chord(29, 125, 47)
        let timed = try await capture("timed")
        try chord(63)
        let resumed = try await capture("resumed")
        func difference(_ a: NSBitmapImageRep, _ b: NSBitmapImageRep) -> Int {
            guard a.pixelsWide == b.pixelsWide, a.pixelsHigh == b.pixelsHigh else { return 0 }
            var total = 0
            for y in stride(from: 50, to: a.pixelsHigh - 40, by: 3) {
                for x in stride(from: 10, to: a.pixelsWide - 10, by: 3) {
                    if a.colorAt(x: x, y: y) != b.colorAt(x: x, y: y) { total += 1 }
                }
            }
            return total
        }
        let delta = difference(active, paused)
        guard delta > 100, difference(paused, timed) > 20,
              difference(resumed, active) < delta / 2 else { throw SmokeError.event }
    }

    private func verifyFocusCycle(state: DesktopWorkspaceState, canvas: DesktopCanvas, window: NSWindow) async throws {
        guard let desktop = state.linuxDesktop, window.makeFirstResponder(canvas) else { throw SmokeError.event }
        let left = Int(desktop.displayMode.logicalSize.width) - 256
        let top = 28 + 16 + 64
        func tap(_ x: Int, _ y: Int) throws {
            try click(CGFloat(left + x), CGFloat(top + y), canvas: canvas, window: window)
        }
        func capture(_ name: String) async throws -> NSBitmapImageRep {
            try await Task.sleep(for: .milliseconds(200))
            desktop.sendPointer(x: 0.5, y: 0.65, down: false, secondary: false)
            try await Task.sleep(for: .milliseconds(450))
            guard let image = screenshot(state), let png = image.representation(using: .png, properties: [:]) else {
                throw SmokeError.noWindow
            }
            try png.write(to: root.appending(path: name + ".png"))
            return image
        }
        func delta(_ first: NSBitmapImageRep, _ second: NSBitmapImageRep, _ x: Range<Int>, _ y: Range<Int>) -> Int {
            var count = 0
            for row in y {
                for col in x {
                    if first.colorAt(x: left+col, y: top+row) != second.colorAt(x: left+col, y: top+row) { count += 1 }
                }
            }
            return count
        }
        state.post(71, "zh-TW")
        state.post(64, "desktop")
        try await Task.sleep(for: .seconds(2))
        let initial = try await capture("single")
        try tap(118, 15)
        let cycle = try await capture("cycle")
        try tap(22, 103)
        let running = try await capture("running")
        try tap(22, 103)
        let paused = try await capture("paused")
        try tap(53, 103)
        let reset = try await capture("reset")
        try tap(118, 15)
        let single = try await capture("restored")
        let button = 95..<141, line = 5..<25
        let change = delta(initial, cycle, button, line)
        guard change > 150, delta(cycle, running, button, line) > 150,
              delta(running, paused, 9..<34, 93..<114) > 20,
              delta(reset, cycle, button, line) < change/3,
              delta(single, initial, button, line) < change/3 else {
            throw SmokeError.wallpaper("番茄鐘的模式、輪次或暫停圖示未依序切換。")
        }
    }

    private func verifyTimerPresets(state: DesktopWorkspaceState, canvas: DesktopCanvas, window: NSWindow) async throws {
        guard let desktop = state.linuxDesktop, let guest = state.current?.installation.guestRoot,
              window.makeFirstResponder(canvas) else { throw SmokeError.event }
        let folder = guest.appending(path: "etc/agenticos").resolvingSymlinksInPath()
        let presets = folder.appending(path: "timer-presets.state")
        let timers = folder.appending(path: "timers.state")
        guard folder.path.hasPrefix(root.resolvingSymlinksInPath().path + "/"),
              !FileManager.default.fileExists(atPath: presets.path),
              !FileManager.default.fileExists(atPath: timers.path) else { throw SmokeError.event }
        func press(_ code: Int) throws {
            guard desktop.send(["key", code, 1]), desktop.send(["key", code, 0]) else { throw SmokeError.event }
        }
        func capture(_ name: String) async throws {
            try await Task.sleep(for: .milliseconds(600))
            guard let png = screenshot(state)?.representation(using: .png, properties: [:]) else { throw SmokeError.noWindow }
            try png.write(to: root.appending(path: name + ".png"))
        }
        state.post(71, "zh-TW")
        try await Task.sleep(for: .milliseconds(400))
        try click(desktop.displayMode.logicalSize.width - 32, 13, canvas: canvas, window: window)
        try await Task.sleep(for: .milliseconds(300))
        try press(64) // F6 切到碼表，再切到倒數。
        try press(64)
        for _ in 0..<4 { try press(15) }
        try press(28) // 選三分鐘。
        try press(105) // 從開始鍵往左進入名稱欄。
        for code in [20, 18, 30, 15] { try press(code) } // tea，Tab 回到開始鍵。
        try await Task.sleep(for: .milliseconds(600))
        for _ in 0..<8 { try press(15) }
        try press(28)
        try await Task.sleep(for: .milliseconds(800))
        try await capture("choose-slot")
        try press(28)
        try await wait { (try? String(contentsOf: presets, encoding: .utf8)) == "v1\n1\t180\ttea\n" }
        try press(15)
        try press(28) // 清空草稿時長，再從第一格取回。
        for _ in 0..<3 { try press(15) }
        try press(28)
        try press(28)
        try await wait {
            guard let file = try? String(contentsOf: timers, encoding: .utf8) else { return false }
            return file.contains("\n1\t180\t") && file.hasSuffix("\ttea\n")
        }
        try await capture("running")
        for _ in 0..<9 { try press(15) }
        try press(28)
        try press(28)
        try await wait { (try? String(contentsOf: presets, encoding: .utf8)) == "v1\n" }
        try await capture("restored")
    }

    private func captureMahjongPanel(_ state: DesktopWorkspaceState) async throws {
        // WebKit 完成排版時客體可能仍停在載入頁。等待面板中央出現足夠的深綠牌桌底色。
        var frame: NSBitmapImageRep?
        try await wait {
            guard let image = screenshot(state) else { return false }
            var felt = 0
            for y in 5..<15 {
                for x in 5..<15 {
                    guard let c = image.colorAt(x: x * image.pixelsWide / 20, y: y * image.pixelsHigh / 20)?
                        .usingColorSpace(.deviceRGB) else { continue }
                    if c.redComponent < 0.16 && c.greenComponent > c.redComponent + 0.06 &&
                        c.greenComponent > c.blueComponent && c.greenComponent < 0.5 { felt += 1 }
                }
            }
            guard felt >= 10 else { return false }
            frame = image
            return true
        }
        guard let png = frame?.representation(using: .png, properties: [:]) else { throw SmokeError.noWindow }
        try png.write(to: root.appending(path: "mahjong-panel.png"), options: .atomic)
    }

    private func screenshot(_ state: DesktopWorkspaceState) -> NSBitmapImageRep? {
        guard let video = state.linuxDesktop?.video else { return nil }
        let stride = video.width * 4
        var pixels = Data(count: stride * video.height)
        guard pixels.withUnsafeMutableBytes({ aos_metal_copy_pixels(video.queue, $0.baseAddress, $0.count) })
        else { return nil }
        let bitmap = CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.noneSkipFirst.rawValue
        guard let provider = CGDataProvider(data: pixels as CFData),
              let image = CGImage(width: video.width, height: video.height, bitsPerComponent: 8,
                                  bitsPerPixel: 32, bytesPerRow: stride, space: CGColorSpaceCreateDeviceRGB(),
                                  bitmapInfo: CGBitmapInfo(rawValue: bitmap), provider: provider, decode: nil,
                                  shouldInterpolate: false, intent: .defaultIntent) else { return nil }
        return NSBitmapImageRep(cgImage: image)
    }

    private func openThemeSettings(canvas: DesktopCanvas, window: NSWindow, size: CGSize) async throws {
        try click(size.width*0.5, size.height*0.78, canvas: canvas, window: window, secondary: true)
        try await Task.sleep(for: .milliseconds(300))
        try key("", code: 126, window: window)
        try key("\r", code: 36, window: window)
        try await Task.sleep(for: .milliseconds(700))
    }

    private func restoreThemeWidget(canvas: DesktopCanvas, window: NSWindow, state: DesktopWorkspaceState) async throws {
        guard let desktop = state.linuxDesktop, let guest = state.current?.installation.guestRoot else { throw SmokeError.noWindow }
        let profile = guest.appending(path: "home/agenticos/.local/state/agenticos/theme")
        func stored(_ mask: Int) -> Bool {
            (try? String(contentsOf: profile, encoding: .utf8).contains("\t\(mask)\tdevice,network,clock,")) == true
        }
        guard stored(127 & ~(1 << Int(THEME_WIDGET_DEVICE.rawValue))) else { throw SmokeError.wallpaper("重啟後的小工具排列或移除狀態不符。") }
        state.post(64, "desktop")
        try await Task.sleep(for: .seconds(2))
        try await openThemeSettings(canvas: canvas, window: window, size: desktop.displayMode.logicalSize)
        let beforeWidgets = 3 * Int(THEME_PRESET_COUNT.rawValue) + 1 + 3
        for _ in 0..<(beforeWidgets + Int(THEME_WIDGET_DEVICE.rawValue)) {
            try key("\t", code: 48, window: window)
        }
        try key("\r", code: 36, window: window)
        try await wait { stored(127) }
    }

    private func verifyThemeComponents(canvas: DesktopCanvas, window: NSWindow, state: DesktopWorkspaceState) async throws {
        guard let desktop = state.linuxDesktop, let installation = state.current?.installation else { throw SmokeError.noWindow }
        let profile = installation.guestRoot.appending(path: "home/agenticos/.local/state/agenticos/theme")
        state.post(64, "desktop")
        let size = desktop.displayMode.logicalSize
        let presets = [
            ("classic", 0xf7f9fc), ("workbench", 0x151c26), ("studio", 0xfbf8f4), ("midnight", 0x071018),
        ]
        func save(_ image: NSBitmapImageRep, _ name: String) throws {
            guard let data = image.representation(using: .png, properties: [:]) else { throw SmokeError.noWindow }
            try data.write(to: root.appending(path: name + ".png"))
        }
        func matches(_ image: NSBitmapImageRep, _ x: CGFloat, _ y: CGFloat, _ rgb: Int) -> Bool {
            let px = Int(x * CGFloat(image.pixelsWide) / size.width)
            let py = Int(y * CGFloat(image.pixelsHigh) / size.height)
            guard px >= 0, py >= 0, px < image.pixelsWide, py < image.pixelsHigh,
                  let c = image.colorAt(x: px, y: py)?.usingColorSpace(.deviceRGB) else { return false }
            return abs(Int((c.redComponent*255).rounded()) - ((rgb >> 16) & 255)) <= 2 &&
                abs(Int((c.greenComponent*255).rounded()) - ((rgb >> 8) & 255)) <= 2 &&
                abs(Int((c.blueComponent*255).rounded()) - (rgb & 255)) <= 2
        }
        func frame(_ name: String, when ready: (NSBitmapImageRep) -> Bool) async throws {
            var result: NSBitmapImageRep?
            do {
                try await wait {
                    guard let image = screenshot(state), ready(image) else { return false }
                    result = image
                    return true
                }
            } catch {
                if let image = screenshot(state) { try save(image, name + "-failure") }
                throw SmokeError.wallpaper("畫面未顯示預期的主題元件（" + name + "）。")
            }
            guard let result else { throw SmokeError.noWindow }
            try save(result, name)
        }
        func hasWindow(_ image: NSBitmapImageRep, _ background: Int) -> Bool {
            var hits = 0
            for y in stride(from: 0.32, through: 0.70, by: 0.07) {
                for x in stride(from: 0.30, through: 0.72, by: 0.06) {
                    if matches(image, size.width*x, size.height*y, background) { hits += 1 }
                }
            }
            return hits >= 7
        }
        try await Task.sleep(for: .seconds(2))
        for (index, theme) in presets.enumerated() {
            let (preset, background) = theme
            let expected = ["v1", preset, preset]
            try await openThemeSettings(canvas: canvas, window: window, size: size)
            for _ in 0..<index { try key("", code: 124, window: window) }
            try key("\r", code: 36, window: window)
            do {
                try await wait {
                    let stored = (try? String(contentsOf: profile, encoding: .utf8)) ?? ""
                    return stored.split(whereSeparator: { $0 == "\t" || $0 == "\n" }).prefix(3).map(String.init) == expected
                }
            } catch {
                if let image = screenshot(state) { try save(image, "settings-" + preset + "-failure") }
                throw SmokeError.wallpaper("主題設定未儲存「" + preset + "」。")
            }
            try await Task.sleep(for: .milliseconds(550))
            try key("", code: 118, modifiers: .option, window: window)
            try await Task.sleep(for: .milliseconds(650))
            try await frame("widget-" + preset) { !hasWindow($0, background) }
            try key("", code: 100, window: window)
            try await Task.sleep(for: .milliseconds(750))
            try await frame("window-" + preset) { hasWindow($0, background) }
            try key("", code: 118, modifiers: .option, window: window)
            try await Task.sleep(for: .milliseconds(450))
        }
        // 極客生活的第一列有四張卡片。用 AppKit 真實的拖曳和放開事件互換前兩個項目。
        let y: CGFloat = 68
        let end = size.width*0.34
        for (type, x) in [(NSEvent.EventType.leftMouseDown, CGFloat(96)), (.leftMouseDragged, end), (.leftMouseUp, end)] {
            let area = canvas.panelRect
            let target = canvas.convert(CGPoint(x: area.minX + area.width*x/size.width,
                                                y: area.minY + area.height*y/size.height), to: nil)
            guard let event = NSEvent.mouseEvent(with: type, location: target, modifierFlags: [], timestamp: 0,
                windowNumber: window.windowNumber, context: nil, eventNumber: 0, clickCount: 1,
                pressure: type == .leftMouseUp ? 0 : 1) else { throw SmokeError.event }
            window.sendEvent(event)
            try await Task.sleep(for: .milliseconds(150))
        }
        try await wait {
            (try? String(contentsOf: profile, encoding: .utf8).contains("device,network,clock,")) == true
        }
        try await Task.sleep(for: .milliseconds(450))
        try click(size.width/4-34, 52, canvas: canvas, window: window)
        try await wait {
            (try? String(contentsOf: profile, encoding: .utf8).contains("\t63\tdevice,network,clock,")) == true
        }
    }

    private func verifyThemes(canvas: DesktopCanvas, window: NSWindow, state: DesktopWorkspaceState,
                              restoring: Bool) async throws {
        guard let guest = state.current?.installation.guestRoot else { throw SmokeError.noWindow }
        let profile = guest.appending(path: "home/agenticos/.local/state/agenticos/theme")
        func stored(_ drawing: String, _ assets: String, effects: Int = 3) -> Bool {
            let suffix = effects == 3 ? "" : "\t\(effects)"
            return (try? String(contentsOf: profile, encoding: .utf8)) == "v1\t\(drawing)\t\(assets)\(suffix)\n"
        }
        func snapshot(_ name: String) async throws {
            var bitmap: NSBitmapImageRep?
            try await wait {
                bitmap = screenshot(state)
                return bitmap != nil
            }
            try bitmap?.representation(using: .png, properties: [:])?.write(to: root.appending(path: "\(name).png"))
        }

        state.post(64, "desktop")
        try await Task.sleep(for: .seconds(2))
        try await snapshot(restoring ? "theme-restored" : "theme-studio")
        if restoring {
            guard stored("studio", "midnight") else { throw SmokeError.consoleOutput }
            return
        }
        let logical = state.linuxDesktop?.displayMode.logicalSize ?? canvas.panelSize
        func openAppearance() async throws {
            try click(logical.width * 0.51, logical.height * 0.68, canvas: canvas, window: window, secondary: true)
            try await Task.sleep(for: .milliseconds(260))
            try key("", code: 126, window: window)
            try key("\r", code: 36, window: window)
            try await Task.sleep(for: .milliseconds(350))
        }
        func closeAppearance() async throws {
            try key("", code: 118, modifiers: .option, window: window)
            try await Task.sleep(for: .milliseconds(600))
        }
        try await openAppearance()
        if phase == "theme-effects-a" {
            try key("\r", code: 36, window: window)
            try await wait { stored("classic", "classic") }
            for _ in 0..<6 { try key("", code: 125, window: window) }
            try await Task.sleep(for: .milliseconds(300))
            try key("\r", code: 36, window: window)
            try await wait { stored("classic", "classic", effects: 7) }
            try await Task.sleep(for: .milliseconds(350))
            try await snapshot("theme-effects-on")
            for index in 0..<3 {
                try key("\r", code: 36, window: window)
                if index < 2 { try key("", code: 126, window: window) }
            }
            do { try await wait { stored("classic", "classic", effects: 0) } }
            catch { throw SmokeError.wallpaper("快速切換後，三個主題特效未全部關閉。") }
            try await Task.sleep(for: .milliseconds(350))
            try await snapshot("theme-effects-off")
            try key("", code: 125, window: window)
            try key("", code: 125, window: window)
            try key("\r", code: 36, window: window)
            try await wait { stored("classic", "classic", effects: 5) }
            try await Task.sleep(for: .milliseconds(450))
            try await snapshot("theme-effects-linked")
            return
        }
        try key("\r", code: 36, window: window)
        try await wait { stored("classic", "classic") }
        try await closeAppearance()
        try await requireWallpaperMotion(state)
        try await snapshot("theme-workstation")
        try await openAppearance()
        try key("", code: 124, window: window)
        try key("", code: 124, window: window)
        try key("\r", code: 36, window: window)
        try await wait { stored("midnight", "midnight") }
        try await Task.sleep(for: .milliseconds(280))
        try await snapshot("theme-midnight-panel")
        try await closeAppearance()
        try await requireWallpaperMotion(state)
        try await snapshot("theme-midnight")
        try await openAppearance()
        try key("", code: 124, window: window)
        try key("", code: 124, window: window)
        try key("", code: 125, window: window)
        try key("", code: 123, window: window)
        try key("\r", code: 36, window: window)
        try await wait { stored("studio", "midnight") }
        try await Task.sleep(for: .milliseconds(280))
        try await snapshot("theme-mixed-panel")
        try await closeAppearance()
        try key("", code: 100, window: window)
        try await wait {
            guard let bitmap = screenshot(state) else { return false }
            return [252, 268, 280].contains { x in
                guard x < bitmap.pixelsWide, bitmap.pixelsHigh > 174,
                      let ink = bitmap.colorAt(x: x, y: 174)?.usingColorSpace(.deviceRGB) else { return false }
                return ink.redComponent < 0.43 && ink.greenComponent < 0.43
            }
        }
        try await snapshot("theme-app-catalog")
    }

    private func wallpaperSignature(_ state: DesktopWorkspaceState) -> [UInt32]? {
        guard let bitmap = screenshot(state) else { return nil }
        return [0.48, 0.59, 0.68, 0.77, 0.89, 0.93].flatMap { y in
            [0.10, 0.16, 0.29, 0.42, 0.57, 0.71, 0.85].compactMap { x in
                bitmap.colorAt(x: Int(Double(bitmap.pixelsWide)*x), y: Int(Double(bitmap.pixelsHigh)*y))?
                    .usingColorSpace(.deviceRGB).map { color in
                        let red = UInt32((color.redComponent*255).rounded())
                        let green = UInt32((color.greenComponent*255).rounded())
                        let blue = UInt32((color.blueComponent*255).rounded())
                        return (red << 16) | (green << 8) | blue
                    }
            }
        }
    }

    private func requireWallpaperMotion(_ state: DesktopWorkspaceState) async throws {
        guard let signature = wallpaperSignature(state) else { throw SmokeError.noWindow }
        try await wait {
            guard let current = wallpaperSignature(state) else { return false }
            return zip(signature,current).filter { $0.0 != $0.1 }.count >= 3
        }
    }

    private func verifyThemeWallpaperControl(canvas: DesktopCanvas, window: NSWindow,
                                            state: DesktopWorkspaceState) async throws {
        guard let guest = state.current?.installation.guestRoot else { throw SmokeError.noWindow }
        let logical = state.linuxDesktop?.displayMode.logicalSize ?? canvas.panelSize
        let preference = guest.appending(path: "home/agenticos/.local/state/agenticos/wallpaper-motion")
        func wallpaperControls() async throws {
            try click(logical.width * 0.51, logical.height * 0.68, canvas: canvas, window: window, secondary: true)
            try await Task.sleep(for: .milliseconds(200))
            try key("", code: 125, window: window)
            try key("\r", code: 36, window: window)
            try await Task.sleep(for: .milliseconds(550))
            try screenshot(state)?.representation(using: .png, properties: [:])?
                .write(to: root.appending(path: "wallpaper-control-before.png"))
            try click(logical.width * 0.74, 322, canvas: canvas, window: window)
        }
        func requireFrozen() async throws {
            try await Task.sleep(for: .milliseconds(420))
            guard let signature = wallpaperSignature(state) else { throw SmokeError.noWindow }
            for _ in 0..<7 {
                try await Task.sleep(for: .milliseconds(150))
                guard wallpaperSignature(state) == signature else {
                    throw SmokeError.wallpaper("桌布暫停後仍在更新。")
                }
            }
        }
        state.post(64, "desktop")
        try await Task.sleep(for: .seconds(2))
        try await requireWallpaperMotion(state)
        try await wallpaperControls()
        do { try await wait { (try? String(contentsOf: preference, encoding: .utf8)) == "off\n" } }
        catch { throw SmokeError.wallpaper("桌布開關未寫入關閉狀態。") }
        try await Task.sleep(for: .milliseconds(450))
        try screenshot(state)?.representation(using: .png, properties: [:])?
            .write(to: root.appending(path: "wallpaper-motion-off.png"))
        try key("", code: 118, modifiers: .option, window: window)
        try await requireFrozen()
        try await wallpaperControls()
        do { try await wait { (try? String(contentsOf: preference, encoding: .utf8)) == "on\n" } }
        catch { throw SmokeError.wallpaper("桌布開關未寫入開啟狀態。") }
        try key("", code: 118, modifiers: .option, window: window)
        try await requireWallpaperMotion(state)
        try key("", code: 101, window: window)
        try await requireFrozen()
        try key("", code: 118, modifiers: .option, window: window)
        try await requireWallpaperMotion(state)
    }

    private func verifyWorkbench(canvas: DesktopCanvas, window: NSWindow, state: DesktopWorkspaceState) async throws {
        let size = state.linuxDesktop?.displayMode.logicalSize ?? canvas.panelSize
        state.post(64, "desktop")
        try await Task.sleep(for: .seconds(2))
        guard let desktop = screenshot(state) else { throw SmokeError.noWindow }
        try desktop.representation(using: .png, properties: [:])?.write(to: root.appending(path: "theme-workbench.png"))
        func paleCanvas(_ x: Double,_ y: Double) -> Bool {
            guard let bitmap = screenshot(state),
                  let color = bitmap.colorAt(x: Int(Double(bitmap.pixelsWide)*x),
                                             y: Int(Double(bitmap.pixelsHigh)*y))?.usingColorSpace(.deviceRGB)
            else { return false }
            return min(color.redComponent, color.greenComponent, color.blueComponent) > 0.86
        }
        try click(size.width * 0.65, 175, canvas: canvas, window: window)
        try await wait { paleCanvas(0.79,0.53) }
        try screenshot(state)?.representation(using: .png, properties: [:])?
            .write(to: root.appending(path: "theme-workbench-plans.png"))
        try key("", code: 118, modifiers: .option, window: window)
        try await wait { !paleCanvas(0.79,0.53) }
        try click(size.width * 0.38, 219, canvas: canvas, window: window)
        for letter in "draft" {
            guard let code = Self.macKeys[letter] else { throw SmokeError.event }
            try key(String(letter),code: code,window: window)
        }
        try await wait {
            guard let bitmap = screenshot(state) else { return false }
            let x = Int(Double(bitmap.pixelsWide) * 0.481)
            let y = Int(Double(bitmap.pixelsHigh) * 0.288)
            guard let color = bitmap.colorAt(x: x, y: y)?.usingColorSpace(.deviceRGB) else { return false }
            return color.redComponent < 0.24 && color.blueComponent > 0.62
        }
        try screenshot(state)?.representation(using: .png, properties: [:])?
            .write(to: root.appending(path: "theme-workbench-draft.png"))
        try click(size.width * 0.38, 175, canvas: canvas, window: window)
        try await wait { paleCanvas(0.72,0.70) }
        try screenshot(state)?.representation(using: .png, properties: [:])?
            .write(to: root.appending(path: "theme-workbench-agent.png"))
    }

    private func verifyWindowLocker(canvas: DesktopCanvas, window: NSWindow, state: DesktopWorkspaceState) async throws {
        func light(_ bitmap: NSBitmapImageRep, _ x: Double, _ y: Double) -> Bool {
            guard let color = bitmap.colorAt(x: Int(Double(bitmap.pixelsWide)*x),
                                             y: Int(Double(bitmap.pixelsHigh)*y))?
                    .usingColorSpace(.deviceRGB) else { return false }
            return color.redComponent > 0.64 && color.greenComponent > 0.64 && color.blueComponent > 0.64
        }
        let logical = state.linuxDesktop?.displayMode.logicalSize ?? canvas.panelSize
        state.post(64, "desktop")
        try await Task.sleep(for: .milliseconds(650))
        try key("", code: 101, window: window)
        try await Task.sleep(for: .milliseconds(600))
        try screenshot(state)?.representation(using: .png, properties: [:])?
            .write(to: root.appending(path: "window-before-minimize.png"))
        try click(logical.width - 30, 53, canvas: canvas, window: window)
        let rightSide = [(0.75, 0.40), (0.78, 0.63), (0.82, 0.80), (0.91, 0.86)]
        var frames: [NSBitmapImageRep] = []
        var midway: NSBitmapImageRep?
        for i in 0..<30 {
            if let frame = screenshot(state) {
                if !light(frame, 0.16, 0.54) && rightSide.contains(where: { light(frame, $0.0, $0.1) }) {
                    midway = frame
                    break
                }
                if i % 3 == 0 { frames.append(frame) }
            }
            try await Task.sleep(for: .milliseconds(25))
        }
        if let midway {
            try midway.representation(using: .png, properties: [:])?
                .write(to: root.appending(path: "window-shrinking.png"))
        } else {
            for (i, frame) in frames.enumerated() {
                try frame.representation(using: .png, properties: [:])?
                    .write(to: root.appending(path: "locker-frame-\(i).png"))
            }
        }
        try await Task.sleep(for: .milliseconds(350))
        try click(logical.width - 30, logical.height - 28, canvas: canvas, window: window)
        try await Task.sleep(for: .milliseconds(500))
        try screenshot(state)?.representation(using: .png, properties: [:])?
            .write(to: root.appending(path: "theme-window-locker.png"))
        try click(logical.width - 46, logical.height - 82, canvas: canvas, window: window)
        try await wait {
            guard let bitmap = screenshot(state) else { return false }
            return light(bitmap, 0.16, 0.54) && light(bitmap, 0.75, 0.64)
        }
        guard midway != nil else { throw SmokeError.wallpaper("尚未擷取縮小動畫的中間畫格。") }
    }

    private func verifyAnimatedWallpaper(window: NSWindow, state: DesktopWorkspaceState) async throws {
        func sample() -> Int? {
            guard let bitmap = screenshot(state),
                  let color = bitmap.colorAt(x: 4, y: bitmap.pixelsHigh / 2)?
                      .usingColorSpace(.deviceRGB) else { return nil }
            if color.redComponent > 0.7 && color.blueComponent < 0.2 { return 1 }
            if color.blueComponent > 0.7 && color.redComponent < 0.2 { return 2 }
            return nil
        }
        func detectLoop() async throws {
            var seen = Set<Int>()
            try await wait {
                if let color = sample() { seen.insert(color) }
                return seen.count == 2
            }
        }
        func verifyCovered(_ label: String) async throws {
            try await Task.sleep(for: .milliseconds(300))
            try screenshot(state)?.representation(using: .png, properties: [:])?
                .write(to: root.appending(path: "wallpaper-\(label).png"))
            var frozen: Int?
            try await wait { frozen = sample(); return frozen != nil }
            for _ in 0..<12 {
                try await Task.sleep(for: .milliseconds(100))
                var observed: Int?
                try await wait { observed = sample(); return observed != nil }
                guard observed == frozen else { throw SmokeError.wallpaper("「\(label)」後桌布仍在變換。") }
            }
        }
        state.post(64, "desktop")
        if phase == "wallpaper-glass-a" {
            // SVG 的首格停留超過一般影片的十秒逾時。半透明視窗仍應顯示後續動畫。
            try await wait { sample() == 1 }
            try key("", code: 101, window: window)
            try await Task.sleep(for: .milliseconds(10_500))
            try await detectLoop()
            try screenshot(state)?.representation(using: .png, properties: [:])?
                .write(to: root.appending(path: "wallpaper-glass.png"))
            return
        }
        try await detectLoop()
        try screenshot(state)?.representation(using: .png, properties: [:])?
            .write(to: root.appending(path: "wallpaper-playing.png"))
        try key("", code: 101, window: window)
        try await verifyCovered("covered")
        // 使用客體的「顯示桌面」操作，讓桌布測試適用於不同的視窗位置與佈景。
        try key("d", code: 2, modifiers: [.control, .command], window: window)
        try await detectLoop()
        try key("", code: 53, window: window)
        try await verifyCovered("restored")
    }

    // 限隔離測試。依單調時鐘注入事件，不補發已過期的移動，使用同一時間基準對照主機記帳。
    private func measureMotion(_ x: Int, _ y: Int, canvas: DesktopCanvas, window: NSWindow,
                               desktop: LinuxDesktopProcess, swipe: (x: Int, y: Int, ms: Int)? = nil) async throws {
        let logical = desktop.displayMode.logicalSize
        let area = canvas.panelRect
        if let swipe {
            guard (16...2000).contains(swipe.ms), min(x, swipe.x) >= 0, min(y, swipe.y) >= 0,
                  CGFloat(max(x, swipe.x)) < logical.width, CGFloat(max(y, swipe.y)) < logical.height
            else { throw SmokeError.event }
        } else {
            guard x >= 280, CGFloat(x) + 280 < logical.width, y >= 0, CGFloat(y) + 52 < logical.height
            else { throw SmokeError.event }
        }
        func mouse(_ type: NSEvent.EventType, _ progress: Double) throws {
            let dx = swipe.map { Double($0.x-x) * progress } ?? 280 * sin(progress * .pi)
            let dy = swipe.map { Double($0.y-y) * progress } ?? 26 * (1 - cos(progress * .pi))
            let target = canvas.convert(CGPoint(x: area.minX + area.width * (CGFloat(x) + dx) / logical.width,
                                                y: area.minY + area.height * (CGFloat(y) + dy) / logical.height), to: nil)
            guard let event = NSEvent.mouseEvent(with: type, location: target, modifierFlags: [],
                timestamp: ProcessInfo.processInfo.systemUptime, windowNumber: window.windowNumber,
                context: nil, eventNumber: 0, clickCount: 1, pressure: type == .leftMouseUp ? 0 : 1)
            else { throw SmokeError.event }
            window.sendEvent(event)
        }
        struct Point: Encodable {
            let time: UInt64
            let events: Int
            let sample: DesktopFrameSample
        }
        var points = [Point]()
        var events = 0
        func sample() {
            points.append(Point(time: DispatchTime.now().uptimeNanoseconds, events: events,
                                sample: desktop.frameSample()))
        }
        let clock = ContinuousClock()
        let start = clock.now
        sample()
        try mouse(.leftMouseDown, 0)
        var held = true
        defer { if held { try? mouse(.leftMouseUp, swipe == nil ? 10 : 1) } }
        // 讓測試手勢經過 Mac 視窗與桌面的座標換算，和使用者拖曳相同。
        if let swipe {
            let steps = max(2, (swipe.ms * 60 + 999) / 1000)
            for step in 1...steps {
                let deadline = start + .nanoseconds(Int64(swipe.ms * 1_000_000 * step / steps))
                try await clock.sleep(until: deadline, tolerance: .microseconds(200))
                if step == steps || clock.now < deadline + .milliseconds(16) {
                    try mouse(.leftMouseDragged, Double(step) / Double(steps))
                }
            }
            try mouse(.leftMouseUp, 1)
            held = false
            return
        }
        // 以 60 Hz 往返五次，最後半秒保留位移，讓擷取的結果可核對拖曳確實生效。
        for frame in 1...630 {
            let deadline = start + .nanoseconds(Int64(frame) * 1_000_000_000 / 60)
            try await clock.sleep(until: deadline, tolerance: .microseconds(200))
            if clock.now < deadline + .milliseconds(16) {
                try mouse(.leftMouseDragged, Double(frame) / 60)
                events += 1
            }
            if frame % 12 == 0 { sample() }
        }
        sample()
        try mouse(.leftMouseUp, 10.5)
        held = false
        try JSONEncoder().encode(points).write(to: root.appending(path: "motion.json"), options: .atomic)
    }

    private func click(_ x: CGFloat, _ y: CGFloat, canvas: DesktopCanvas, window: NSWindow,
                       secondary: Bool = false) throws {
        let area = canvas.panelRect
        let logical = canvas.linuxDesktop?.displayMode.logicalSize ?? canvas.panelSize
        let target = canvas.convert(CGPoint(x: area.minX + area.width * x / logical.width,
                                            y: area.minY + area.height * y / logical.height), to: nil)
        let events: [NSEvent.EventType] = secondary ? [.rightMouseDown, .rightMouseUp] : [.leftMouseDown, .leftMouseUp]
        for type in events {
            let pressing = type == .leftMouseDown || type == .rightMouseDown
            guard let event = NSEvent.mouseEvent(with: type, location: target, modifierFlags: [], timestamp: 0,
                                                 windowNumber: window.windowNumber, context: nil, eventNumber: 0,
                                                 clickCount: 1, pressure: pressing ? 1 : 0)
            else { throw SmokeError.event }
            window.sendEvent(event)
        }
    }

    private func key(_ text: String, code: UInt16, modifiers: NSEvent.ModifierFlags = [], window: NSWindow) throws {
        for type in [NSEvent.EventType.keyDown, .keyUp] {
            let flags = type == .keyDown ? modifiers : []
            guard let event = NSEvent.keyEvent(with: type, location: .zero, modifierFlags: flags, timestamp: 0,
                                                windowNumber: window.windowNumber, context: nil, characters: text,
                                                charactersIgnoringModifiers: text, isARepeat: false, keyCode: code)
            else { throw SmokeError.event }
            window.sendEvent(event)
        }
    }

    private static let macKeys: [Character: UInt16] = [
        "a": 0, "b": 11, "c": 8, "d": 2, "e": 14, "f": 3, "g": 5, "h": 4, "i": 34,
        "j": 38, "k": 40, "l": 37, "m": 46, "n": 45, "o": 31, "p": 35, "q": 12, "r": 15,
        "s": 1, "t": 17, "u": 32, "v": 9, "w": 13, "x": 7, "y": 16, "z": 6,
        "6": 22, "4": 21, " ": 49, "/": 44, ".": 47
    ]

    private func writeReport(_ state: DesktopWorkspaceState, error: String?) {
        let report = Report(success: error == nil, phase: phase, version: state.version,
                            environments: state.environments.count, selected: state.current?.id.uuidString,
                            launcher: state.current?.manifest?.launcher, output: state.consoleOutput, error: error)
        do {
            try JSONEncoder().encode(report).write(to: root.appending(path: "\(phase).json"), options: .atomic)
        } catch {
            NSLog("AgenticOS 原生桌面 smoke：%@", error.localizedDescription)
        }
        state.linuxDesktop?.close()
        NSApp.terminate(nil)
    }

    private func wait(line: Int = #line, _ condition: () -> Bool) async throws {
        for _ in 0..<250 {
            if condition() { return }
            try await Task.sleep(for: .milliseconds(40))
        }
        throw SmokeError.timeout(line)
    }

    private enum SmokeError: LocalizedError {
        case noWindow, event, consoleOutput, timeout(Int), wallpaper(String), package(String)

        var errorDescription: String? {
            switch self {
            case .noWindow: "原生桌面沒有視窗。"
            case .event: "無法建立 AppKit 輸入事件。"
            case .consoleOutput: "原生主控台結果與預期不符。"
            case .timeout(let line): "等候原生桌面或主控台回報逾時（測試第 \(line) 行）。"
            case .wallpaper(let message), .package(let message): message
            }
        }
    }
}
#endif
