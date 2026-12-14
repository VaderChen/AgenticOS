import Foundation

enum DesktopScaling: String, CaseIterable {
    case smooth, pixel, antialias

    static func preference(pixel: Bool, antialias: Bool) -> Self {
        pixel ? .pixel : (antialias ? .antialias : .smooth)
    }

    func needsFilter(width: Int, height: Int, outputWidth: Int, outputHeight: Int) -> Bool {
        self == .antialias && (width > 2 * outputWidth || height > 2 * outputHeight)
    }
}

enum DesktopRefreshPolicy: String {
    case automatic, display, limit60, limit30

    func ceiling(lowPower: Bool, thermal: ProcessInfo.ThermalState) -> Int {
        switch self {
        case .display: return 240_000
        case .limit60: return 60_000
        case .limit30: return 30_000
        case .automatic:
            if lowPower || thermal == .serious || thermal == .critical { return 30_000 }
            return thermal == .fair ? 60_000 : 240_000
        }
    }
}

// 顯示偏好與客體工具分開處理，不讓客體指定宿主的偏好鍵。
struct AppleDisplayTools {
    static let read = "apple_display_settings"
    static let write = "apple_set_display"
    static let policyKey = "desktopRefreshPolicy"
    static let antialiasKey = "desktopAntialiasScaling"
    static let pixelKey = "desktopPixelScaling"
    static let permissionKey = "agentDisplayControl"
    let defaults: UserDefaults

    var allowsChanges: Bool { defaults.bool(forKey: Self.permissionKey) }

    static func definitions(writable: Bool, mcp: Bool) -> [[String: Any]] {
        let options = ["keep", "automatic", "display", "limit60", "limit30"]
        func tool(_ name: String, _ description: String, _ fields: [String: [String]]) -> [String: Any] {
            let schema: [String: Any] = [
                "type": "object", "additionalProperties": false, "required": fields.keys.sorted(),
                "properties": fields.mapValues { ["type": "string", "enum": $0] as [String: Any] }
            ]
            var item: [String: Any] = ["name": name, "description": description]
            if mcp {
                item["inputSchema"] = schema
                item["annotations"] = ["readOnlyHint": name == read, "destructiveHint": false,
                                       "idempotentHint": true, "openWorldHint": false]
            } else {
                item["type"] = "function"
                item["strict"] = true
                item["parameters"] = schema
            }
            return item
        }
        var catalog = [tool(read, "查詢 Apple App 桌面更新率偏好、像素縮放和目前電源與溫度政策上限。上限並非實測 FPS。執行中的桌面對話另提供 framebuffer，published_1s、presented_1s 分別是近一秒發布、呈現的畫格數。", [:])]
        if writable {
            catalog.append(tool(write, "依使用者要求調整 Apple App 桌面顯示偏好。refresh 可自動、跟隨螢幕或限制 60、30 FPS。scaling 可選平滑、像素或縮小抗鋸齒。未指定的項目填 keep。", [
                "refresh": options, "scaling": ["keep"] + DesktopScaling.allCases.map(\.rawValue)
            ]))
        }
        return catalog
    }

    func invoke(_ name: String, arguments: [String: Any], writable: Bool) -> [String: Any] {
        switch name {
        case Self.read:
            guard arguments.isEmpty else { return ["error": "查詢不接受參數"] }
        case Self.write:
            guard writable else { return ["error": "未允許 Agent 調整顯示"] }
            guard arguments.count == 2, let refresh = arguments["refresh"] as? String,
                  let scaling = arguments["scaling"] as? String,
                  refresh == "keep" || DesktopRefreshPolicy(rawValue: refresh) != nil,
                  scaling == "keep" || DesktopScaling(rawValue: scaling) != nil else {
                return ["error": "顯示參數無效，未修改設定"]
            }
            if refresh != "keep" { defaults.set(refresh, forKey: Self.policyKey) }
            if let mode = DesktopScaling(rawValue: scaling) {
                defaults.set(mode == .antialias, forKey: Self.antialiasKey)
                defaults.set(mode == .pixel, forKey: Self.pixelKey)
            }
        default:
            return ["error": "未知的顯示工具"]
        }
        let policy = DesktopRefreshPolicy(rawValue: defaults.string(forKey: Self.policyKey) ?? "") ?? .automatic
        let system = ProcessInfo.processInfo
        let cap = policy.ceiling(lowPower: system.isLowPowerModeEnabled, thermal: system.thermalState)
        let scaling = DesktopScaling.preference(pixel: defaults.bool(forKey: Self.pixelKey),
                                               antialias: defaults.bool(forKey: Self.antialiasKey))
        return ["refresh": policy.rawValue, "scaling": scaling.rawValue,
                "policy_max_fps": cap / 1000, "low_power": system.isLowPowerModeEnabled]
    }

    static func encode(_ value: [String: Any]) -> String {
        guard let data = try? JSONSerialization.data(withJSONObject: value, options: [.sortedKeys]) else {
            return #"{"error":"無法編碼結果"}"#
        }
        return String(decoding: data, as: UTF8.self)
    }

    #if os(macOS)
    // 獨立 stdio 程序在取得單一視窗鎖之前啟動，不會喚醒或搶佔桌面。
    func serve(writable: Bool) {
        var ready = false
        while let line = readLine() {
            func send(_ object: [String: Any]) {
                FileHandle.standardOutput.write(Data((Self.encode(object) + "\n").utf8))
            }
            guard line.utf8.count <= 16384,
                  let request = try? JSONSerialization.jsonObject(with: Data(line.utf8)) as? [String: Any] else {
                send(["jsonrpc": "2.0", "id": NSNull(), "error": ["code": -32700, "message": "無法讀取請求"]])
                continue
            }
            guard let id = request["id"] else { continue }
            func result(_ body: [String: Any]) { send(["jsonrpc": "2.0", "id": id, "result": body]) }
            func fail(_ code: Int, _ message: String) {
                send(["jsonrpc": "2.0", "id": id, "error": ["code": code, "message": message]])
            }
            guard request["jsonrpc"] as? String == "2.0",
                  id is String || (id is NSNumber && CFGetTypeID(id as CFTypeRef) != CFBooleanGetTypeID()),
                  let method = request["method"] as? String else {
                fail(-32600, "無效的請求")
                continue
            }
            let params = request["params"] as? [String: Any] ?? [:]
            switch method {
            case "initialize":
                let versions = ["2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"]
                guard let version = params["protocolVersion"] as? String else {
                    fail(-32602, "缺少協定版本")
                    continue
                }
                ready = true
                result(["protocolVersion": versions.contains(version) ? version : versions[0],
                        "capabilities": ["tools": ["listChanged": false]],
                        "serverInfo": ["name": "agenticos-apple-display", "version": "1.0"]])
            case "ping": result([:])
            case _ where !ready: fail(-32600, "尚未初始化")
            case "tools/list": result(["tools": Self.definitions(writable: writable, mcp: true)])
            case "tools/call":
                guard let name = params["name"] as? String,
                      name == Self.read || (writable && name == Self.write),
                      let args = (params["arguments"] ?? [String: Any]()) as? [String: Any] else {
                    fail(-32602, "工具名稱或參數無效")
                    continue
                }
                defaults.synchronize()
                let response = invoke(name, arguments: args, writable: writable)
                if name == Self.write && response["error"] == nil { defaults.synchronize() }
                result(["isError": response["error"] != nil, "structuredContent": response,
                        "content": [["type": "text", "text": Self.encode(response)]]])
            default: fail(-32601, "未知的方法")
            }
        }
    }
    #endif
}
