import XCTest

final class ConversationUITests: XCTestCase {
    @MainActor
    func testConfigureSendToolAndRestore() throws {
        let settings = ProcessInfo.processInfo.environment
        let baseURL = try XCTUnwrap(settings["AGENTICOS_UI_TEST_BASE_URL"].flatMap { URL(string: $0)?.scheme == "http" ? $0 : nil },
                                   "將 AGENTICOS_UI_TEST_BASE_URL 設為本機 Responses API 網址。")
        let model = try XCTUnwrap(settings["AGENTICOS_UI_TEST_MODEL"].flatMap { $0.isEmpty ? nil : $0 },
                                 "請傳入 AGENTICOS_UI_TEST_MODEL。")
        let app = XCUIApplication()
        app.launchEnvironment["AGENTICOS_UI_TEST_SESSION"] = UUID().uuidString
        app.launch()

        let setup = app.buttons["configure-model"]
        XCTAssertTrue(setup.waitForExistence(timeout: 10))
        setup.click()
        let save = app.buttons["save-provider"]
        XCTAssertTrue(save.waitForExistence(timeout: 10))
        save.click()
        XCTAssertTrue(app.descendants(matching: .any)["provider-error"].firstMatch.waitForExistence(timeout: 5))

        let urlField = app.textFields["provider-url"]
        urlField.click()
        urlField.typeKey("a", modifierFlags: .command)
        urlField.typeText(baseURL)
        let modelField = app.textFields["provider-model"]
        modelField.click()
        modelField.typeText(model)
        save.click()
        XCTAssertTrue(save.waitForNonExistence(timeout: 5))
        XCTAssertEqual(app.staticTexts["active-model"].label, model)

        let composer = app.descendants(matching: .any)["composer"].firstMatch
        XCTAssertTrue(composer.waitForExistence(timeout: 5))
        composer.click()
        let prompt = "Please call linux_uname to report the Linux guest operating system and CPU architecture."
        composer.typeText(prompt)
        app.buttons["send"].click()

        let tool = app.staticTexts["linux-tool-result"]
        let response = app.staticTexts["assistant-message"]
        XCTAssertTrue(response.waitForExistence(timeout: 45), app.debugDescription)
        XCTAssertEqual(tool.label, "Linux aarch64")
        let answer = response.label
        XCTAssertTrue(answer.localizedCaseInsensitiveContains("Linux"))
        XCTAssertTrue(answer.localizedCaseInsensitiveContains("aarch64") || answer.localizedCaseInsensitiveContains("arm64"))

        app.terminate()
        app.launch()
        XCTAssertTrue(response.waitForExistence(timeout: 10))
        XCTAssertEqual(response.label, answer)
        XCTAssertEqual(tool.label, "Linux aarch64")
        XCTAssertEqual(app.staticTexts["user-message"].label, prompt)
        XCTAssertEqual(app.staticTexts["active-model"].label, model)

        let attachment = XCTAttachment(screenshot: app.windows.firstMatch.screenshot())
        attachment.name = "AgenticOS 重開後的對話介面"
        attachment.lifetime = .keepAlways
        add(attachment)
    }
}

#if os(iOS) && !targetEnvironment(simulator)
final class iPadDesktopUITests: XCTestCase {
    private struct GuestCoordinates {
        let desktop: XCUIElement
        let logical: CGSize
        let output: CGSize

        init(_ desktop: XCUIElement) {
            self.desktop = desktop
            let dimensions = desktop.label.split { !$0.isNumber }.compactMap { Int($0) }
            XCTAssertEqual(dimensions.count, 4, desktop.label)
            logical = dimensions.count == 4 ? CGSize(width: dimensions[0], height: dimensions[1])
                                            : CGSize(width: 1024, height: 768)
            output = dimensions.count == 4 ? CGSize(width: dimensions[2], height: dimensions[3]) : logical
        }

        func point(_ x: CGFloat, _ y: CGFloat) -> XCUICoordinate {
            let view = desktop.frame.size
            let scale = min(view.width / output.width, view.height / output.height)
            let width = output.width * scale, height = output.height * scale
            let dx = ((view.width - width) * 0.5 + x * width / logical.width) / view.width
            let dy = ((view.height - height) * 0.5 + y * height / logical.height) / view.height
            return desktop.coordinate(withNormalizedOffset: CGVector(dx: dx, dy: dy))
        }

        var networkClose: XCUICoordinate { point(logical.width - 67, 69) }
        var execute: XCUICoordinate { point(logical.width - 54, logical.height - 79) }
        var powerOff: XCUICoordinate { point(logical.width / 2 - 32, logical.height / 2 - 61) }
    }

