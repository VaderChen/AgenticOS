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
           width: Int, height: Int, refract: Bool, opacity: UInt32, video: Bool = false) throws {
    let cols = (width + 7) / 8 + 3, rows = (height + 7) / 8 + 3
    let count = rows * cols, pixels = width * height
    let tint: UInt32 = 0x445912, left: UInt32 = 91, top: UInt32 = 205
    let source = (0..<count).map { (UInt32($0) &* 0x5776ac9d) ^ 0x59309b }
    let guardValue: UInt32 = 0xa123def0
    guard let memory = device.makeBuffer(length: (count + pixels + 8) * 4, options: .storageModeShared),
          let command = queue.makeCommandBuffer(),
          let encoder = command.makeComputeCommandEncoder() else { throw GlassTestError(message: "Metal 緩衝區或命令無法建立") }
    let words = memory.contents().bindMemory(to: UInt32.self, capacity: count + pixels + 8)
    // 影片與先前特效各提供一個有效索引，輸出則接在輸入格點之後。
    var encoded = source
    if video {
        for i in 2..<count {
            if i % 3 == 1 { encoded[i] = 0xfe000001 }
            if i % 3 == 2 { encoded[i] = 0xfc000000 }
        }
    }
    for (i, value) in encoded.enumerated() { words[i] = value }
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
    if video {
        args.replaceSubrange(28..<32, with: [2, 1, 0, UInt32(count)])
        encoder.setBuffer(memory, offset: 0, index: 2)
        encoder.setBuffer(memory, offset: 0, index: 3)
    }
    encoder.setComputePipelineState(pipeline)
    encoder.setBuffer(memory, offset: 0, index: 0)
    args.withUnsafeBytes { encoder.setBytes($0.baseAddress!, length: $0.count, index: 1) }
    let iterations = CommandLine.arguments.last == "--bench" && width >= 900 ? 100 : 1
    for _ in 0..<iterations {
        encoder.dispatchThreadgroups(MTLSize(width: (width + 7) / 8, height: (height + 7) / 8, depth: 1),
                                     threadsPerThreadgroup: MTLSize(width: 8, height: 8, depth: 1))
    }
    encoder.endEncoding()
    command.commit()
    command.waitUntilCompleted()
    guard command.status == .completed else { throw command.error ?? GlassTestError(message: "GPU 命令失敗") }
    if iterations > 1 {
        let us = (command.gpuEndTime - command.gpuStartTime) * 1e6 / Double(iterations)
        print("\(width)x\(height) 折射=\(refract) \(us) 微秒")
    }
    let resolved = video ? encoded.map { $0 == 0xfe000001 ? source[1] : $0 == 0xfc000000 ? source[0] : $0 } : source
    let expected = reference(width: width, height: height, columns: cols, rows: rows, source: resolved,
                             opacity: opacity, tint: tint, left: left, top: top, refract: refract)
    for (i, value) in expected.enumerated() where words[count + i] != value {
        throw GlassTestError(message: "\(width)×\(height) 折射 \(refract) 的像素 \(i) 不符")
    }
    guard (0..<count).allSatisfy({ words[$0] == encoded[$0] }),
          (count + pixels..<(count + pixels + 8)).allSatisfy({ words[$0] == guardValue })
    else { throw GlassTestError(message: "GPU 改寫了輸入或輸出邊界外的資料") }
}

guard CommandLine.arguments.count == 2 || (CommandLine.arguments.count == 3 && CommandLine.arguments.last == "--bench"), let device = MTLCreateSystemDefaultDevice(),
      let queue = device.makeCommandQueue() else { throw GlassTestError(message: "請提供包含磨砂 shader 的 metallib") }
