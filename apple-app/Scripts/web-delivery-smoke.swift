// 由 web-snapshot-smoke.sh 與正式的 GuestWebView 同檔編譯，透過本機 socketpair 核對收發內容。
#sourceLocation(file: "web-delivery-smoke.swift", line: 3)
private extension GuestWebView {
    static func checkDelivery() async throws {
        // 測試視窗全程在螢幕外，僅在量測時避免背景節流影響取樣，仍允許系統休眠。
        let process = ProcessInfo.processInfo
        let activity = process.beginActivity(options: .userInitiatedAllowingIdleSystemSleep,
                                             reason: "驗證 WebKit 快照的傳輸與回收")
        defer { process.endActivity(activity) }
        var pair = [Int32](repeating: -1, count: 2)
        precondition(socketpair(AF_UNIX, SOCK_STREAM, 0, &pair) == 0)
        for fd in pair { precondition(fcntl(fd, F_SETFL, O_NONBLOCK) == 0) }
        let container = NSView(frame: CGRect(x: 0, y: 0, width: 1600, height: 1000))
        let window = NSWindow(contentRect: container.frame, styleMask: [.borderless], backing: .buffered, defer: false)
        window.setFrameOrigin(CGPoint(x: -8000, y: -8000))
        window.contentView = container
        window.orderBack(nil)
        let usage = WebSnapshotUsage()
        let service = GuestWebView(fd: pair[0], container: container, snapshotUsage: usage)
        defer { service.close(); Darwin.close(pair[1]); window.orderOut(nil) }

        func issue(_ kind: Int, _ x: Int = 0, _ y: Int = 0, _ source: String = "") {
            let data = Data(source.utf8)
            var header = WebPacket(type: UInt32(kind), x: UInt32(x), y: UInt32(y), bytes: UInt32(data.count))
            var request = withUnsafeBytes(of: &header) { Data($0) }
            request.append(data)
            precondition(request.withUnsafeBytes { Darwin.send(pair[1], $0.baseAddress, $0.count, 0) } == request.count)
        }
        func read(_ count: Int) async throws -> Data {
            var data = Data(count: count), offset = 0
            let deadline = ProcessInfo.processInfo.systemUptime + 8
            while offset < count {
                let got = data.withUnsafeMutableBytes {
                    Darwin.recv(pair[1], $0.baseAddress!.advanced(by: offset), count - offset, 0)
                }
                if got > 0 { offset += got; continue }
                precondition(got < 0 && (errno == EAGAIN || errno == EINTR) &&
                             ProcessInfo.processInfo.systemUptime < deadline, "讀取 WebView 快照失敗或逾時")
                try await Task.sleep(for: .milliseconds(1))
            }
            return data
        }
        var previous = Data()
        var sent: UInt64 = 0, rows: UInt64 = 0, bytes: UInt64 = 0, full: UInt64 = 0
        func verifyTotals(_ packet: WebPacket) {
            sent += 1
            if packet.type & UInt32(WEB_RAW_ROWS_FLAG) != 0 { rows += 1 }
            bytes += UInt64(packet.bytes)
            full += UInt64(packet.x) * UInt64(packet.y) * 4
            let totals = usage.current
            precondition(totals.frames == sent && totals.rowFrames == rows)
            precondition(totals.payloadBytes == bytes && totals.fullBytes == full)
        }
        func frame(_ expected: Int, _ width: Int, _ height: Int, groups: Bool = true, maxBytes: Int? = nil) async throws {
            let header = try await read(MemoryLayout<WebPacket>.size)
            var packet = header.withUnsafeBytes { $0.loadUnaligned(as: WebPacket.self) }
            precondition(web_valid_frame(&packet) != 0 && packet.x == width && packet.y == height && packet.type == expected)
            let payload = try await read(Int(packet.bytes))
            if let maxBytes { precondition(payload.count <= maxBytes) }
            verifyTotals(packet)
            if expected == WEB_FRAME {
                previous = payload
            } else if expected == WEB_FRAME | WEB_RAW_ROWS_FLAG {
                var parts = [WebPixelSpan](repeating: WebPixelSpan(), count: WEB_RAW_MAX_SPANS)
                var lines = [UInt16](repeating: 0, count: WEB_RAW_MAX_SPANS)
                var extent = WebPixelSpan(), changed: UInt32 = 0
                let result = previous.withUnsafeMutableBytes { dst in
                    payload.withUnsafeBytes { src in
                        web_apply_rows(dst.bindMemory(to: UInt32.self).baseAddress, packet.x, packet.y,
                                       src.bindMemory(to: UInt32.self).baseAddress, packet.bytes / 4, groups ? 1 : 0,
                                       &extent, &parts, &lines, &changed)
                    }
                }
                precondition(result == WEB_SPANS_CHANGED && changed > 0 && payload.count < previous.count / 4)
            } else if expected == WEB_FRAME | WEB_RAW_SPANS_FLAG {
                let result = previous.withUnsafeMutableBytes { dst in
                    payload.withUnsafeBytes { src in
                        web_apply_raw_spans(dst.bindMemory(to: UInt32.self).baseAddress, packet.x * packet.y,
                                            src.bindMemory(to: UInt32.self).baseAddress, packet.bytes / 4, nil)
                    }
                }
                precondition(result == WEB_SPANS_CHANGED)
            } else {
                let start = Int(payload.withUnsafeBytes { $0.loadUnaligned(as: UInt32.self) }) * 4
                precondition(start + payload.count - 4 <= previous.count)
                previous.replaceSubrange(start..<(start + payload.count - 4), with: payload.dropFirst(4))
            }
            precondition(previous == service.previousFrame.raw)
            print("WebKit 封包還原通過", packet.type, width, height, payload.count)
        }

        let hello = try await read(MemoryLayout<WebPacket>.size)
        let ready = hello.withUnsafeBytes { $0.loadUnaligned(as: WebPacket.self) }
        precondition(ready.type == WEB_READY && ready.x & UInt32(WEB_VISIBILITY_SUPPORT) != 0)
        let w = 1511, h = 947
        let legacy = WEB_RAW_DELTA_SUPPORT | WEB_RAW_SPANS_SUPPORT
        let rectangles = WEB_RAW_ROWS_SUPPORT | WEB_ROW_GROUPS_SUPPORT
        precondition(ready.x & UInt32(rectangles) == UInt32(rectangles))
        issue(WEB_FEATURES, legacy)
        issue(WEB_LOAD, w, h, """
            <body style="margin:0;background:#285078!important">
            <div id="dot" style="position:absolute;top:80px;left:15px;width:27px;height:60px;background:#234567"></div>
            </body>
            """)
        try await frame(WEB_FRAME, w, h)
        let web = service.view!
        func change(_ script: String) async throws {
            _ = try await web.evaluateJavaScript(script)
            try await Task.sleep(for: .milliseconds(70))
            // 未收到 ACK 前不得更新基準。
            precondition(service.awaitingAck && previous == service.previousFrame.raw)
            issue(WEB_ACK)
        }
        try await change("document.querySelector('#dot').style.background='#e51b23'")
        try await frame(WEB_FRAME | WEB_RAW_SPANS_FLAG, w, h)
        try await change("document.querySelector('#dot').style.height='59px'")
        try await frame(WEB_FRAME | WEB_RAW_DELTA_FLAG, w, h)
        try await change("document.querySelector('#dot').style.height='659px'")
        try await frame(WEB_FRAME, w, h)
        // 單一矩形不需要分帶。未協商時禁止並列傳送。
        issue(WEB_FEATURES, legacy | WEB_RAW_ROWS_SUPPORT)
        try await change("document.querySelector('#dot').style.height='59px'")
        try await frame(WEB_FRAME | WEB_RAW_ROWS_FLAG, w, h, groups: false)
        issue(WEB_FEATURES, legacy | rectangles)
        // 長直條和兩側並列的動畫。未協商矩形時必須沿用舊協定。
        try await change("document.querySelector('#dot').style.height='659px'")
        try await frame(WEB_FRAME | WEB_RAW_ROWS_FLAG, w, h)
        try await change("""
            const other = document.querySelector('#dot').cloneNode();
            other.id = 'second';
            other.style.left = '1250px';
            document.body.appendChild(other);
            document.querySelector('#dot').style.background = '#12cd56'
            """)
        try await frame(WEB_FRAME | WEB_RAW_ROWS_FLAG, w, h)
        try await change("document.querySelector('#second').remove(); document.querySelector('#dot').style.height='59px'")
        try await frame(WEB_FRAME | WEB_RAW_ROWS_FLAG, w, h)
        // 不同高度的兩欄更新，以及多條窄幅軌跡。基準必須能用實際封包逐點還原。
        try await change("""
            (() => {
                const box = document.createElement('div');
                box.id = 'bands';
                function mark(x,y,w,h) {
                    const node = document.createElement('div');
                    Object.assign(node.style,{position:'absolute',left:x+'px',top:y+'px',
                        width:w+'px',height:h+'px',background:'#ec4b3a'});
                    box.appendChild(node);
                }
                mark(160,40,12,320);
                mark(460,80,12,240);
                document.body.appendChild(box);
            })()
            """)
        print("不同高度雙欄")
        try await frame(WEB_FRAME | WEB_RAW_ROWS_FLAG, w, h, maxBytes: 48 * 1024)
        try await change("document.getElementById('bands').remove()")
        try await frame(WEB_FRAME | WEB_RAW_ROWS_FLAG, w, h, maxBytes: 48 * 1024)
        try await change("""
            (() => {
                const box = document.createElement('div');
                box.id = 'tracks';
                for(let row=0;row<50;row++)for(let col=0;col<4;col++){
                    const node = document.createElement('div');
                    Object.assign(node.style,{position:'absolute',left:(120+col*360+(row%2)*3)+'px',
                        top:(32+16*row)+'px',width:'8px',height:'16px',background:'#4ab76d'});
                    box.appendChild(node);
                }
                document.body.appendChild(box);
            })()
            """)
        print("四條軌跡")
        try await frame(WEB_FRAME | WEB_RAW_ROWS_FLAG, w, h, maxBytes: 192 * 1024)
        try await change("document.getElementById('tracks').remove()")
        try await frame(WEB_FRAME | WEB_RAW_ROWS_FLAG, w, h, maxBytes: 192 * 1024)
        issue(WEB_RESIZE, w - 2, h - 2)
        issue(WEB_ACK)
        try await frame(WEB_FRAME, w - 2, h - 2)
        issue(WEB_ACK)
        func waitUntil(line: Int = #line, _ condition: () -> Bool) async throws {
            for _ in 0..<300 {
                if condition() { return }
                try await Task.sleep(for: .milliseconds(20))
            }
            print("快照狀態逾時，web-delivery-smoke.swift 第 \(line) 行",
                  service.width, service.height, "靜止秒數", service.unchangedDuration,
                  "等待確認", service.awaitingAck, "擷取中", service.snapshotActive,
                  "已排程", service.timer != nil, usage.current)
            throw LocalToolFailure("等候快照狀態逾時")
        }
        try await waitUntil { !service.awaitingAck && service.unchangedSince != nil }
        let large = usage.current
        precondition(large.buffers == 2 && large.metalBytes == large.bytes && large.bytes >= 8*(w-2)*(h-2))
        print("大視窗快照", large)
        // 連續縮小不到一半。確認基準可在不增加封包的情況下換小，下一次仍能用差分。
        for (x, y) in [(1920,1080), (1511,947), (1152,880), (960,704)] {
            issue(WEB_RESIZE, x, y)
            try await frame(WEB_FRAME, x, y)
            issue(WEB_ACK)
            // 先核對縮小後的原始基準，再等待壓縮及後續探測。避免在兩種穩定狀態的交界取樣。
            try await waitUntil {
                !service.awaitingAck && service.unchangedDuration >= WebSnapshotUsage.idleThreshold &&
                    !service.snapshotActive
            }
            let sample = usage.current
            print("穩定尺寸", x, y, sample.buffers, sample.bytes, sample.metalBytes, sample.frames)
            let capacity = SnapshotBitmap.capacityFor(width: x, height: y)
            let metal = x * y >= WebSnapshotUsage.minimumMetalPixels
            let bytes = 2 * (metal ? capacity + capacity / 32 : capacity)
            precondition(sample.buffers == 2 && sample.bytes == bytes && sample.metalBytes == (metal ? bytes : 0))
            precondition(previous == service.previousFrame.raw && sample.frames == sent)
            try await waitUntil { service.previousFrame.packed != nil && !service.snapshotActive }
            let start = usage.current
            let packedAt = service.lastSnapshot
            try await waitUntil { service.lastSnapshot >= packedAt + 0.45 && !service.snapshotActive }
            let packed = usage.current
            precondition(packed.buffers == 2 && packed.bytes == start.bytes && packed.bytes < sample.bytes * 3 / 4)
            precondition(packed.packedCount == 1 && packed.originalBytes == x*y*4)
            precondition(packed.packedBytes == packed.bytes - bytes/2 && packed.reusedBytes > 0)
            precondition(packed.packedBytes == start.packedBytes && packed.reusedBytes == start.reusedBytes)
            precondition(packed.metalBytes == (metal ? packed.bytes : 0) && packed.metalFailures == 0)
            precondition(metal ? packed.metalFrames > start.metalFrames : packed.metalFrames == start.metalFrames)
            precondition(packed.frames == sent && service.previousFrame.count == previous.count)
            print("縮減後尺寸", x, y, packed.buffers, packed.bytes, packed.metalBytes, packed.frames)
            print("原圖、縮減後資料、重用原色位元組", packed.originalBytes, packed.packedBytes, packed.reusedBytes)
            _ = try await web.evaluateJavaScript("document.getElementById('dot').style.height='60px'")
            try await frame(WEB_FRAME | WEB_RAW_DELTA_FLAG, x, y)
            try await change("document.getElementById('dot').style.height='59px'")
            try await frame(WEB_FRAME | WEB_RAW_DELTA_FLAG, x, y)
            issue(WEB_ACK)
            try await waitUntil { !service.awaitingAck && service.unchangedSince != nil }
        }
        issue(WEB_RESIZE, 480, 320)
        try await frame(WEB_FRAME, 480, 320)
        // 尺寸通知送達前，大視窗可能已開始下一次 Metal 比對。
        // 首張小畫格送達、尚未 ACK 時才取基準，此後的靜止探測應全部走 CPU。
        let metalAtResize = usage.current.metalFrames
        issue(WEB_ACK)
        try await waitUntil { !service.awaitingAck && service.unchangedSince != nil }
        let small = usage.current
        precondition(small.buffers == 2 && small.bytes == 2*768*1024 && small.metalBytes == 0)
        precondition(small.metalFrames == metalAtResize)
        print("縮小後快照", small)

        // 小視窗用 CPU 找出完全相同的矩形。確認取消協商後會回傳完整畫格。
        _ = try await web.evaluateJavaScript("document.querySelector('#dot').style.height='209px'")
        try await frame(WEB_FRAME | WEB_RAW_ROWS_FLAG, 480, 320)
        try await change("""
            document.body.insertAdjacentHTML('beforeend',
                '<div id="columns"><div style="position:absolute;left:48px;top:10px;width:5px;height:240px;background:red"></div>' +
                '<div style="position:absolute;left:230px;top:30px;width:5px;height:200px;background:red"></div></div>')
            """)
        try await frame(WEB_FRAME | WEB_RAW_ROWS_FLAG, 480, 320, maxBytes: 16 * 1024)
        try await change("document.getElementById('columns').remove()")
        try await frame(WEB_FRAME | WEB_RAW_ROWS_FLAG, 480, 320, maxBytes: 16 * 1024)
        issue(WEB_FEATURES, legacy | WEB_ROW_GROUPS_SUPPORT)
        try await change("document.querySelector('#dot').style.height='59px'")
        try await frame(WEB_FRAME, 480, 320)
        issue(WEB_ACK)
        try await waitUntil { !service.awaitingAck && service.unchangedSince != nil }

        // 短暫遮蔽期間更新頁面，恢復後應沿用基準送出差分。
        service.configureDisplay(period: 1/60, visible: false)
        _ = try await web.evaluateJavaScript("document.querySelector('#dot').style.height='58px'")
        try await Task.sleep(for: .milliseconds(80))
        service.configureDisplay(period: 1/60, visible: true)
        try await frame(WEB_FRAME | WEB_RAW_DELTA_FLAG, 480, 320)
        precondition(usage.current.bytes == small.bytes)
        // 保留未確認的畫格。長時間隱藏應清掉快取，恢復後仍須等待 ACK。
        service.configureDisplay(period: 1/60, visible: false)
        service.configureDisplay(period: 1/30, visible: false)
        try await waitUntil { usage.current.buffers == 0 }
        let hidden = usage.current
        precondition(hidden.bytes == 0 && hidden.metalBytes == 0 && service.previousFrame.isEmpty)
        precondition(hidden.packedCount == 0 && hidden.originalBytes == 0 &&
                     hidden.packedBytes == 0 && hidden.reusedBytes == 0)
        print("隱藏後快照", hidden)
        service.configureDisplay(period: 1/60, visible: true)
        try await Task.sleep(for: .milliseconds(100))
        precondition(service.awaitingAck && usage.current.buffers == 0)
        let saved = previous
        issue(WEB_ACK)
        try await frame(WEB_FRAME, 480, 320)
        precondition(previous == saved)
        // 個別視窗與整個主機的可見狀態互不覆寫。兩者皆可見時才恢復。
        issue(WEB_VISIBILITY, 0)
        try await waitUntil { !service.visible }
        service.configureDisplay(period: 1/60, visible: false)
        service.configureDisplay(period: 1/60, visible: true)
        precondition(!service.visible)
        issue(WEB_ACK)
        try await waitUntil { usage.current.buffers == 0 && !service.awaitingAck }
        service.configureDisplay(period: 1/60, visible: false)
        issue(WEB_VISIBILITY, 1)
        try await waitUntil { service.pageVisible }
        precondition(!service.visible && usage.current.buffers == 0)
        // 刻意縮小通訊端，讓部分畫格仍由傳送佇列持有，隱藏回收不能破壞傳輸。
        var limit: Int32 = 32768
        precondition(setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &limit, socklen_t(MemoryLayout.size(ofValue: limit))) == 0)
        service.configureDisplay(period: 1/60, visible: true)
        try await waitUntil { service.awaitingAck && service.sent > 0 }
        issue(WEB_VISIBILITY, 0)
        try await waitUntil { !service.visible && service.previousFrame.isEmpty }
        precondition(usage.current.buffers == 1 && usage.current.frames == sent)
        let header = try await read(MemoryLayout<WebPacket>.size)
        let pending = header.withUnsafeBytes { $0.loadUnaligned(as: WebPacket.self) }
        precondition(pending.type == WEB_FRAME && pending.bytes == saved.count)
        let remaining = try await read(Int(pending.bytes))
        precondition(remaining == saved)
        verifyTotals(pending)
        try await waitUntil { usage.current.buffers == 0 }
        issue(WEB_VISIBILITY, 1)
        issue(WEB_ACK)
        try await frame(WEB_FRAME, 480, 320)
        issue(WEB_VISIBILITY, 2)
        try await waitUntil { !service.connected && usage.current.buffers == 0 }
        print("WebKit 實際頁面、背壓、縮放、靜止頁、主機和客體隱藏、部分寫入及恢復驗證通過")
    }
}

NSApplication.shared.setActivationPolicy(.prohibited)
Task { @MainActor in
    do { try await GuestWebView.checkDelivery(); exit(0) }
    catch { print(error); exit(1) }
}
NSApp.run()
#sourceLocation()
