// 以有方向的色彩漸層驗證視埠四角、縮放與所有輸出像素。
import Foundation
import Metal

guard let device = MTLCreateSystemDefaultDevice(), let queue = device.makeCommandQueue() else {
    fatalError("無法存取 Metal 裝置")
}
let shader = try String(contentsOfFile: "apple-app/Native/iPadDesktop.metal", encoding: .utf8)
let library = try device.makeLibrary(source: shader, options: nil)
let descriptor = MTLRenderPipelineDescriptor()
descriptor.vertexFunction = library.makeFunction(name: "desktop_vertex")
descriptor.fragmentFunction = library.makeFunction(name: "desktop_fragment")
descriptor.colorAttachments[0].pixelFormat = .bgra8Unorm
let pipeline = try device.makeRenderPipelineState(descriptor: descriptor)
func texture(_ w: Int, _ h: Int, _ usage: MTLTextureUsage) -> MTLTexture {
    let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm, width: w, height: h, mipmapped: false)
    d.usage = usage
    d.storageMode = .shared
    return device.makeTexture(descriptor: d)!
}
let source = texture(64, 48, .shaderRead)
var colors = [UInt32]()
for y in 0..<48 {
    for x in 0..<64 { colors.append(UInt32(4*x + 256*5*y + 0x330000)) }
}
source.replace(region: MTLRegionMake2D(0, 0, 64, 48), mipmapLevel: 0, withBytes: colors, bytesPerRow: 256)
let compute = try device.makeComputePipelineState(function: library.makeFunction(name: "desktop_present")!)
func checkCompute(_ w: Int, _ h: Int, _ sampler: MTLSamplerState, _ filtered: Bool, _ nearest: Bool, _ reference: [UInt8]) {
    let target = texture(w, h, .shaderWrite)
    let command = queue.makeCommandBuffer()!
    let encoder = command.makeComputeCommandEncoder()!
    var mode: UInt32 = filtered ? 1 : 0
    encoder.setComputePipelineState(compute)
    encoder.setTexture(source, index: 0)
    encoder.setTexture(target, index: 1)
    encoder.setSamplerState(sampler, index: 0)
    encoder.setBytes(&mode, length: MemoryLayout<UInt32>.size, index: 0)
    encoder.dispatchThreadgroups(MTLSize(width: (w+15)/16, height: (h+7)/8, depth: 1),
                                 threadsPerThreadgroup: MTLSize(width: 16, height: 8, depth: 1))
    encoder.endEncoding()
    command.commit()
    command.waitUntilCompleted()
    precondition(command.status == .completed)
    var output = [UInt8](repeating: 0, count: w*h*4)
    target.getBytes(&output, bytesPerRow: w*4, from: MTLRegionMake2D(0,0,w,h), mipmapLevel: 0)
    for i in 0..<(w*h) {
        precondition(output[4*i+3] == 255)
        if nearest {
            // 最近取樣在邊界上可能選到相鄰的另一個有效像素。
            let u = (Double(i%w)+0.5)*64/Double(w)-0.5
            let v = (Double(i/w)+0.5)*48/Double(h)-0.5
            precondition(output[i*4] % 4 == 0 && output[i*4+1] % 5 == 0 && output[i*4+2] == 51)
            precondition(abs(Double(output[4*i]/4)-u) <= 0.5001)
            precondition(abs(Double(output[4*i+1]/5)-v) <= 0.5001)
        } else {
            for c in 0..<3 { precondition(abs(Int(output[4*i+c])-Int(reference[4*i+c])) <= 1) }
        }
    }
}