let library = try device.makeLibrary(URL: URL(fileURLWithPath: CommandLine.arguments[1]))
guard let glass = library.makeFunction(name: "compose_agenticos_glass") else {
    throw GlassTestError(message: "找不到 Metal 磨砂合成 shader")
}
let pipeline = try device.makeComputePipelineState(function: glass)
let extents = [(1, 1), (1, 18), (2, 3), (7, 7), (8, 8), (9, 11), (16, 17), (18, 19), (31, 16), (49, 51), (259, 71), (1287, 693)]
for (width, height) in extents {
    for refract in [false, true] {
        for opacity: UInt32 in [0, 137, 255] {
            try check(device: device, queue: queue, pipeline: pipeline,
                      width: width, height: height, refract: refract, opacity: opacity)
        }
    }
}
print("\(extents.count * 6) 組 Metal 與整數參考結果逐像素一致。")
guard let videoGlass = library.makeFunction(name: "compose_agenticos_video_glass") else {
    throw GlassTestError(message: "找不到 Metal 影片磨砂合成 shader")
}
let videoPipeline = try device.makeComputePipelineState(function: videoGlass)
for (width, height) in extents where width < 900 {
    for refract in [false, true] {
        try check(device: device, queue: queue, pipeline: videoPipeline,
                  width: width, height: height, refract: refract, opacity: 142, video: true)
    }
}
print("影片及先前特效的格點引用與整數參考結果逐像素一致。")


// 同一個著色器分別寫入傳統讀回區及 Metal 私有桌布，逐像素檢查位移與相位。
guard let theme = library.makeFunction(name: "compose_agenticos") else {
    throw GlassTestError(message: "找不到 Metal 桌布著色器")
}
let themePipeline = try device.makeComputePipelineState(function: theme)
func checkTheme(_ width: Int, _ height: Int, _ style: UInt32) throws {
    let bytes = width * height * 4
    guard let old = device.makeBuffer(length: bytes + 4, options: .storageModeShared),
          let texture = device.makeBuffer(length: bytes, options: .storageModePrivate),
          let result = device.makeBuffer(length: bytes, options: .storageModeShared),
          let command = queue.makeCommandBuffer() else { throw GlassTestError(message: "桌布配置失敗") }
    var args = [UInt32](repeating: 0, count: 40)
    args[0] = 1
    args[1] = 1
    args[2] = UInt32(width)
    args[3] = UInt32(height)
    args[11] = 1 << 6
    args[14] = UInt32(width)
    args[15] = UInt32(height)
    args[19] = 23999
    args[20] = style
    args[21] = 0x224466
    args[22] = 0xff9988
    args[23] = 0xeeddcc
    for (buffer, offset) in [(old, UInt32(1)), (texture, UInt32(0))] {
        args[36] = offset
        guard let encoder = command.makeComputeCommandEncoder() else { throw GlassTestError(message: "無法建立計算編碼器") }
        encoder.setComputePipelineState(themePipeline)
        for index in [0, 2, 3, 4] { encoder.setBuffer(buffer, offset: 0, index: index) }
        args.withUnsafeBytes { encoder.setBytes($0.baseAddress!, length: $0.count, index: 1) }
        encoder.dispatchThreads(MTLSize(width: width, height: height, depth: 1),
                                threadsPerThreadgroup: MTLSize(width: 8, height: 8, depth: 1))
        encoder.endEncoding()
    }
    guard let copy = command.makeBlitCommandEncoder() else { throw GlassTestError(message: "無法讀回桌布") }
    copy.copy(from: texture, sourceOffset: 0, to: result, destinationOffset: 0, size: bytes)
    copy.endEncoding()
    command.commit()
    command.waitUntilCompleted()
    let pixels = UnsafeBufferPointer(start: result.contents().assumingMemoryBound(to: UInt32.self), count: bytes / 4)
    guard command.status == .completed, memcmp(old.contents() + 4, result.contents(), bytes) == 0,
          pixels.contains(where: { $0 != pixels[0] })
    else { throw GlassTestError(message: "主題 \(style) 的 \(width)×\(height) 桌布像素不符或未繪製") }
}
do {
    for style: UInt32 in 0..<4 {
        try checkTheme(777, 540, style)
        try checkTheme(540, 777, style)
    }
} catch {
    print(error)
    exit(1)
}
print("四種主題的橫向與直向共享桌布均與讀回版本逐像素一致。")

