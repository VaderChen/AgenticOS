#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-control.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
{
    printf 'import Darwin\nimport Foundation\nenum LinuxDesktopProcess {\n'
    sed -n '/^    nonisolated static let packageLimit = /p' Sources/LinuxDesktopProcess.swift
    printf '}\n@MainActor\n'
    sed -n '/^final class DesktopControlPipe {/,/^}/p' Sources/LinuxDesktopProcess.swift
    cat <<'SWIFT'
@main struct Smoke {
    @MainActor static func main() async throws {
        let control = try DesktopControlPipe()
        let reader = control.pipe.fileHandleForReading
        let fd = reader.fileDescriptor
        precondition(fcntl(fd, F_SETFL, O_NONBLOCK) == 0)
        precondition(fcntl(control.pipe.fileHandleForWriting.fileDescriptor, F_GETFL) & O_NONBLOCK != 0)
        let down = Data("[\"pointer-unit\",0.5,0.4,true,false]\n".utf8)
        let up = Data("[\"pointer-unit\",0.6,0.3,false,false]\n".utf8)
        let close = Data("[\"exit\"]\n".utf8)
        var expected = Data()
        for _ in 0..<20000 {
            precondition(control.send(down))
            expected.append(down)
        }
        precondition(control.send(up) && control.send(close))
        expected.append(up)
        expected.append(close)
        // 匯入尚未排空時，連續送出安裝、啟動及輸入，必須依序送達。
        let text = "麻將\n🍀\n" + String(repeating: "A", count: 5 * 1024 * 1024)
        let package = Data(text.utf8)
        let install = Data("[\"app-library\",73,\"example.app\",\"zh-TW\"]\n".utf8)
        let launch = Data("[\"app-library\",76,\"example.app\",\"zh-TW\"]\n".utf8)
        precondition(!control.sendPackage("", language: "zh-TW"))
        precondition(control.sendPackage(text, language: "zh-TW"))
        expected.append(Data("[\"app-import\",\(package.count),\"zh-TW\"]\n".utf8))
        expected.append(package)
        for message in [install, launch, up] {
            guard control.send(message) else { throw NSError(domain: "大型套件後的控制指令遭拒絕", code: 1) }
            expected.append(message)
        }
        let oversized = Data(repeating: 1, count: 4 * 1024 * 1024 + 1)
        precondition(!control.send(oversized))
        var received = Data()
        var bytes = [UInt8](repeating:0, count:32768)
        for _ in 0..<2000 {
            let n = Darwin.read(fd, &bytes, bytes.count)
            if n > 0 { received.append(contentsOf:bytes.prefix(n)) }
            else { try await Task.sleep(for:.milliseconds(2)) }
            if received.count == expected.count { break }
        }
        precondition(received == expected)
        precondition(!control.send(oversized))
        try reader.close()
        precondition(!control.send(up))
        control.close()
        print("管線塞滿後的拖曳、放開、退出、大型套件後續指令、上限與斷線處理通過")
    }
}
SWIFT
} > "$work/test.swift"
xcrun swiftc -parse-as-library "$work/test.swift" -o "$work/test"
"$work/test"
