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
    encoder.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
    encoder.endEncoding()
    command.commit()
    command.waitUntilCompleted()
    precondition(command.status == .completed)
    var pixels = [UInt8](repeating: 0, count: w*h*4)
    target.getBytes(&pixels, bytesPerRow: w*4, from: MTLRegionMake2D(0,0,w,h), mipmapLevel: 0)
    for y in 0..<h {
        for x in 0..<w {
            let i = (y*w+x)*4
            let u = min(63,max(0,(Double(x)+0.5)*64/Double(w)-0.5))
            let v = min(47,max(0,(Double(y)+0.5)*48/Double(h)-0.5))
            precondition(abs(Double(pixels[i])-4*u) <= 1 && abs(Double(pixels[i+1])-5*v) <= 1)
            precondition(pixels[i+2] == 51 && pixels[i+3] == 255)
        }
    }
}
print("Metal 桌面縮放逐像素比對通過")
