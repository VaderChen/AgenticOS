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
        var catalog = [tool(read, "查詢 Apple App 更新率、縮放和電源與溫度政策上限。可連到執行中的桌面時另有 framebuffer。published_1s、presented_1s 是近一秒發布、上屏畫格數，靜止可為零。p95_ms 為呈現間隔上界，0 表示樣本不足，-1 表示超過 100 ms。gpu_samples_1s 是近一秒完成且有有效硬體計時的桌面繪製指令緩衝區數（至多 256）。gpu_p95_us、gpu_max_us 是其 GPU 執行耗時第 95 百分位及最大微秒數，無樣本時為 0。gpu_failures 為該佇列累計執行失敗次數。這些數字不代表整機 GPU 使用率或掉幀。drawable_width、drawable_height 是 Metal 輸出像素寬高，隱藏縮減時為 1 × 1。drawable_trims 是目前圖層累計的閒置縮減次數。framebuffer_slots、framebuffer_row_bytes、framebuffer_bytes 依序是顯示緩衝區槽數、每列位元組與完整容量。framebuffer_active_bytes 是目前已配置的畫格容量。完整容量扣掉此值即為省下的容量。framebuffer_expansions、framebuffer_trims 是備用畫格累計擴充與回收次數。metal_snapshots、cpu_snapshots 是累計桌面快照次數，包含內容未變。direct_panel_regions 和 direct_panel_bytes 是目前顯示緩衝區由 Metal 直接寫入的累計區域數與位元組，包含桌面與影片桌布，切換緩衝區會重新計數。direct_panel_batches 是其中一次寫入多個區域的批次數，direct_panel_batch_bytes 是這些批次的位元組數，已含在直寫總量內。這是傳輸量，不計入記憶體用量。fifo_depth、fifo_peak 是 FIFO 目前及最高深度，fifo_presented、fifo_waits 是累計上屏和等待次數。webview_buffers 是快照緩衝區數，webview_buffer_bytes 包含 webview_metal_bytes，webview_metal_frames 是桌面工作階段累計的 GPU 快照比對次數。webview_packed_count 是目前已縮減的靜止快照數，webview_packed_bytes 是其占用量，已含於快照總量。webview_original_bytes 是同批原始像素大小。兩者相減可得淨節省量。webview_reused_bytes 只計重複區塊省去的原色資料，不另加總。webview_gpu_samples_1s、webview_gpu_p95_us、webview_gpu_max_us 分別是近一秒 WebView 快照比對指令的有效 GPU 計時筆數（至多 256）、P95、最大微秒數，無樣本時為 0。webview_gpu_failures 是工作階段累計的快照指令執行失敗次數。webview_frames、webview_row_frames 是工作階段累計送出的畫格數及其中使用矩形差分的畫格數。webview_payload_bytes、webview_full_bytes 分別是這些畫格實際送出的資料量與若全幅傳送時的位元組數，均不含封包標頭。App 記憶體、快照與 Metal 配置可能重疊，請勿相加。", [:])]
        if writable {
            catalog.append(tool(write, "依使用者要求調整 Apple App 桌面顯示偏好。refresh 可自動、跟隨螢幕或限制 60、30 FPS。scaling 可選平滑、像素或縮小抗鋸齒。未指定的項目填 keep。", [
                "refresh": options, "scaling": ["keep"] + DesktopScaling.allCases.map(\.rawValue)
            ]))
        }
        return catalog
    }

    func invoke(_ name: String, arguments: [String: Any], writable: Bool,
                frameStatistics: (() -> [String: Any]?)? = nil) -> [String: Any] {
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
        var result: [String: Any] = ["refresh": policy.rawValue, "scaling": scaling.rawValue,
                                    "policy_max_fps": cap / 1000, "low_power": system.isLowPowerModeEnabled]
        if name == Self.read, let snapshot = frameStatistics?() {
            result["framebuffer"] = snapshot
        }
        return result
    }

    static func encode(_ value: [String: Any]) -> String {
        guard let data = try? JSONSerialization.data(withJSONObject: value, options: [.sortedKeys]) else {
            return #"{"error":"無法編碼結果"}"#
        }
        return String(decoding: data, as: UTF8.self)
    }

    #if os(macOS)
    // 獨立 stdio 程序在取得單一視窗鎖之前啟動，不會喚醒或搶佔桌面。
    func serve(writable: Bool, frameStatistics: (() -> [String: Any]?)? = nil) {
        Self.serveTools(server: "agenticos-apple-display", catalog: Self.definitions(writable: writable, mcp: true)) { name, args in
            defaults.synchronize()
            let response = invoke(name, arguments: args, writable: writable, frameStatistics: frameStatistics)
            if name == Self.write && response["error"] == nil { defaults.synchronize() }
            return response
        }
    }

    static func serveTools(server: String, catalog: [[String: Any]],
                           invoke: (String, [String: Any]) -> [String: Any]) {
        var ready = false
        while let call = nextCall(server: server, catalog: catalog, ready: &ready) {
            call.reply(invoke(call.name, call.arguments))
        }
    }

    struct ToolCall {
        let name: String
        let arguments: [String: Any]
        let reply: ([String: Any]) -> Void
    }

    // 同步工具與需等待網路的工具共用協定，每次只讀到第一筆可執行的呼叫。
    static func nextCall(server: String, catalog: [[String: Any]], ready: inout Bool) -> ToolCall? {
        let names = Set(catalog.compactMap { $0["name"] as? String })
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
                        "serverInfo": ["name": server, "version": "1.0"]])
            case "ping": result([:])
            case _ where !ready: fail(-32600, "尚未初始化")
            case "tools/list": result(["tools": catalog])
            case "tools/call":
                guard let name = params["name"] as? String,
                      names.contains(name),
                      let args = (params["arguments"] ?? [String: Any]()) as? [String: Any] else {
                    fail(-32602, "工具名稱或參數無效")
                    continue
                }
                return ToolCall(name: name, arguments: args) { response in
                    result(["isError": response["error"] != nil, "structuredContent": response,
                            "content": [["type": "text", "text": Self.encode(response)]]])
                }
            default: fail(-32601, "未知的方法")
            }
        }
        return nil
    }
    #endif
}
