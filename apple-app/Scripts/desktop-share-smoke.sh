#!/bin/sh
# 直接載入正式分享型別，核對縮圖與系統取得的 PNG 資料。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-share.XXXXXXXX")
trap 'rm -f "$work/test.swift" "$work/check"; rmdir "$work"' EXIT
cat >"$work/test.swift" <<'SWIFT'
import SwiftUI
import CoreTransferable
import ImageIO
import UniformTypeIdentifiers
private struct DesktopScreenshot { let png: Data }
SWIFT
sed -n '/^private struct DesktopShareImage:/,/^private struct DesktopVolumePicker:/{ /DesktopVolumePicker:/!p; }' Sources/DesktopWorkspace.swift >>"$work/test.swift"
cat >>"$work/test.swift" <<'SWIFT'
@main struct Smoke {
    static func main() async throws {
        let ctx = CGContext(data:nil,width:2048,height:1024,bitsPerComponent:8,bytesPerRow:0,
            space:CGColorSpaceCreateDeviceRGB(),bitmapInfo:CGImageAlphaInfo.noneSkipLast.rawValue)!
        ctx.setFillColor(red:0.2,green:0.3,blue:0.7,alpha:1)
        ctx.fill(CGRect(x:0,y:0,width:300,height:150))
        let bytes = NSMutableData()
        let writer = CGImageDestinationCreateWithData(bytes, UTType.png.identifier as CFString,1,nil)!
        CGImageDestinationAddImage(writer,ctx.makeImage()!,nil)
        precondition(CGImageDestinationFinalize(writer))
        let data = bytes as Data
        let item = try DesktopShareImage(document:.init(png:data),name:"桌面")
        precondition(item.filename=="桌面.png" && item.thumbnail.width==1024 && item.thumbnail.height==512)
        precondition((try? DesktopShareImage(document:.init(png:Data()),name:"空白")) == nil)
        let provider = NSItemProvider()
        provider.register(item)
        let exported: Data = try await withCheckedThrowingContinuation { continuation in
            _ = provider.loadDataRepresentation(forTypeIdentifier:UTType.png.identifier) { value,error in
                if let value { continuation.resume(returning:value) }
                else { continuation.resume(throwing:error ?? CocoaError(.fileReadUnknown)) }
            }
        }
        precondition(exported==data)
        #if os(macOS)
        // 只用獨立測試剪貼簿，避免讀取或改動使用者的內容。
        let board = NSPasteboard.withUniqueName()
        defer { board.releaseGlobally() }
        let empty = try DesktopClipboardShare.read(board)
        precondition(empty == nil)
        let note = "第一行\n第二行 📎"
        board.setString(note, forType: .string)
        guard case .text(let text) = try DesktopClipboardShare.read(board) else { fatalError("文字") }
        board.clearContents()
        board.setString("https://example.org/a?q=1", forType: .string)
        guard case .link(let link) = try DesktopClipboardShare.read(board) else { fatalError("網址") }
        precondition(text == note && link.host == "example.org")
        board.clearContents()
        board.setData(data, forType: .png)
        guard case .image(let photo) = try DesktopClipboardShare.read(board) else { fatalError("圖片") }
        precondition(photo.png == data)
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: false)
        defer { try? FileManager.default.removeItem(at: root) }
        let urls = ["圖 1.png", "圖 2.png"].map { root.appendingPathComponent($0) }
        for url in urls { try data.write(to: url) }
        weak var released: DesktopSharedFile?
        try autoreleasepool {
            let removed = try DesktopSharedFile(urls[0])
            released = removed
            precondition(removed.bytes == data.count)
        }
        precondition(released == nil)
        print("移除項目後已釋放檔案物件，開始讀取測試剪貼簿檔案")
        board.clearContents()
        precondition(board.writeObjects(urls as [NSURL]))
        guard case .files(let files) = try DesktopClipboardShare.read(board) else { fatalError("多檔") }
        precondition(files.map { $0.url.lastPathComponent } == urls.map { $0.lastPathComponent })
        precondition(files.allSatisfy { $0.bytes == data.count })
        let alias = root.appendingPathComponent("alias")
        try FileManager.default.createSymbolicLink(at: alias, withDestinationURL: urls[0])
        precondition((try? DesktopSharedFile(alias)) == nil && (try? DesktopSharedFile(root)) == nil)
        print("剪貼簿讀取完成，開始核對檔案傳輸")
        let fileProvider = NSItemProvider()
        fileProvider.register(files[0])
        let copied: Data = try await withCheckedThrowingContinuation { continuation in
            _ = fileProvider.loadFileRepresentation(forTypeIdentifier: UTType.data.identifier) { url,error in
                do {
                    guard let url else { throw error ?? CocoaError(.fileReadUnknown) }
                    continuation.resume(returning: try Data(contentsOf: url))
                } catch { continuation.resume(throwing: error) }
            }
        }
        precondition(copied == data)
        func packet(_ req: GuestClipboardRequest, _ index: Int, _ tag: String, _ text: String = "") -> String {
            req.ticket + String(format: "%03d%05d", index, text.utf8.count) + tag + text
        }
        let request = GuestClipboardRequest()
        precondition(request.ticket.hasPrefix("V2:") && request.ticket.utf8.count == 39)
        let ignored = try request.consume(packet(GuestClipboardRequest(), 0, "T", "舊資料"), root: root)
        precondition(ignored == nil)
        var image = data.base64EncodedString()[...]
        var count = 0
        while !image.isEmpty {
            let part = String(image.prefix(16320))
            _ = try request.consume(packet(request, count, "P", part), root: root)
            image = image.dropFirst(part.count)
            count += 1
        }
        guard case .image(let received) = try request.consume(packet(request, count, "E"), root: root)
        else { fatalError("PNG") }
        precondition(received.png == data)
        let noteRequest = GuestClipboardRequest()
        let first = String(repeating: "中", count: 5439) + "abz"
        let second = "\u{301}文字📎"
        _ = try noteRequest.consume(packet(noteRequest, 0, "T", first), root: root)
        _ = try noteRequest.consume(packet(noteRequest, 1, "T", second), root: root)
        guard case .text(let joined) = try noteRequest.consume(packet(noteRequest, 2, "E"), root: root)
        else { fatalError("跨段文字") }
        precondition(joined.utf8.elementsEqual((first + second).utf8))
        for invalid in ["00000000E", "00100001Tx", "00000004T中", "00000000X", "00000001Tx"] {
            let check = GuestClipboardRequest()
            if invalid == "00000001Tx" {
                _ = try check.consume(packet(check, 0, "T", "x"), root: root)
            }
            do {
                _ = try check.consume(check.ticket + invalid, root: root)
                fatalError("接受異常封包")
            } catch {}
        }
        let missing = GuestClipboardRequest()
        _ = try missing.consume(packet(missing, 0, "T", "前段"), root: root)
        do {
            _ = try missing.consume(packet(missing, 2, "E"), root: root)
            fatalError("接受缺段內容")
        } catch {}
        let home = root.appendingPathComponent("home/agenticos")
        try FileManager.default.createDirectory(at: home, withIntermediateDirectories: true)
        let original = home.appendingPathComponent("分享.txt")
        try Data("原始".utf8).write(to: original)
        let list = GuestClipboardRequest()
        _ = try list.consume(packet(list, 0, "F", "/home/agenticos/分享.txt"), root: root)
        guard case .files(let selected) = try list.consume(packet(list, 1, "E"), root: root)
        else { fatalError("檔案") }
        try Data("後來".utf8).write(to: original)
        let snapshot = try Data(contentsOf: selected[0].url)
        precondition(snapshot == Data("原始".utf8))
        try FileManager.default.createSymbolicLink(at: home.appendingPathComponent("link"), withDestinationURL: urls[0])
        for name in ["link", "../agenticos/分享.txt", ".hidden", "../../圖 1.png"] {
            precondition((try? DesktopSharedFile.guest("/home/agenticos/" + name, root: root)) == nil)
        }
        let mixed = GuestClipboardRequest()
        _ = try mixed.consume(packet(mixed, 0, "T", "測試"), root: root)
        do {
            _ = try mixed.consume(packet(mixed, 1, "F", "/home/agenticos/分享.txt"), root: root)
            fatalError("不應接受混合內容")
        } catch {}
        #endif
        print("分享預覽、剪貼簿、檔案及 PNG 原始資料核對通過")
    }
}
SWIFT
xcrun --sdk iphoneos swiftc -parse-as-library -typecheck -target arm64-apple-ios17.0 -sdk "$(xcrun --sdk iphoneos --show-sdk-path)" "$work/test.swift"
xcrun --sdk macosx swiftc -parse-as-library "$work/test.swift" -o "$work/check"
"$work/check"
