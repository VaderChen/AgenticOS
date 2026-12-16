#!/bin/sh
# 直接使用宿主的音量控制及觀察器，不載入媒體或輸出音訊。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-volume.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
src=Sources/DesktopWorkspace.swift
{
cat <<'SWIFT'
import AVKit
@MainActor final class Host {
    var surface: NSView?
    var currentTicket: UInt32?
SWIFT
sed -n '/^    struct PlaybackVolume {/,/^    private var currentTicket:/{ /private var currentTicket:/!p; }' "$src"
echo '    func retry(_ player: AVPlayer) { reportVolume(player) }
    func receive(_ text: String) {'
sed -n '/^        if text.hasPrefix("volume ") {/,/^        }$/p' "$src"
echo '    }
    func start(_ player: AVPlayer, ticket: UInt32?) {
        currentTicket = ticket
        volumeObservers.removeAll()
        let view = AVPlayerView()
        volumeState.start(player)
        view.player = player
        surface = view'
sed -n '/^        if ticket != nil {/,/^        }$/p' "$src"
echo '    }
}'
cat <<'SWIFT'
let host = Host()
var reports = [String]()
host.volumeReport = { reports.append($0); return true }
let first = AVPlayer()
host.start(first,ticket:1)
precondition(reports == ["volume 1 0 100 100"])
host.receive("volume 1 1 37")
precondition(reports.last == "volume 1 1 37 37" && abs(first.volume - 0.37) < 0.001)
host.receive("volume 1 2 0")
precondition(first.isMuted && reports.last == "volume 1 2 0 37")
for invalid in ["volume 1 1 90","volume 2 3 40","volume 1 3 101","volume 1 3 80 extra"] {
    host.receive(invalid)
    precondition(first.isMuted && reports.count == 3)
}
let second = AVPlayer()
host.start(second,ticket:2)
precondition(second.isMuted && reports.last == "volume 2 0 0 37")
host.receive("volume 2 1 37")
precondition(!second.isMuted && reports.last == "volume 2 1 37 37")
first.volume = 0.1
second.volume = 0.68
let until = Date().addingTimeInterval(2)
while reports.last != "volume 2 1 68 68" && Date() < until {
    RunLoop.main.run(until: Date().addingTimeInterval(0.01))
}
precondition(reports.last == "volume 2 1 68 68")
host.volumeReport = { _ in false }
host.receive("volume 2 2 42")
precondition(reports.last == "volume 2 1 68 68")
host.volumeReport = { reports.append($0); return true }
host.retry(second)
let count = reports.count
host.retry(second)
precondition(reports.last == "volume 2 2 42 42" && reports.count == count)
print("AVPlayer 音量、靜音、換曲、過期指令與本機滑桿回報通過")
SWIFT
} >"$work/main.swift"
xcrun swiftc -swift-version 6 "$work/main.swift" -o "$work/test"
"$work/test"
