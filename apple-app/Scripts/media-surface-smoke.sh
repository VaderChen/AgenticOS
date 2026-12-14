#!/bin/sh
# 核對實際濾波器的脈衝、跨區塊歷史、重設與授權掛載邊界。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-media.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
{
    echo 'import AVKit
import WebKit
import Accelerate
import MediaToolbox
import UniformTypeIdentifiers'
    sed -n '/^private final class SpectrumSamples {/,/^}$/p' Sources/DesktopWorkspace.swift
    sed -n '/^private final class HeadphoneMix {/,/^}$/p' Sources/DesktopWorkspace.swift
    echo 'struct Paths {'
    sed -n '/^    static func resolve(/,/^    }$/p' Sources/DesktopWorkspace.swift
    echo '}'
    cat <<'SWIFT'
let root = URL(fileURLWithPath: CommandLine.arguments[1],isDirectory:true)
let path = root.appendingPathComponent("音樂 A.flac")
try Data([1]).write(to:path)
let mounts = [("/media/測試",root)]
precondition(Paths.resolve("/media/測試/音樂 A.flac", root:root, mounts:mounts) == path.resolvingSymlinksInPath())
try FileManager.default.createSymbolicLink(at:root.appendingPathComponent("out"),withDestinationURL:root.deletingLastPathComponent())
for file in ["/media/測試/../音樂 A.flac","/media/測試/out/test.flac","/media/測試2/音樂 A.flac","/etc/passwd"] {
    precondition(Paths.resolve(file,root:root,mounts:mounts) == nil)
}
let data = try Data(contentsOf:URL(fileURLWithPath:"../assets/audio/kemar-7.1-v2.bin"))
for profile in 0..<10 {
    for source in 0...1 {
        for interleaved in [false,true] {
            let f = AVAudioFormat(commonFormat:.pcmFormatFloat32,sampleRate:48000,channels:2,interleaved:interleaved)!
            let pcm = AVAudioPCMBuffer(pcmFormat:f,frameCapacity:128)!
            pcm.frameLength = 128
            let dsp = HeadphoneMix(profile:profile,data:data)!
            dsp.prepare(f.streamDescription.pointee,frames:128)
            let buffers = UnsafeMutableAudioBufferListPointer(pcm.mutableAudioBufferList)
            func channel(_ i:Int) -> UnsafeMutablePointer<Float> {
                buffers[interleaved ? 0 : i].mData!.assumingMemoryBound(to:Float.self) + (interleaved ? i : 0)
            }
            for block in 0...5 {
                for buffer in buffers { memset(buffer.mData!,0,Int(buffer.mDataByteSize)) }
                if block == 0 { channel(source).pointee = 0.25 }
                dsp.process(pcm.mutableAudioBufferList,frames:128,reset:block == 5)
                for ear in 0...1 {
                    for i in 0..<128 {
                        let n = block*128+i
                        let offset = 20+((profile*14+source*2+ear)*576+n)*4
                        let ref:Float = n < 576 ? data.withUnsafeBytes { $0.loadUnaligned(fromByteOffset:offset,as:Float.self) } : 0
                        precondition(abs(channel(ear)[i*pcm.stride]-ref*0.375) < 0.00001)
                    }
                }
            }
        }
    }
}
print("掛載路徑、KEMAR 雙耳脈衝與連續區塊測試通過")
SWIFT
} >"$work/main.swift"
xcrun swiftc "$work/main.swift" -o "$work/test"
"$work/test" "$work"
