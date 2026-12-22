// 在實體 GPU 驗證輪替快照。傳入基準 Metal 檔時，預設沿用舊版每段八批，可指定 --baseline-four。
import Foundation
import Metal

guard let device = MTLCreateSystemDefaultDevice(), let queue = device.makeCommandQueue() else {
    fatalError("無法存取 Metal 裝置")
}
func pipeline(_ path: String) throws -> MTLComputePipelineState {
    let source = try String(contentsOfFile: path, encoding: .utf8)
    let library = try device.makeLibrary(source: source, options: nil)
    return try device.makeComputePipelineState(function: library.makeFunction(name: "desktop_snapshot")!)
}
let args = CommandLine.arguments
guard args.count <= 2 || (args.count == 3 && args[2] == "--baseline-four") else {
    fatalError("用法：desktop-snapshot-smoke [基準檔 [--baseline-four]]")
}
let baselineBatches = args.count == 3 ? 4 : 8
let current = try pipeline("apple-app/Native/iPadDesktop.metal")
let lanes = current.threadExecutionWidth
let rows = min(4, current.maxTotalThreadsPerThreadgroup / lanes)

enum Pattern: CaseIterable {
    case idle, point, cursor, window, drag, second, mixed, full, collision, foldedCollision
    case cancellation, color, split, band, leading, stripes, trailing, moving
}

