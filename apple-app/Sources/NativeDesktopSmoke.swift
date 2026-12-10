#if DEBUG && os(macOS)
import AppKit
import Foundation
import Metal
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

    init?() {
        let environment = ProcessInfo.processInfo.environment
        guard let folder = environment["AGENTICOS_NATIVE_SMOKE_ROOT"],
              let phase = environment["AGENTICOS_NATIVE_SMOKE_PHASE"],
              ["write-a", "write-b", "read-a", "read-b", "return-a", "apple-services-a",
               "desktop-folder-a", "daily-workspace-a", "assistant-workspace-a", "theme-components-a", "theme-widgets-restore-a", "themes-a", "theme-restore-a", "theme-effects-a", "wallpaper-video-a",
               "wallpaper-themes-a", "theme-workbench-a", "window-locker-a"].contains(phase) else { return nil }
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
        if ["theme-components-a","assistant-workspace-a","daily-workspace-a"].contains(phase), state.environments.isEmpty {
            await state.install()
        }
        let index = phase.hasSuffix("-a") ? 0 : 1
        let expectedEnvironments = ["desktop-folder-a", "daily-workspace-a", "assistant-workspace-a", "theme-components-a", "theme-widgets-restore-a", "themes-a", "theme-restore-a", "theme-effects-a",
                                    "wallpaper-video-a", "wallpaper-themes-a", "theme-workbench-a",
                                    "window-locker-a"].contains(phase) ? 1 : 2
        guard state.environments.count == expectedEnvironments, state.environments.allSatisfy(\.canStart) else {
            writeReport(state, error: state.notice ?? "預期安裝兩套獨立的 AgenticOS。")
            return
        }
        guard state.environments.allSatisfy({ $0.manifest?.supportsLinuxDesktop == true }) else {
            writeReport(state, error: "這項 smoke 測試需使用正式 ARM64 Linux 發行套件。")
            return
        }
        if ["theme-components-a","assistant-workspace-a","daily-workspace-a"].contains(phase) {
            let marker = state.environments[index].installation.guestRoot.appending(path: "etc/agenticos/wifi-onboarded")
            try? Data().write(to: marker)
        }
        await state.start(state.environments[index], displayMode: displayMode, tracksWindow: tracksWindow)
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
            try await wait { canvas.window != nil && canvas.panelRect.width > 0 }
            guard let window = canvas.window else { throw SmokeError.noWindow }
            // 從命令列啟動測試副本時，先讓測試視窗真正可見，才能驗證 Metal 與輸入。
            window.makeKeyAndOrderFront(nil)
            NSApp.activate(ignoringOtherApps: true)
            try await wait { state.ready && window.occlusionState.contains(.visible) }
            try await Task.sleep(for: .milliseconds(300))
            let logical = state.linuxDesktop?.displayMode.logicalSize ?? canvas.panelSize
            // 關閉首次啟動的網路視窗，再由 Linux F9 鍵開啟原生主控台。
            if !phase.hasPrefix("theme") && phase != "wallpaper-themes-a" && phase != "assistant-workspace-a" && phase != "daily-workspace-a" {
                try click(logical.width - 30, 53, canvas: canvas, window: window)
            }
            try await Task.sleep(for: .milliseconds(150))
            if phase == "daily-workspace-a" {
                try await verifyDailyWorkspace(state: state)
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
            if phase == "wallpaper-video-a" {
                try await verifyAnimatedWallpaper(canvas: canvas, window: window, state: state)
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
            if let bitmap = canvas.bitmapImageRepForCachingDisplay(in: canvas.bounds) {
                canvas.cacheDisplay(in: canvas.bounds, to: bitmap)
                try bitmap.representation(using: .png, properties: [:])?.write(to: root.appending(path: "\(phase).png"))
            }
        } catch {
            failure = error.localizedDescription
        }
        writeReport(state, error: failure)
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

    private func verifyDailyWorkspace(state: DesktopWorkspaceState) async throws {
        guard let guest = state.current?.installation.guestRoot else { throw SmokeError.noWindow }
        try await wait { state.linuxDesktop != nil && screenshot(state) != nil }
        state.post(71, "zh-TW")
        func page(in view: NSView) -> WKWebView? {
            if let web = view as? WKWebView, web.url?.scheme == "agentic-app" { return web }
            for child in view.subviews { if let web = page(in: child) { return web } }
            return nil
        }
        func waitFor(_ expression: String, _ label: String) async throws -> WKWebView {
            var diagnostic = ""
            for _ in 0..<180 {
                for window in NSApp.windows {
                    guard let content = window.contentView, let web = page(in: content) else { continue }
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
        func launch(_ id: String) throws {
            guard state.linuxDesktop?.send(["app-library",76,id,"zh-TW"]) == true else { throw SmokeError.event }
        }
        try launch("office.calendar")
        let calendar = try await waitFor("document.querySelector('#grid .cell') != null && document.getElementById('status').textContent === t[24]", "開啟本機日曆")
        for (title, time, category, offset) in [("專案進度同步","09:30",0,0),("設計評審","14:00",1,0),("部門會議","10:00",2,1),("家人聚餐","18:00",3,2)] {
            _ = try await calendar.callAsyncJavaScript("""
                document.getElementById('today').click();
                document.getElementById('add').click();
                const f = document.getElementById('form');
                document.getElementById('name').value = title;
                const date = new Date(); date.setDate(date.getDate() + offset);
                document.getElementById('date').value = key(date);
                document.getElementById('time').value = time;
                document.getElementById('category').value = category;
                f.requestSubmit();
                """,arguments: ["title":title,"time":time,"category":category,"offset":offset], in: nil, contentWorld: .page)
            _ = try await waitFor("!document.getElementById('editor').open && events.some(e=>e.title==='\(title)')","儲存日曆行程")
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
        let transcript = CGRect(x: size.width*0.35,y: 120,width: size.width*0.59,height: size.height*0.4)
        try await wait { changed(empty,in: transcript) }
        let populated = try await capture("assistant-workspace")
        let dockHeight: CGFloat = 70
        let availableH = size.height-28-dockHeight
        let framed = size.width >= 1000 && availableH >= 560
        let frameLeft = framed ? floor((size.width-min(1520,floor(size.width*0.91)))/2) : 0
        let frameTop = framed ? min(38,max(16,floor(availableH/30))) : 0
        try click(frameLeft+58,28+frameTop+(framed ? 32 : 0)+80,canvas: canvas,window: window)
        try await wait { changed(populated,in: transcript) }
        _ = try await capture("assistant-search")
        try key("",code: 53,window: window)
        try await Task.sleep(for: .milliseconds(400))
        let input = CGRect(x: size.width*0.26,y: size.height-150,width: size.width*0.50,height: 94)
        try click(size.width*0.48,size.height-108-frameTop,canvas: canvas,window: window)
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
        try click(size.width*0.245,size.height*0.41,canvas: canvas,window: window,secondary: true)
        try await wait { changed(files,in: transcript) }
        _ = try await capture("files-menu")
        try key("",code: 53,window: window)
        try await Task.sleep(for: .milliseconds(350))
        let fileWidth = min(1180, max(720, floor(size.width*5/6)))
        let viewRight = 44 + fileWidth - 14
        let viewY: CGFloat = 28 + 24 + 36 + 38 + 66
        let segment: CGFloat = fileWidth - 196 >= 610 ? 88 : 37
        let gridArea = CGRect(x: size.width*0.25,y: 237,width: size.width*0.45,height: 120)
        try click(viewRight-1.5*segment,viewY,canvas: canvas,window: window)
        try await wait { changed(files,in: gridArea) }
        let small = try await capture("files-small-icons")
        try click(viewRight-0.5*segment,viewY,canvas: canvas,window: window)
        try await wait { changed(small,in: gridArea) }
        let list = try await capture("files-list")
        try click(viewRight-2.5*segment,viewY,canvas: canvas,window: window)
        try await wait { changed(list,in: gridArea) }
        let wide = try await capture("files-wide")
        try key("",code: 123,modifiers: [.control,.command],window: window)
        let sidebar = CGRect(x: 64,y: 120,width: 132,height: 220)
        try await wait { changed(wide,in: sidebar) }
        let compact = try await capture("files-compact")
        try key("",code: 125,modifiers: [.control,.command],window: window)
        try await wait { changed(compact,in: sidebar) }
        try click(size.width*0.245,size.height*0.41,canvas: canvas,window: window)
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
        // 狀態列高 28，視窗在工作區上緣留 8。底部 Dock 預留約 70 點。
        let networkHeight = min(548,max(432,floor((size.height-98)*2/3)))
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

    private func screenshot(_ state: DesktopWorkspaceState) -> NSBitmapImageRep? {
        guard let video = state.linuxDesktop?.video else { return nil }
        var sequence: UInt64 = 0
        let slot = aos_metal_frame_acquire(video.queue, 0, &sequence)
        guard slot >= 0 else { return nil }
        defer { aos_metal_frame_release(video.queue, slot) }
        let texture = video.textures[Int(slot)]
        let stride = texture.width * 4
        var pixels = Data(count: stride * texture.height)
        pixels.withUnsafeMutableBytes { bytes in
            if let base = bytes.baseAddress {
                texture.getBytes(base, bytesPerRow: stride,
                                 from: MTLRegionMake2D(0, 0, texture.width, texture.height), mipmapLevel: 0)
            }
        }
        let bitmap = CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.noneSkipFirst.rawValue
        guard let provider = CGDataProvider(data: pixels as CFData),
              let image = CGImage(width: texture.width, height: texture.height, bitsPerComponent: 8,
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

    private func verifyAnimatedWallpaper(canvas: DesktopCanvas, window: NSWindow,
                                         state: DesktopWorkspaceState) async throws {
        func sample() -> Int? {
            guard let bitmap = screenshot(state),
                  let color = bitmap.colorAt(x: bitmap.pixelsWide / 2, y: 38)?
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
            guard let frozen = sample() else {
                throw SmokeError.wallpaper("「\(label)」時找不到保留的桌布畫格。")
            }
            for _ in 0..<12 {
                try await Task.sleep(for: .milliseconds(100))
                guard sample() == frozen else { throw SmokeError.wallpaper("「\(label)」後桌布仍在變換。") }
            }
        }
        state.post(64, "desktop")
        try await detectLoop()
        try screenshot(state)?.representation(using: .png, properties: [:])?
            .write(to: root.appending(path: "wallpaper-playing.png"))
        try key("", code: 101, window: window)
        try await verifyCovered("covered")
        let logical = state.linuxDesktop?.displayMode.logicalSize ?? canvas.panelSize
        try click(logical.width - 30, 53, canvas: canvas, window: window)
        try await Task.sleep(for: .milliseconds(120))
        try screenshot(state)?.representation(using: .png, properties: [:])?
            .write(to: root.appending(path: "window-minimizing.png"))
        try await detectLoop()
        try click(logical.width - 30, logical.height - 28, canvas: canvas, window: window)
        try await Task.sleep(for: .milliseconds(200))
        try screenshot(state)?.representation(using: .png, properties: [:])?
            .write(to: root.appending(path: "window-locker.png"))
        try click(logical.width - 46, logical.height - 82, canvas: canvas, window: window)
        try await verifyCovered("restored")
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

    private func wait(_ condition: () -> Bool) async throws {
        for _ in 0..<250 {
            if condition() { return }
            try await Task.sleep(for: .milliseconds(40))
        }
        throw SmokeError.timeout
    }

    private enum SmokeError: LocalizedError {
        case noWindow, event, consoleOutput, timeout, wallpaper(String)

        var errorDescription: String? {
            switch self {
            case .noWindow: "原生桌面沒有視窗。"
            case .event: "無法建立 AppKit 輸入事件。"
            case .consoleOutput: "原生主控台結果與預期不符。"
            case .timeout: "等候原生桌面或主控台回報逾時。"
            case .wallpaper(let message): message
            }
        }
    }
}
#endif
