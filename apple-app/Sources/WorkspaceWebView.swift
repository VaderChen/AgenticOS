#if os(macOS) || (os(iOS) && !targetEnvironment(simulator))
import SwiftUI
import WebKit

struct WorkspaceWebView {
    struct Page: Codable, Equatable {
        struct ResolutionOption: Codable, Equatable {
            let value, label: String
        }

        struct Row: Codable, Equatable {
            let id, name, startLabel, deleteLabel: String
            let detail, issue: String?
            let canStart: Bool
        }

        let locale, language, palette, resolution, version, installHint: String
        let resolutions: [ResolutionOption]
        let labels: [String: String]
        let notice, starting: String?
        let loaded, busy, installing: Bool
        let rows: [Row]

        @MainActor
        init(state: DesktopWorkspaceState, language: AppLanguage, palette: AppPalette, resolution: AppResolution) {
            let selected = language.locale
            func translate(_ text: String) -> String {
                String(localized: LocalizedStringResource(String.LocalizationValue(text), locale: selected))
            }
            locale = selected.identifier.replacingOccurrences(of: "_", with: "-")
            self.language = language.rawValue
            self.palette = palette.rawValue
            self.resolution = resolution.rawValue
            resolutions = AppResolution.allCases.map { option in
                let label: String
                if let mode = option.fixedMode {
                    let name = option == .uhd ? "4K" : option.rawValue
                    label = "\(name) (\(mode.width) × \(mode.height))"
                } else {
                    label = translate("自動")
                }
                return ResolutionOption(value: option.rawValue, label: label)
            }
            version = DesktopInstallation.appReleaseVersion.map {
                String(localized: LocalizedStringResource("版本 \($0)", locale: selected))
            } ?? ""
            #if os(macOS)
            installHint = translate("按「安裝」選取 AgenticOS ARM64 ISO。")
            #else
            installHint = translate("按「安裝」加入 AgenticOS 環境。")
            #endif
            let keys = ["選擇系統環境", "尚未安裝系統環境", "設定", "設定頁", "介面", "關於", "語言", "配色",
                        "自動", "明亮", "柔和", "淡彩", "深色", "完成", "安裝", "安裝中",
                        "正在讀取已安裝的環境", "驗證中", "啟動", "刪除", "環境", "解析度",
                        "自動會隨視窗調整，需環境支援。固定解析度會縮放畫面以符合視窗。"]
            labels = Dictionary(uniqueKeysWithValues: keys.map { ($0, translate($0)) })
            notice = state.notice.map(translate)
            starting = state.starting?.uuidString
            loaded = state.loaded
            busy = state.busy
            installing = state.installing
            rows = state.environments.map {
                let name = $0.name
                return Row(id: $0.id.uuidString, name: name,
                           startLabel: String(localized: LocalizedStringResource("啟動 \(name)", locale: selected)),
                           deleteLabel: String(localized: LocalizedStringResource("刪除 \(name)", locale: selected)),
                           detail: $0.manifest?.displayDescription(locale: selected),
                           issue: $0.issue.map(translate), canStart: $0.canStart)
            }
        }
    }

    enum Action {
        case install, start(UUID), delete(UUID), language(AppLanguage), palette(AppPalette), resolution(AppResolution)
    }

    let page: Page
    let onAction: (Action) -> Void
    private static let channel = "agenticOS"

    @MainActor
    final class Coordinator: NSObject, WKNavigationDelegate, WKScriptMessageHandler {
        private let entry = Bundle.main.url(forResource: "index", withExtension: "html", subdirectory: "Launcher")
        private var parent: WorkspaceWebView
        private var loaded = false
        private var displayed: Page?

        init(_ parent: WorkspaceWebView) { self.parent = parent }

