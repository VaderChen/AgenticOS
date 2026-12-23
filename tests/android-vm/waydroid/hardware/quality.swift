// 只讀取隔離測試的螢幕截圖。回傳 1080p60 選單項目的中央位置。
import Foundation
import ImageIO
import Vision

func selection(_ url: URL, _ step: String) throws -> (Int, Int)? {
    guard let source = CGImageSourceCreateWithURL(url as CFURL, nil),
          let image = CGImageSourceCreateImageAtIndex(source, 0, nil) else { return nil }
    let request = VNRecognizeTextRequest()
    request.recognitionLevel = .accurate
    request.usesLanguageCorrection = false
    request.minimumTextHeight = 0.007
    if step != "1080p60" { request.recognitionLanguages = ["zh-Hant", "en-US"] }
    try VNImageRequestHandler(cgImage: image).perform([request])
    var rows = [String: [CGRect]]()
    for observation in request.results ?? [] {
        guard let label = observation.topCandidates(1).first?.string.lowercased() else { continue }
        rows[label, default: []].append(observation.boundingBox)
    }
    let target: CGRect
    switch step {
    case "settings":
        let candidates = rows.filter { $0.key.contains("自動") && $0.key.contains("p") }.flatMap(\.value)
        guard candidates.count == 1, let item = candidates.first, let speed = rows["播放速度"]?.first,
              (0.035...0.09).contains(item.midY - speed.midY) else { return nil }
        target = item
    case "advanced":
        guard rows.keys.contains(where: { $0.contains("畫質") }),
              let items = rows["進階"], items.count == 1, let item = items.first else { return nil }
        target = item
    case "1080p60":
        // 只接受同一欄相鄰的兩個畫質項目，排除標題和目前畫質。
        guard let high = rows[step], high.count == 1, let item = high.first,
              let lower = rows["720p60"], lower.count == 1, let other = lower.first,
              abs(item.minX - other.minX) < 0.015,
              (0.035...0.13).contains(abs(item.midY - other.midY)) else { return nil }
        target = item
    default:
        return nil
    }
    return (Int(target.midX * CGFloat(image.width)), Int((1 - target.midY) * CGFloat(image.height)))
}

do {
    let args = CommandLine.arguments
    guard (2...3).contains(args.count),
          let (x,y) = try selection(URL(fileURLWithPath: args[1]), args.count == 3 ? args[2] : "1080p60") else { exit(1) }
    print(x, y)
} catch {
    exit(2)
}