for filter in [MTLSamplerMinMagFilter.nearest, .linear] {
    let config = MTLSamplerDescriptor()
    config.minFilter = filter
    config.magFilter = filter
    let sampler = device.makeSamplerState(descriptor: config)!
    for (w,h) in [(64,48),(131,97),(33,21),(1,1)] {
        let target = texture(w,h,.renderTarget)
        let pass = MTLRenderPassDescriptor()
        pass.colorAttachments[0].texture = target
        pass.colorAttachments[0].loadAction = .clear
        pass.colorAttachments[0].storeAction = .store
        let command = queue.makeCommandBuffer()!
        let encoder = command.makeRenderCommandEncoder(descriptor: pass)!
        encoder.setRenderPipelineState(pipeline)
        encoder.setFragmentTexture(source, index: 0)
        encoder.setFragmentSamplerState(sampler, index: 0)
        encoder.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
        encoder.endEncoding()
        command.commit()
        command.waitUntilCompleted()
        precondition(command.status == .completed)
        var pixels = [UInt8](repeating: 0, count: w*h*4)
        target.getBytes(&pixels, bytesPerRow: w*4, from: MTLRegionMake2D(0,0,w,h), mipmapLevel: 0)
        checkCompute(w, h, sampler, false, filter == .nearest, pixels)
        for y in 0..<h {
            for x in 0..<w {
                let i = (y*w+x)*4
                let u = min(63,max(0,(Double(x)+0.5)*64/Double(w)-0.5))
                let v = min(47,max(0,(Double(y)+0.5)*48/Double(h)-0.5))
                if filter == .nearest {
                    // 取樣點剛好落在兩像素中間時，允許任一側，顏色必須來自原始像素。
                    precondition(pixels[i] % 4 == 0 && pixels[i+1] % 5 == 0)
                    precondition(abs(Double(pixels[i]/4)-u) <= 0.5001)
                    precondition(abs(Double(pixels[i+1]/5)-v) <= 0.5001)
                } else {
                    precondition(abs(Double(pixels[i])-4*u) <= 1 && abs(Double(pixels[i+1])-5*v) <= 1)
                }
                precondition(pixels[i+2] == 51 && pixels[i+3] == 255)
            }
        }
    }
}
print("Metal 桌面運算與繪圖管線的最近取樣及平滑縮放逐像素比對通過")

// 縮到四分之一時，每個輸出像素涵蓋 16 個來源像素。依次平移單像素線，
// 核對四種相位的亮度相同，並檢查不透明度、方向及邊界。
descriptor.fragmentFunction = library.makeFunction(name: "desktop_downsample")
let downsample = try device.makeRenderPipelineState(descriptor: descriptor)
let linear = MTLSamplerDescriptor()
linear.minFilter = .linear
linear.magFilter = .linear
let smooth = device.makeSamplerState(descriptor: linear)!
let small = texture(16,12,.renderTarget)
for phase in 0..<4 {
    for y in 0..<48 {
        for x in 0..<64 {
            let blue = x % 4 == phase ? 255 : 0
            let green = y % 4 == phase ? 255 : 0
            let red = (y / 4) * 16 + x / 4
            colors[y*64+x] = UInt32(blue | green << 8 | red << 16)
        }
    }
    source.replace(region: MTLRegionMake2D(0,0,64,48), mipmapLevel: 0, withBytes: colors, bytesPerRow: 256)
    let pass = MTLRenderPassDescriptor()
    pass.colorAttachments[0].texture = small
    pass.colorAttachments[0].loadAction = .dontCare
    pass.colorAttachments[0].storeAction = .store
    let command = queue.makeCommandBuffer()!
    let encoder = command.makeRenderCommandEncoder(descriptor: pass)!
    encoder.setRenderPipelineState(downsample)
    encoder.setFragmentTexture(source, index: 0)
    encoder.setFragmentSamplerState(smooth, index: 0)
    encoder.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
    encoder.endEncoding()
    command.commit()
    command.waitUntilCompleted()
    precondition(command.status == .completed)
    var output = [UInt8](repeating: 0, count: 16*12*4)
    small.getBytes(&output, bytesPerRow: 64, from: MTLRegionMake2D(0,0,16,12), mipmapLevel: 0)
    checkCompute(16, 12, smooth, true, false, output)
    for i in 0..<192 {
        precondition(abs(Int(output[i*4])-64) <= 1 && abs(Int(output[i*4+1])-64) <= 1)
        precondition(Int(output[i*4+2]) == i && output[i*4+3] == 255)
    }
}
print("縮小抗鋸齒四相位細線、色彩與邊界逐像素比對通過")
