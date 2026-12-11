// 將 Metal 讀回的完整磨砂面板與共用協定的整數運算逐像素比對。
import Foundation
import Metal

struct GlassTestError: Error {
    let message: String
}

func mix(_ first: UInt32, _ second: UInt32, _ weight: UInt32) -> UInt32 {
    (first * (255 - weight) + second * weight + 127) / 255
}

func glassCoordinate(_ pixel: Int, _ span: Int, _ refract: Bool) -> Int {
    guard refract else { return pixel }
    let left = min(max(10 - pixel, 0), 10) / 3
    let right = min(max(pixel - span + 11, 0), 10) / 3
    return min(max(pixel + left - right, 0), span - 1)
}

func reference(width: Int, height: Int, columns: Int, rows: Int, source: [UInt32],
               opacity: UInt32, tint: UInt32, left: UInt32, top: UInt32, refract: Bool) -> [UInt32] {
    func samples(_ shift: UInt32) -> [UInt32] {
        let tintChannel = (tint >> shift) & 255
        return (0..<(columns - 2) * (rows - 2)).map { index in
            let y = index / (columns - 2), x = index % (columns - 2)
            var sum: UInt32 = 0
            for row in y..<(y + 3) {
                for col in x..<(x + 3) {
                    sum += (source[row * columns + col] >> shift) & 255
                }
            }
            return mix(sum / 9, tintChannel, opacity)
        }
    }

    let channels = [samples(16), samples(8), samples(0)]
    return (0..<width * height).map { index in
        let x = index % width, y = index / width
        let sampleX = glassCoordinate(x, width, refract)
        let sampleY = glassCoordinate(y, height, refract)
        let row = columns - 2
        let i = (sampleY / 8) * row + sampleX / 8
        let weightX = UInt32(sampleX % 8 * 32)
        let weightY = UInt32(sampleY % 8 * 32)
        var output: UInt32 = 0
        for channel in channels {
            let upper = mix(channel[i], channel[i + 1], weightX)
            let lower = mix(channel[i + row], channel[i + row + 1], weightX)
            var value = mix(upper, lower, weightY)
            if refract {
                let seed = (UInt32(x) &+ left) &* 0x85ebca6b ^ (UInt32(y) &+ top) &* 0xc2b2ae35
                let grain = (seed ^ (seed >> 16)) & 3
                if grain != 1 { value = mix(value, grain == 0 ? 0 : 255, 3) }
            }
            output = (output << 8) | value
        }
        return output
    }
}

func check(device: MTLDevice, queue: MTLCommandQueue, pipeline: MTLComputePipelineState,
           width: Int, height: Int, refract: Bool, opacity: UInt32) throws {
    let cols = (width + 7) / 8 + 3, rows = (height + 7) / 8 + 3
    let count = rows * cols, pixels = width * height
    let tint: UInt32 = 0x445912, left: UInt32 = 91, top: UInt32 = 205
    let source = (0..<count).map { (UInt32($0) &* 0x5776ac9d) ^ 0x59309b }
    let guardValue: UInt32 = 0xa123def0
    guard let memory = device.makeBuffer(length: (count + pixels + 8) * 4, options: .storageModeShared),
          let command = queue.makeCommandBuffer(),
          let encoder = command.makeComputeCommandEncoder() else { throw GlassTestError(message: "Metal 緩衝區或命令無法建立") }
    let words = memory.contents().bindMemory(to: UInt32.self, capacity: count + pixels + 8)
    for (i, value) in source.enumerated() { words[i] = value }
    for i in count..<(count + pixels + 8) { words[i] = guardValue }
    // FrameSpec 為 24 個 UInt32，tile 與 raster 緊接後面。
    var args = [UInt32](repeating: 0, count: 39)
    let w = UInt32(width), h = UInt32(height)
    args.replaceSubrange(0..<4, with: [UInt32(cols), UInt32(rows), w, h])
    args[11] = 128
    args.replaceSubrange(14..<16, with: [w, h])
    args.replaceSubrange(16..<18, with: [left, top])
    args.replaceSubrange(19..<22, with: [refract ? 1 : 0, opacity, tint])
    args[36] = UInt32(count)
    encoder.setComputePipelineState(pipeline)
    encoder.setBuffer(memory, offset: 0, index: 0)
    args.withUnsafeBytes { encoder.setBytes($0.baseAddress!, length: $0.count, index: 1) }
    encoder.dispatchThreadgroups(MTLSize(width: (width + 7) / 8, height: (height + 7) / 8, depth: 1),
                                 threadsPerThreadgroup: MTLSize(width: 8, height: 8, depth: 1))
    encoder.endEncoding()
    command.commit()
    command.waitUntilCompleted()
    guard command.status == .completed else { throw command.error ?? GlassTestError(message: "GPU 命令失敗") }
    let expected = reference(width: width, height: height, columns: cols, rows: rows, source: source,
                             opacity: opacity, tint: tint, left: left, top: top, refract: refract)
    for (i, value) in expected.enumerated() where words[count + i] != value {
        throw GlassTestError(message: "\(width)×\(height) 折射 \(refract) 的像素 \(i) 不符")
    }
    guard (0..<count).allSatisfy({ words[$0] == source[$0] }),
          (count + pixels..<(count + pixels + 8)).allSatisfy({ words[$0] == guardValue })
    else { throw GlassTestError(message: "GPU 改寫了輸入或輸出邊界外的資料") }
}

guard CommandLine.arguments.count == 2, let device = MTLCreateSystemDefaultDevice(),
      let queue = device.makeCommandQueue() else { throw GlassTestError(message: "請提供包含磨砂 shader 的 metallib") }
let library = try device.makeLibrary(URL: URL(fileURLWithPath: CommandLine.arguments[1]))
guard let glass = library.makeFunction(name: "compose_agenticos_glass") else {
    throw GlassTestError(message: "找不到 Metal 磨砂合成 shader")
}
let pipeline = try device.makeComputePipelineState(function: glass)
let extents = [(1, 1), (1, 18), (2, 3), (7, 7), (8, 8), (9, 11), (31, 16), (259, 71), (1287, 693)]
for (width, height) in extents {
    for refract in [false, true] {
        for opacity: UInt32 in [0, 137, 255] {
            try check(device: device, queue: queue, pipeline: pipeline,
                      width: width, height: height, refract: refract, opacity: opacity)
        }
    }
}
print("\(extents.count * 6) 組 Metal 與整數參考結果逐像素一致。")