// 比較一般合成與共用取樣的面板路徑，包含局部重繪以外不應變動的像素。
func checkPanelScale() throws {
    guard let base = library.makeFunction(name: "compose_agenticos"),
          let tiled = library.makeFunction(name: "compose_agenticos_panel") else {
        throw GlassTestError(message: "缺少面板合成著色器")
    }
    let pipelines = try [base, tiled].map { try device.makeComputePipelineState(function: $0) }
    let sentinel: UInt32 = 0xabcdef01
    for (sw,sh,dw,dh,x,y,w,h) in [(1726,1200,2360,1640,0,0,2360,1640),
                                 (180,90,200,100,7,5,193,95), (89,123,131,171,17,1,77,103),
                                 (2,2,17,23,16,22,1,1)] {
        let size = dw * dh
        var args = [UInt32](repeating: 0, count: 40)
        // GraphicsConstants 的 40 個 UInt32 依序為 Frame(24)、tile(4)、
        // grid(4)、core(4) 和輸出設定(4)。grid.y 的最高位指定影片與桌布圖層。
        let fields = [sw,sh,dw,dh,0,0x108,0x88,8,0,min(28,sh-1),256,0,x,y,w,h]
        for (i,v) in fields.enumerated() { args[i] = UInt32(v) }
        // 局部更新時，傳輸區可能只含來源的一部分。
        let tileX = x == 0 ? 0 : min(sw-1, x/2)
        let tileY = y == 0 ? 0 : min(sh-1, y/2)
        args[24] = UInt32(tileX)
        args[25] = UInt32(tileY)
        args[26] = UInt32(sw-tileX)
        args[27] = UInt32(sh-tileY)
        args[28] = 256
        args[29] = 0x80000000
        args[36] = UInt32(sw*sh)
        args[39] = UInt32(dw)
        func buffer(_ count: Int) throws -> MTLBuffer {
            guard let b = device.makeBuffer(length: count*4, options: .storageModeShared) else {
                throw GlassTestError(message: "面板緩衝區配置失敗")
            }
            return b
        }
        let src = try buffer(sw*sh), video = try buffer(256), effects = try buffer(256)
        let outputs = try [buffer(size),buffer(size)]
        for i in 0..<256 {
            video.contents().assumingMemoryBound(to: UInt32.self)[i] = UInt32(i * 65537)
            effects.contents().assumingMemoryBound(to: UInt32.self)[i] = UInt32(i * 256)
        }
        for i in 0..<(sw*sh) {
            let index = UInt32(i % 256)
            let tag: UInt32 = i % 3 == 0 ? 0xfe000000 : 0xfc000000
            src.contents().assumingMemoryBound(to: UInt32.self)[i] =
                i % 3 == 2 ? UInt32(truncatingIfNeeded: i * 7919) & 0xffffff : tag | index
        }
        for filter: UInt32 in [0, 0x4b0300] {
            args[11] = filter
            guard let command = queue.makeCommandBuffer() else { throw GlassTestError(message: "面板命令配置失敗") }
            for i in 0...1 {
                outputs[i].contents().assumingMemoryBound(to: UInt32.self).initialize(repeating: sentinel, count: size)
                guard let enc = command.makeComputeCommandEncoder() else { throw GlassTestError(message: "面板編碼失敗") }
                enc.setComputePipelineState(pipelines[i])
                enc.setBuffer(src, offset: 0, index: 0)
                args.withUnsafeBytes { enc.setBytes($0.baseAddress!, length: $0.count, index: 1) }
                enc.setBuffer(outputs[i], offset: 0, index: 2)
                enc.setBuffer(video, offset: 0, index: 3)
                enc.setBuffer(effects, offset: 0, index: 4)
                let step = i == 0 ? 8 : 16
                enc.dispatchThreadgroups(MTLSize(width: (w+step-1)/step, height: (h+step-1)/step, depth: 1),
                                         threadsPerThreadgroup: MTLSize(width: step, height: step, depth: 1))
                enc.endEncoding()
            }
            command.commit()
            command.waitUntilCompleted()
            let a = outputs[0].contents().assumingMemoryBound(to: UInt32.self)
            let b = outputs[1].contents().assumingMemoryBound(to: UInt32.self)
            guard command.status == .completed else { throw GlassTestError(message: "面板合成失敗") }
            var rounded = 0
            for i in 0..<size {
                let inside = (x..<x+w).contains(i % dw) && (y..<y+h).contains(i / dw)
                guard inside ? (a[i] | b[i]) >> 24 == 0 : a[i] == sentinel && b[i] == sentinel else {
                    throw GlassTestError(message: "面板 \(dw)×\(dh) 寫入邊界錯誤，位置 \(i)")
                }
                if a[i] == b[i] { continue }
                // 兩個核心的浮點插值可因乘加捨入次序而落在相鄰色階。
                for shift in [0,8,16] {
                    let difference = Int((a[i] >> shift) & 255) - Int((b[i] >> shift) & 255)
                    if abs(difference) > 1 {
                        throw GlassTestError(message: "面板 \(dw)×\(dh) 像素 \(i) 差 \(difference) 色階")
                    }
                }
                rounded += 1
            }
            print("面板", dw, dh, "濾鏡", filter, "相差一個色階的像素", rounded, "/", w*h)
        }
    }
}
do {
    try checkPanelScale()
    print("八組面板合成每色差距不超過一階，重繪邊界正確。")
} catch {
    print(error)
    exit(1)
}