func check(_ program: MTLComputePipelineState, width: Int, height: Int, verify: Bool, pattern: Pattern = .point, rotate: Bool = true) -> Double {
    precondition(program.threadExecutionWidth == lanes)
    let sourceStride = width + (verify ? 7 : 0), stride = width + (verify ? 13 : 0)
    let spanPixels = lanes * (program === current ? 4 : baselineBatches)
    let groups = (width + spanPixels - 1) / spanPixels
    // 固定測試圖案的間距，兩版使用完全相同的輸入。
    let patternGroups = (width + lanes * 8 - 1) / (lanes * 8)
    let blocks = groups * height
    func buffer(_ length: Int) -> MTLBuffer {
        let b = device.makeBuffer(length: length, options: .storageModeShared)!
        memset(b.contents(), 0x55, length)
        return b
    }
    let source = buffer(sourceStride * height * 4)
    let pixels = source.contents().assumingMemoryBound(to: UInt32.self)
    let slots = (0..<3).map { _ in buffer(stride * height * 4) }
    // 正式配置只有最尾端補齊至四位元組，奇數個區段的第一筆取樣緊鄰遮罩。
    let sampleOffset = blocks
    let flags = buffer(program === current ? (2 * blocks + 3) & ~3 : blocks * 4)
    let bits = flags.contents().assumingMemoryBound(to: UInt8.self)
    var expectedMasks = [Int](repeating: 0, count: verify ? blocks : 0)
    // 按遮罩計算必須整段回填的有效像素，不含逐像素差異寫入。
    var oldMask = [Int](repeating: 0, count: verify ? blocks : 0)
    var previousBytes = 0, restoreBytes = 0
    var latest = 0
    var times = [Double]()
    var expected = [UInt32](repeating: 0x55555555, count: stride * height)
    for frame in 0..<(verify ? 90 : 70) {
        let first = frame == 0 || (verify && frame % 23 == 0)
        let slot = !rotate || (verify && frame % 5 == 0) ? latest : (latest + 1) % 3
        let mode = first ? 2 : slot == latest ? 0 : 1
        // 除了固定位置，也讓窄條在同一段的八批像素間移動，跨過半段邊界。
        let offset: Int
        switch pattern {
        case .moving: offset = (frame * 13) % (lanes * 8)
        case .stripes: offset = lanes
        case .second: offset = lanes * 2
        case .trailing: offset = lanes * 4
        default: offset = 0
        }
        let bandWidth = pattern == .band ? lanes : 8
        let windowX = width / 4, windowY = height / 4
        let windowEnd = width - windowX
        switch pattern {
        case .split:
            // 在兩半交替變更，包含同時變更與完全不變。
            for y in 0..<height {
                for group in 0..<groups {
                    let x = group * spanPixels
                    let choice = (frame + group + y) % 4
                    if choice & 1 != 0 && x + lanes - 1 < width {
                        pixels[y * sourceStride + x + lanes - 1] ^= 1
                    }
                    if choice & 2 != 0 && x + spanPixels / 2 < width {
                        pixels[y * sourceStride + x + spanPixels / 2] ^= 2
                    }
                }
            }
        case .mixed:
            // 一半取樣碰撞，另一半可由取樣證明改變。每幾張互換兩者。
            for y in 0..<height {
                for x in Swift.stride(from: 0, to: width, by: lanes * 2) {
                    let collide = (x / (lanes * 2) + frame / 7 + y) % 2 == 0
                    pixels[y * sourceStride + x] = collide ? (frame % 2 == 0 ? 3 : 256) : UInt32(frame)
                }
            }
        case .cancellation:
            // 起點與中點在 (2, 0) 和 (0, 1) 間交替，兩個像素都變動但混合值都是 2。
            for y in 0..<height {
                for x in Swift.stride(from: 0, to: width, by: lanes * 2) where x + lanes < width {
                    let start = y * sourceStride + x
                    pixels[start] = frame.isMultiple(of: 2) ? 2 : 0
                    pixels[start + lanes] = frame.isMultiple(of: 2) ? 0 : 1
                }
            }
        case .foldedCollision:
            // 兩點同為 0 或 17 時，八位元混合值為 0x00 或 0x33，折成四位後都為零。
            // 兩個半段交替出現碰撞及一般變化，並且插入重複畫格。
            let step = frame - frame / 5
            let span = lanes * 2
            for y in 0..<height {
                for x in Swift.stride(from: 0, to: width, by: span) {
                    let collision = (x / span + y + step / 8).isMultiple(of: 2)
                    let value: UInt32 = collision ? (step.isMultiple(of: 2) ? 0 : 17) : UInt32(step)
                    (pixels + y * sourceStride + x).update(repeating: value, count: min(span, width - x))
                }
            }
        case .collision:
            // 兩個值的單點取樣都是 3，仍必須偵測到每次變動。
            for y in 0..<height {
                for x in 0..<width { pixels[y * sourceStride + x] = frame % 2 == 0 ? 3 : 256 }
            }
        case .color:
            // 低位元組相同，但紅、綠通道同時改變。
            for y in 0..<height {
                for x in 0..<width { pixels[y * sourceStride + x] ^= 0x00ffff00 }
            }
        case .full:
            memset(source.contents(), Int32(frame), source.length)
        case .window:
            for y in windowY..<(height - windowY) {
                memset(pixels + y * sourceStride + windowX, Int32(frame), (windowEnd - windowX) * 4)
            }
        case .drag:
            // 固定內容的半寬視窗來回水平移動，還原原位置並重繪每條垂直色帶。
            let w = max(1, width / 2), travel = width - w
            let phase = frame * 17 % max(1, 2 * travel)
            let left = min(phase, 2 * travel - phase)
            for y in windowY..<(height - windowY) {
                let row = pixels + y * sourceStride
                memset(row, 0x55, width * 4)
                for x in Swift.stride(from: 0, to: w, by: 48) {
                    memset(row + left + x, Int32(x / 48 % 2 == 0 ? 2 : 247), min(48, w - x) * 4)
                }
            }
        case .band, .leading, .stripes, .trailing, .second, .moving:
            for y in 0..<height {
                for group in 0..<patternGroups {
                    let x = group * lanes * 8 + offset
                    if x < width {
                        memset(pixels + y * sourceStride + x, Int32(frame), min(bandWidth, width - x, lanes * 8 - offset) * 4)
                    }
                }
            }
        case .idle:
            break
        case .cursor:
            // 還原舊位置再移動，短列也要涵蓋游標跨段及折返。
            let w = min(width, 18), h = min(height, 24)
            let left = (frame * 6) % (width - w + 1)
            for y in (height - h) / 2 ..< (height - h) / 2 + h {
                let row = pixels + y * sourceStride
                memset(row, 0x55, width * 4)
                memset(row + left, 0xff, w * 4)
            }
        case .point:
            if frame % 7 != 3 {
                let x = frame % 4 == 0 ? width - 1 : (frame * 173) % width
                let y = frame % 4 == 0 ? height - 1 : (frame * 7) % height
                pixels[y * sourceStride + x] = UInt32(frame)
            }
        }
        // 以逐像素比較建立參考遮罩，避免從圖案推測實際差異。
        var dirtyByBlock = [Int](repeating: 0, count: verify ? blocks : 0)
        var changed = pattern != .point || frame % 7 != 3
        if verify {
            for y in 0..<height {
                for x in 0..<width where pixels[y * sourceStride + x] != expected[y * stride + x] {
                    let part = (x % spanPixels) / (spanPixels / 2)
                    dirtyByBlock[y * groups + x / spanPixels] |= 7 << (part * 4)
                }
            }
            changed = dirtyByBlock.contains { $0 != 0 }
            expected.withUnsafeMutableBufferPointer { dst in
                for y in 0..<height {
                    dst.baseAddress!.advanced(by: y * stride).update(from: pixels + y * sourceStride, count: width)
                }
            }
        }
        if verify && frame % 17 == 8 {
            // 模擬 CPU 改寫快照及同步記錄失效。
            memset(bits, 0, blocks)
            expectedMasks = [Int](repeating: 0, count: blocks)
            oldMask = expectedMasks
            if slot != latest {
                slots[slot].contents().assumingMemoryBound(to: UInt32.self)[0] = 0x12345678
            }
        }
        let command = queue.makeCommandBuffer()!
        let encoder = command.makeComputeCommandEncoder()!
        encoder.setComputePipelineState(program)
        for (i, b) in [source, slots[latest], slots[slot], flags].enumerated() {
            encoder.setBuffer(b, offset: 0, index: i)
        }
        let layout = [width, stride, groups, mode, height, sourceStride, 1 << slot].map { UInt32($0) }
        layout.withUnsafeBytes { encoder.setBytes($0.baseAddress!, length: $0.count, index: 4) }
        encoder.dispatchThreadgroups(MTLSize(width: groups, height: (height + rows - 1) / rows, depth: 1),
                                     threadsPerThreadgroup: MTLSize(width: lanes, height: rows, depth: 1))
        encoder.endEncoding()
        command.commit()
        command.waitUntilCompleted()
        precondition(command.status == .completed)
        if verify {
            expected.withUnsafeBytes {
                precondition(memcmp(slots[slot].contents(), $0.baseAddress!, $0.count) == 0, "畫格 \(frame) 像素不符")
            }
            precondition((0..<blocks).contains { bits[$0] & 8 != 0 } == (!first && changed))
            for block in 0..<blocks {
                let state = Int(bits[block])
                let mask = state & 0x77
                let y = block / groups
                if mode == 1 && (block % groups + 1) * spanPixels <= width {
                    precondition(state & 0x80 != 0, "完整區段輪替後應有有效的取樣")
                }
                if state & 0x80 != 0 {
                    let x = block % groups * spanPixels
                    precondition(!first && x + spanPixels <= width)
                    for half in 0..<2 {
                        let start = y * sourceStride + x + half * (spanPixels / 2)
                        let head = UInt8((pixels[start] &* 0x01030507) >> 24)
                        let middle = UInt8((pixels[start + lanes] &* 0x01030507) >> 24)
                        let mixed = head &+ (middle &* 2)
                        let actual = (bits[sampleOffset + block] >> (half * 4)) & 15
                        precondition(actual == (mixed >> 4) ^ (mixed & 15))
                    }
                }
                let dirty = dirtyByBlock[block]
                // 舊版回填一次涵蓋新版的一整段。
                if !first && slot != latest && oldMask[block] & (1 << slot) == 0 {
                    previousBytes += min(spanPixels, width - block % groups * spanPixels) * 4
                }
                for part in 0..<2 {
                    let x = (block % groups * 2 + part) * (spanPixels / 2)
                    let span = max(0, min(spanPixels / 2, width - x))
                    let shift = part * 4
                    guard span > 0 else { continue }
                    if !first && slot != latest {
                        if expectedMasks[block] & (1 << (shift + slot)) == 0 { restoreBytes += span * 4 }
                    }
                    let start = y * stride + x
                    for i in 0..<3 where mask & (1 << (shift + i)) != 0 {
                        let p = slots[i].contents().assumingMemoryBound(to: UInt32.self)
                        expected.withUnsafeBufferPointer {
                            precondition(memcmp(p + start, $0.baseAddress! + start, span * 4) == 0)
                        }
                    }
                }
                precondition(state & 8 == (!first && dirty != 0 ? 8 : 0))
                if first || dirty != 0 { oldMask[block] = 0 }
                if first || dirty != 0 || slot != latest { oldMask[block] |= 1 << slot }
                if first { expectedMasks[block] = 0 }
                if first || dirty != 0 || slot != latest {
                    expectedMasks[block] = (expectedMasks[block] & ~dirty) | (0x11 << slot)
                }
                precondition(mask == expectedMasks[block])
            }
        }
        if first || changed { latest = slot }
        if frame >= 10 { times.append((command.gpuEndTime - command.gpuStartTime) * 1e6) }
    }
    if verify && rotate && (pattern == .band || pattern == .leading || pattern == .stripes || pattern == .trailing || pattern == .second || pattern == .moving) && width == lanes * 8 {
        precondition(restoreBytes <= previousBytes)
        if pattern == .band { precondition(restoreBytes < previousBytes) }
        print(pattern, "窄條輪替回填量（依遮罩計算，位元組）", previousBytes, restoreBytes)
    }
    return times.sorted()[times.count / 2]
}