        func makeView() -> WKWebView {
            let configuration = WKWebViewConfiguration()
            configuration.websiteDataStore = .nonPersistent()
            configuration.userContentController.add(self, name: WorkspaceWebView.channel)
            let view = WKWebView(frame: .zero, configuration: configuration)
            view.navigationDelegate = self
            #if os(iOS)
            view.isOpaque = false
            view.backgroundColor = .clear
            view.scrollView.backgroundColor = .clear
            #endif
            load(view)
            return view
        }

        func update(_ view: WKWebView, parent: WorkspaceWebView) {
            self.parent = parent
            let color = AppPalette(rawValue: parent.page.palette)?.surface ?? AppPalette.bright.surface
            #if os(macOS)
            view.underPageBackgroundColor = NSColor(color)
            #else
            view.underPageBackgroundColor = UIColor(color)
            #endif
            guard loaded, displayed != parent.page,
                  let data = try? JSONEncoder().encode(parent.page),
                  let payload = try? JSONSerialization.jsonObject(with: data) else { return }
            displayed = parent.page
            view.callAsyncJavaScript("window.renderLauncher(state)", arguments: ["state": payload],
                                     in: nil, in: .page, completionHandler: nil)
        }

        private func load(_ view: WKWebView) {
            guard let entry else { return }
            loaded = false
            displayed = nil
            view.loadFileURL(entry, allowingReadAccessTo: entry.deletingLastPathComponent())
        }

        func webView(_ webView: WKWebView, didFinish navigation: WKNavigation!) {
            loaded = true
            update(webView, parent: parent)
        }

        func webViewWebContentProcessDidTerminate(_ webView: WKWebView) { load(webView) }

        func webView(_ webView: WKWebView, decidePolicyFor action: WKNavigationAction,
                     decisionHandler: @escaping (WKNavigationActionPolicy) -> Void) {
            let local = action.request.url?.standardizedFileURL == entry?.standardizedFileURL
            decisionHandler(entry != nil && local && action.targetFrame?.isMainFrame == true ? .allow : .cancel)
        }

        func userContentController(_ controller: WKUserContentController, didReceive message: WKScriptMessage) {
            guard message.name == WorkspaceWebView.channel, message.frameInfo.isMainFrame,
                  let entry, message.frameInfo.request.url?.standardizedFileURL == entry.standardizedFileURL,
                  let data = message.body as? [String: String], let value = data["value"] else { return }
            switch data["action"] {
            case "install": parent.onAction(.install)
            case "start": if let id = UUID(uuidString: value) { parent.onAction(.start(id)) }
            case "delete": if let id = UUID(uuidString: value) { parent.onAction(.delete(id)) }
            case "language": if let language = AppLanguage(rawValue: value) { parent.onAction(.language(language)) }
            case "palette": if let palette = AppPalette(rawValue: value) { parent.onAction(.palette(palette)) }
            case "resolution":
                if let resolution = AppResolution(rawValue: value) { parent.onAction(.resolution(resolution)) }
            default: break
            }
        }
    }

    @MainActor
    func makeCoordinator() -> Coordinator { Coordinator(self) }
}

#if os(macOS)
extension WorkspaceWebView: NSViewRepresentable {
    func makeNSView(context: Context) -> WKWebView { context.coordinator.makeView() }
    func updateNSView(_ view: WKWebView, context: Context) { context.coordinator.update(view, parent: self) }
    static func dismantleNSView(_ view: WKWebView, coordinator: Coordinator) {
        view.configuration.userContentController.removeScriptMessageHandler(forName: channel)
    }
}
#else
extension WorkspaceWebView: UIViewRepresentable {
    func makeUIView(context: Context) -> WKWebView { context.coordinator.makeView() }
    func updateUIView(_ view: WKWebView, context: Context) { context.coordinator.update(view, parent: self) }
    static func dismantleUIView(_ view: WKWebView, coordinator: Coordinator) {
        view.configuration.userContentController.removeScriptMessageHandler(forName: channel)
    }
}
#endif
#endif