    @MainActor
    private func waitForFullscreenDesktop(_ app: XCUIApplication) -> XCUIElement {
        let desktop = app.descendants(matching: .any)["native-desktop"].firstMatch
        let boot = app.descendants(matching: .any)["boot-animation"].firstMatch
        XCTAssertTrue(desktop.waitForExistence(timeout: 15))
        XCTAssertTrue(boot.waitForNonExistence(timeout: 45), app.debugDescription)
        XCTAssertFalse(app.buttons["hide-desktop-controls"].exists)
        return desktop
    }

    @MainActor
    func testDesktopWindowDragging() {
        let app = XCUIApplication()
        app.launchEnvironment["AGENTICOS_PROFILE_DESKTOP"] = "1"
        for key in ["AGENTICOS_MESA_SMOKE", "AGENTICOS_INTERPRETED_RECTANGLE", "AGENTICOS_INTERPRETED_DESKTOP_BLEND",
                    "AGENTICOS_INTERPRETED_DAMAGE", "AGENTICOS_INTERPRETED_GLYPH_ROW", "AGENTICOS_INTERPRETED_EDGE_CLEAR"] {
            if ProcessInfo.processInfo.environment[key] == "1" {
                app.launchEnvironment[key] = "1"
            }
        }
        app.launch()
        let launcher = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "start-environment-")).firstMatch
        XCTAssertTrue(launcher.waitForExistence(timeout: 15))
        launcher.tap()
        let desktop = waitForFullscreenDesktop(app)
        let coords = GuestCoordinates(desktop)
        coords.networkClose.tap()
        coords.point(24, 13).tap()
        coords.point(105, 398).tap()
        let title = coords.point(coords.logical.width / 2 - 62, coords.logical.height / 2 - 109)
        let newTitle = coords.point(coords.logical.width / 2 + 138, coords.logical.height / 2 + 31)
        let repetitions = ProcessInfo.processInfo.environment["AGENTICOS_DRAG_REPETITIONS"].flatMap(Int.init) ?? 1
        for repetition in 0..<min(20, max(1, repetitions)) {
            title.press(forDuration: 0.1, thenDragTo: newTitle, withVelocity: .slow, thenHoldForDuration: 0)
            if repetition == 0 {
                let evidence = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
                evidence.name = "iPad 拖動電源視窗後"
                evidence.lifetime = .keepAlways
                add(evidence)
            }
            newTitle.press(forDuration: 0.1, thenDragTo: title, withVelocity: .slow, thenHoldForDuration: 0)
        }
        coords.powerOff.tap()
        XCTAssertTrue(launcher.waitForExistence(timeout: 15), app.debugDescription)
    }

    @MainActor
    func testConversationFramePacing() throws {
        let app = XCUIApplication()
        app.launchEnvironment["AGENTICOS_PROFILE_DESKTOP"] = "1"
        let settings = ProcessInfo.processInfo.environment
        for key in ["AGENTICOS_SOFTWARE_GRAPHICS", "AGENTICOS_INTERPRETED_ORB_MASK", "AGENTICOS_INTERPRETED_GLOW_FILL"] {
            if let value = settings[key] {
                app.launchEnvironment[key] = value
            }
        }
        let duration = settings["AGENTICOS_PACING_SECONDS"].flatMap(Double.init) ?? 9
        app.launch()
        let launcher = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "start-environment-")).firstMatch
        XCTAssertTrue(launcher.waitForExistence(timeout: 15))
        launcher.tap()
        let desktop = waitForFullscreenDesktop(app)
        let coords = GuestCoordinates(desktop)
        coords.networkClose.tap()
        coords.point(24, 13).tap()
        coords.point(100, 133).tap()
        Thread.sleep(forTimeInterval: min(120, max(9, duration)))
        let evidence = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
        evidence.name = "iPad AgenticOS 對話模式"
        evidence.lifetime = .keepAlways
        add(evidence)
        coords.point(24, 13).tap()
        coords.point(105, 398).tap()
        coords.powerOff.tap()
        XCTAssertTrue(launcher.waitForExistence(timeout: 15), app.debugDescription)
    }

    @MainActor
    func testInstallTouchAndRestoreDesktop() throws {
        let app = XCUIApplication()
        app.launchEnvironment["AGENTICOS_UI_TEST_DESKTOP_CONTROLS"] = "1"
        app.launch()
        let launchers = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "start-environment-"))
        if !launchers.firstMatch.exists {
            let install = app.buttons["install-agenticos"]
            XCTAssertTrue(install.waitForExistence(timeout: 15), app.debugDescription)
            install.tap()
        }
        XCTAssertTrue(launchers.firstMatch.waitForExistence(timeout: 45), app.debugDescription)
        XCTAssertEqual(launchers.count, 1)
        let launcher = try XCTUnwrap(launchers.firstMatch.identifier.isEmpty ? nil : launchers.firstMatch.identifier)
        let installed = app.buttons[launcher]
        let desktop = app.descendants(matching: .any)["native-desktop"].firstMatch

        func waitForDesktop() {
            XCTAssertTrue(desktop.waitForExistence(timeout: 10))
            XCTAssertFalse(app.buttons["show-desktop-controls"].exists)
            let ready = XCTNSPredicateExpectation(predicate: NSPredicate(format: "enabled == true"),
                                                  object: app.buttons["desktop-keyboard"])
            let outcome = XCTWaiter.wait(for: [ready], timeout: 45)
            XCTAssertEqual(outcome, .completed, app.debugDescription)
        }

        func shutDownFromGuest() {
            let coords = GuestCoordinates(desktop)
            coords.point(24, 13).tap()
            coords.point(105, 360).tap()
            coords.powerOff.tap()
            XCTAssertTrue(installed.waitForExistence(timeout: 15), app.debugDescription)
            XCTAssertFalse(desktop.exists)
            XCTAssertEqual(app.state, .runningForeground)
        }

        func run(_ command: String, expecting output: String, tapExecute: Bool) {
            let coords = GuestCoordinates(desktop, fillsScreen: false)
            coords.networkClose.tap()
            app.buttons["desktop-console"].tap()
            app.buttons["desktop-keyboard"].tap()
            let input = app.textFields["desktop-keyboard-text"]
            XCTAssertTrue(input.waitForExistence(timeout: 10))
            input.tap()
            input.typeText(tapExecute ? command : command + "\n")
            if tapExecute { app.buttons["desktop-insert-text"].tap() }
            XCTAssertTrue(input.waitForNonExistence(timeout: 10))
            if tapExecute { coords.execute.tap() }
            let result = XCTNSPredicateExpectation(predicate: NSPredicate(format: "value == %@", output), object: desktop)
            XCTAssertEqual(XCTWaiter.wait(for: [result], timeout: 12), .completed, app.debugDescription)
        }

        app.buttons[launcher].tap()
        let boot = app.descendants(matching: .any)["boot-animation"].firstMatch
        let bootResolution = try XCTUnwrap(boot.value as? String)
        let bootEvidence = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
        bootEvidence.name = "實機 iPad 開機動畫 \(bootResolution)"
        bootEvidence.lifetime = .keepAlways
        add(bootEvidence)
        waitForDesktop()
        let output = GuestCoordinates(desktop).output
        XCTAssertEqual(bootResolution, "\(Int(output.width))×\(Int(output.height))")
        run("write /ipad-resume.txt ipad-touch-persisted", expecting: "OK", tapExecute: true)
        shutDownFromGuest()
        app.terminate()
        app.launch()
        XCTAssertTrue(installed.waitForExistence(timeout: 15), app.debugDescription)
        installed.tap()
        waitForDesktop()
        run("cat /ipad-resume.txt", expecting: "ipad-touch-persisted", tapExecute: false)

        app.buttons["hide-desktop-controls"].tap()
        XCTAssertTrue(app.buttons["hide-desktop-controls"].waitForNonExistence(timeout: 5))
        desktop.pinch(withScale: 0.65, velocity: -1)
        XCTAssertFalse(app.buttons["hide-desktop-controls"].exists)
        XCTAssertFalse(app.buttons["show-desktop-controls"].exists)
        XCTAssertFalse(app.buttons["desktop-keyboard"].exists)
        let evidence = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
        evidence.name = "實機 iPad 重開後的 AgenticOS 桌面"
        evidence.lifetime = .keepAlways
        add(evidence)

        shutDownFromGuest()
        let removal = app.buttons[launcher.replacingOccurrences(of: "start-environment-", with: "delete-environment-")]
        removal.tap()
        let confirmation = app.alerts.firstMatch
        XCTAssertTrue(confirmation.waitForExistence(timeout: 5))
        XCTAssertTrue(confirmation.buttons["刪除"].exists)
        confirmation.buttons["取消"].tap()
        XCTAssertTrue(confirmation.waitForNonExistence(timeout: 5))
        XCTAssertTrue(installed.exists)
    }
}
#endif
