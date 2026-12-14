// 與 Sources/AppleDisplayTools.swift 一起編譯，檢查舊偏好與二倍縮小的分界。
import Foundation

@main
struct ScalingSmoke {
    static func main() {
        precondition(DesktopScaling.preference(pixel: false, antialias: false) == .smooth)
        precondition(DesktopScaling.preference(pixel: true, antialias: false) == .pixel)
        precondition(DesktopScaling.preference(pixel: true, antialias: true) == .pixel)
        precondition(DesktopScaling.preference(pixel: false, antialias: true) == .antialias)
        for mode in DesktopScaling.allCases {
            for (width, height) in [(3840,2160), (1920,1080), (1919,1080), (1920,1079), (960,540)] {
                let enabled = mode.needsFilter(width: 3840, height: 2160, outputWidth: width, outputHeight: height)
                precondition(enabled == (mode == .antialias && (width < 1920 || height < 1080)))
            }
        }
        print("三種縮放模式、舊偏好與縮小臨界值通過")
    }
}
