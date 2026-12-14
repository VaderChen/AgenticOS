#!/bin/sh
# 直接編譯正式的更新率與畫格時序邏輯，不需要啟動客體或連接高更新率螢幕。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/desktop-refresh.XXXXXXXX")
trap 'rm -f "$work/main.swift" "$work/check"; rmdir "$work"' EXIT
{
    echo 'import Foundation'
    echo 'import QuartzCore'
    sed -n '/^enum DesktopRefreshPolicy:/,/^}/p' Sources/AppleDisplayTools.swift
    sed -n '/^struct DesktopFramePacing/,/^final class AppleMetalFrames:/ { /^final class AppleMetalFrames:/!p; }' Sources/iPadDesktopCanvas.swift
    cat <<'SWIFT'
extension AppleDesktopRefresh {
    func testSample(_ hz: Double) { sample(period: 1 / hz) }
}

@main
struct RefreshSmoke {
    @MainActor static func main() {
        var rates: [Int] = []
        var pacing = DesktopFramePacing()
        let refresh = AppleDesktopRefresh { rate, interval in
            rates.append(rate)
            pacing.interval = interval
        }
        refresh.configure(maximum: 120) { _, _ in nil }
        refresh.updateTarget(lowPower: false, thermal: .nominal)
        precondition(rates.last == 120_000 && pacing.interval == 0)
        refresh.updateTarget(lowPower: false, thermal: .fair)
        precondition(rates.last == 60_000)
        refresh.updateTarget(lowPower: false, thermal: .serious)
        precondition(rates.last == 30_000)
        let count = rates.count
        refresh.testSample(120)
        refresh.testSample(120)
        refresh.updateTarget(lowPower: true, thermal: .nominal)
        precondition(rates.count == count)
        precondition(pacing.delay(at: 1) == 0)
        pacing.submitted(at: 1, fifo: false)
        precondition(abs(pacing.delay(at: 1.01) - (1.0 / 30 - 0.01)) < 0.000001)
        precondition(pacing.delay(at: 1.04) == 0)
        pacing.submitted(at: 1.04, fifo: true)
        precondition(pacing.delay(at: 1.041) == 0)
        refresh.updateTarget(lowPower: false, thermal: .nominal)
        precondition(rates.last == 120_000 && pacing.interval == 0)
        refresh.policy = .limit60
        precondition(rates.last == 60_000)
        refresh.configure(maximum: 60, fixedPeriod: 1 / 59.94) { _, _ in fatalError() }
        precondition(rates.last == 59_940 && pacing.interval == 0)
        refresh.policy = .limit30
        precondition(rates.last == 30_000)
        refresh.policy = .display
        refresh.updateTarget(lowPower: true, thermal: .critical)
        precondition(rates.last == 59_940 && pacing.interval == 0)
        refresh.stop()
        let stopped = rates.count
        refresh.policy = .automatic
        refresh.updateTarget(lowPower: true, thermal: .critical)
        precondition(rates.count == stopped)
        print("桌面更新率、自動節能、手動上限、畫格等待與 FIFO 時序通過")
    }
}
SWIFT
} > "$work/main.swift"
xcrun swiftc -parse-as-library -target "$(uname -m)-apple-macos14.0" "$work/main.swift" -o "$work/check"
"$work/check"
