#if DEBUG && os(macOS)
import AppKit
import Foundation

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

    init?() {
        let environment = ProcessInfo.processInfo.environment
        guard let folder = environment["AGENTICOS_NATIVE_SMOKE_ROOT"],
              let phase = environment["AGENTICOS_NATIVE_SMOKE_PHASE"],
              ["write-a", "write-b", "read-a", "read-b", "return-a", "apple-services-a"].contains(phase) else { return nil }
        root = URL(filePath: folder, directoryHint: .isDirectory)
        self.phase = phase
    }

    func prepare(state: DesktopWorkspaceState, displayMode: DesktopDisplayMode) {
        guard !prepared else { return }
        prepared = true
        if phase == "write-a", state.environments.isEmpty {
            state.install()
            state.install()
        }
        let index = phase.hasSuffix("-a") ? 0 : 1
        guard state.environments.count == 2, state.environments.allSatisfy(\.canStart) else {
            writeReport(state, error: state.notice ?? "預期安裝兩套獨立的 AgenticOS。")
            return
        }
        guard state.environments.allSatisfy({ $0.manifest?.supportsLinuxDesktop == true }) else {
            writeReport(state, error: "這項 smoke 測試需使用正式 ARM64 Linux 發行套件。")
            return
        }
        state.start(state.environments[index], displayMode: displayMode)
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
        do {
            try await wait { state.ready && canvas.window != nil && canvas.panelRect.width > 0 }
            try await Task.sleep(for: .milliseconds(300))
            guard let window = canvas.window else { throw SmokeError.noWindow }
            let logical = state.linuxDesktop?.displayMode.logicalSize ?? canvas.panelSize
            // 關閉首次啟動的網路視窗，再由 Linux F9 鍵開啟原生主控台。
            try click(logical.width - 67, 69, canvas: canvas, window: window)
            try await Task.sleep(for: .milliseconds(150))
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
            try key("", code: 101, window: window)
            try await Task.sleep(for: .milliseconds(220))
            let command = writing ? "write /resume.txt \(label)" : "cat /resume.txt"
            for character in command {
                guard let code = Self.macKeys[character] else { throw SmokeError.event }
                try key(String(character), code: code, window: window)
            }
            try await Task.sleep(for: .milliseconds(180))
            // 以滑鼠點擊原生主控台的執行鍵，讓動作本身也驗證 evdev 指標事件。
            try click(logical.width - 54, logical.height - 79, canvas: canvas, window: window)
            try await wait { state.consoleOutput != nil }
            guard state.consoleOutput == expected else { throw SmokeError.consoleOutput }
            if phase == "return-a" {
                try click(24, 13, canvas: canvas, window: window)
                try await Task.sleep(for: .milliseconds(150))
                try key("", code: 119, window: window) // End 選取最後的電源項目。
                try key("\r", code: 36, window: window)
                try await Task.sleep(for: .milliseconds(150))
                try click(logical.width / 2 - 32, logical.height / 2 - 61, canvas: canvas, window: window)
                try await wait { !state.started }
                writeReport(state, error: state.notice)
                return
            }
            try await Task.sleep(for: .milliseconds(160))
            if let bitmap = canvas.bitmapImageRepForCachingDisplay(in: canvas.bounds) {
                canvas.cacheDisplay(in: canvas.bounds, to: bitmap)
                try bitmap.representation(using: .png, properties: [:])?.write(to: root.appending(path: "\(phase).png"))
            }
        } catch {
            failure = error.localizedDescription
        }
        writeReport(state, error: failure)
    }

    private func click(_ x: CGFloat, _ y: CGFloat, canvas: DesktopCanvas, window: NSWindow) throws {
        let area = canvas.panelRect
        let logical = canvas.linuxDesktop?.displayMode.logicalSize ?? canvas.panelSize
        let target = canvas.convert(CGPoint(x: area.minX + area.width * x / logical.width,
                                            y: area.minY + area.height * y / logical.height), to: nil)
        for type in [NSEvent.EventType.leftMouseDown, .leftMouseUp] {
            guard let event = NSEvent.mouseEvent(with: type, location: target, modifierFlags: [], timestamp: 0,
                                                 windowNumber: window.windowNumber, context: nil, eventNumber: 0,
                                                 clickCount: 1, pressure: type == .leftMouseDown ? 1 : 0)
            else { throw SmokeError.event }
            window.sendEvent(event)
        }
    }

    private func key(_ text: String, code: UInt16, window: NSWindow) throws {
        for type in [NSEvent.EventType.keyDown, .keyUp] {
            guard let event = NSEvent.keyEvent(with: type, location: .zero, modifierFlags: [], timestamp: 0,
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

    private func wait(_ condition: () -> Bool) async throws {
        for _ in 0..<250 {
            if condition() { return }
            try await Task.sleep(for: .milliseconds(40))
        }
        throw SmokeError.timeout
    }

    private enum SmokeError: LocalizedError {
        case noWindow, event, consoleOutput, timeout

        var errorDescription: String? {
            switch self {
            case .noWindow: "原生桌面沒有視窗。"
            case .event: "無法建立 AppKit 輸入事件。"
            case .consoleOutput: "原生主控台結果與預期不符。"
            case .timeout: "等候原生桌面或主控台回報逾時。"
            }
        }
    }
}
#endif