// 以未省略背景取樣的整數公式驗證狀態列，涵蓋所有透明度和左右邊界。
func checkStatusPixels() throws {
    let w = 83, h = 61, bar = 28
    var pixels = [UInt32](repeating: 0, count: w*h)
    for i in pixels.indices {
        let alpha = i < w*bar/2 ? 255 : i % 256
        pixels[i] = UInt32(i * 31791) & 0xffffff
        if i < w*bar { pixels[i] |= UInt32(alpha) << 24 }
    }
    let bytes = pixels.count * MemoryLayout<UInt32>.stride
    guard let source = device.makeBuffer(bytes: pixels, length: bytes, options: .storageModeShared),
          let output = device.makeBuffer(length: bytes, options: .storageModeShared),
          let command = queue.makeCommandBuffer(), let enc = command.makeComputeCommandEncoder()
    else { throw GlassTestError(message: "無法配置狀態列合成測試") }
    var args = [UInt32](repeating: 0, count: 40)
    let fields = [w,h,w,h,0,0x108,0x88,8,0,bar,0,0,0,0,w,h]
    for (i,v) in fields.enumerated() { args[i] = UInt32(v) }
    args[36] = UInt32(w*h)
    args[39] = UInt32(w)
    enc.setComputePipelineState(themePipeline)
    enc.setBuffer(source, offset: 0, index: 0)
    args.withUnsafeBytes { enc.setBytes($0.baseAddress!, length: $0.count, index: 1) }
    enc.setBuffer(output, offset: 0, index: 2)
    for index in 3...4 { enc.setBuffer(source, offset: 0, index: index) }
    enc.dispatchThreadgroups(MTLSize(width: (w+7)/8, height: (h+7)/8, depth: 1),
                             threadsPerThreadgroup: MTLSize(width: 8, height: 8, depth: 1))
    enc.endEncoding()
    command.commit()
    command.waitUntilCompleted()
    guard command.status == .completed else { throw GlassTestError(message: "狀態列合成失敗") }
    let result = output.contents().assumingMemoryBound(to: UInt32.self)
    for i in pixels.indices {
        let x = i % w, y = i / w
        var expected = pixels[i]
        if y < bar {
            let row = (bar + y/4)*w
            let left = pixels[row + max(0,x-5)], right = pixels[row + min(w-1,x+5)]
            let inverse = 255 - (pixels[i] >> 24)
            expected = 0
            for shift in [0,8,16] {
                let background = ((left >> shift & 255) + (right >> shift & 255)) / 2
                let value = (pixels[i] >> shift & 255) + (background * inverse + 127) / 255
                expected |= min(255,value) << shift
            }
        }
        guard result[i] == expected else { throw GlassTestError(message: "狀態列像素不符，位置 \(x),\(y)") }
    }
}
try checkStatusPixels()
print("狀態列與桌面逐像素完全相符。")
