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
        var received = Data()
        var bytes = [UInt8](repeating:0, count:32768)
        for _ in 0..<2000 {
            let n = Darwin.read(fd, &bytes, bytes.count)
            if n > 0 { received.append(contentsOf:bytes.prefix(n)) }
            else { try await Task.sleep(for:.milliseconds(2)) }
            if received.count == expected.count { break }
        }
        precondition(received == expected)
        try reader.close()
        precondition(!control.send(up))
        control.close()
        print("管線塞滿後仍能依序送出拖曳、放開與退出，斷線處理通過")
    }
}
SWIFT
} > "$work/test.swift"
xcrun swiftc -parse-as-library "$work/test.swift" -o "$work/test"
"$work/test"