let sizes = [(1,1), (lanes*2-1,3), (lanes*2,5), (lanes*2+1,7), (lanes*4-1,3), (lanes*4,5), (lanes*4+1,7), (lanes*8-1,5), (lanes*8,8), (lanes*8+1,11), (1366,77)]
for (width,height) in sizes {
    for pattern in Pattern.allCases {
        for rotate in [true, false] {
            _ = check(current, width: width, height: height, verify: true, pattern: pattern, rotate: rotate)
        }
    }
}
print("\(device.name) 通過 \(sizes.count * Pattern.allCases.count * 90 * 2) 張原位與輪替快照、變更旗標、列尾填充及同步遮罩檢查")
if args.count >= 2 {
    let prior = try pipeline(args[1])
    for (pattern, rotate, title) in [(Pattern.point, true, "4K 輪替單點"), (.window, true, "4K 輪替視窗"),
                                     (.drag, true, "4K 視窗拖曳"), (.second, true, "4K 半段起點"),
                                     (.band, true, "4K 輪替整批前緣"), (.leading, true, "4K 輪替前緣"),
                                     (.stripes, true, "4K 輪替窄條"), (.trailing, true, "4K 下一段起點"),
                                     (.moving, true, "4K 輪替移動"), (.color, true, "4K 紅綠通道"),
                                     (.full, true, "4K 輪替全畫面"), (.idle, false, "4K 原位靜止"),
                                     (.point, false, "4K 原位單點"), (.cursor, false, "4K 原位游標"),
                                     (.window, false, "4K 原位視窗"), (.drag, false, "4K 原位拖曳"),
                                     (.full, false, "4K 原位全畫面"), (.foldedCollision, false, "4K 原位折疊碰撞")] {
        for index in 0..<3 {
            let pair = index % 2 == 0 ? [prior,current] : [current,prior]
            let times = pair.map { check($0,width:3840,height:2160,verify:false,pattern:pattern,rotate:rotate) }
            print(title, "舊版、新版 GPU 中位數（微秒）",times[index % 2],times[1-index % 2])
        }
    }
}
