#!/bin/sh
# 使用正式內嵌播放器和音訊 tap，以原速播放五分鐘，靜音只套用在最後的輸出端。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-long.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
duration=${1:-300}
source_dir="$work"
if [ -n "${2:-}" ]; then
    source_dir=$(mktemp -d "$2/agenticos-ssd.XXXXXXXX")
    trap 'rm -rf "$work" "$source_dir"' EXIT
fi
sed -n '3,/^#endif$/p' Sources/DesktopWorkspace.swift | sed '/^#endif$/d; /\.process(list,frames:actual.pointee,reset:/a\
                OutputProbe.shared.consume(list, actual.pointee)
/Bundle.main.privateFrameworksURL?.appendingPathComponent("GuestAudio.framework\/Resources")/c\
        URL(fileURLWithPath:CommandLine.arguments[1])
' >"$work/test.swift"
if [ "${3:-}" = compressed ]; then
    sed -i '' 's/guard input.length > 0, input.length <= limit,/guard input.length > 0, input.length <= 0,/' "$work/test.swift"
fi
cat >>"$work/test.swift" <<'SWIFT'
private final class OutputProbe {
    static let shared = OutputProbe()
    private let lock=NSLock()
    private var frames=0, silent=0
    private var peak:Float=0
    func consume(_ list: UnsafeMutablePointer<AudioBufferList>, _ count:Int) {
        var maxValue:Float=0
        for b in UnsafeMutableAudioBufferListPointer(list) {
            guard let ptr=b.mData else { continue }
            let size=min(Int(b.mDataByteSize)/4,count*Int(b.mNumberChannels))
            if size>0 {
                var v:Float=0
                vDSP_maxmgv(ptr.assumingMemoryBound(to:Float.self),1,&v,vDSP_Length(size))
                maxValue=max(v,maxValue)
            }
            memset(ptr,0,Int(b.mDataByteSize))
        }
        lock.lock()
        frames+=count
        if maxValue<0.001 { silent+=count }
        peak=max(peak,maxValue)
        lock.unlock()
    }
    func report()->(Int,Int,Float) {
        lock.lock(); defer { lock.unlock() }
        return (frames,silent,peak)
    }
}
SWIFT
sed -n '/^import UniformTypeIdentifiers$/,/^        let root = URL(fileURLWithPath:CommandLine.arguments\[1\])/p' Scripts/embedded-media-smoke.sh | sed 's@volumes:DesktopVolumes(grants:\[\])@volumes:DesktopVolumes(grants:[("/media/外接 SSD",URL(fileURLWithPath:CommandLine.arguments[3]),false)])@' >> "$work/test.swift"
cat >>"$work/test.swift" <<'SWIFT'
        var probe = DesktopMediaSurface.PlaybackProgress()
        for i in 0...12 {
            let result = probe.sample(position:43,duration:216,active:true)
            precondition(result == (i == 3 || i == 9 ? .resume : i == 6 ? .resync : .none))
        }
        for _ in 0...12 {
            precondition(probe.sample(position:43,duration:216,active:false) == .none)
            precondition(probe.sample(position:216,duration:216,active:true) == .none)
        }
        let expected = Double(CommandLine.arguments[2])!
        var events:[String] = []
        var checked = false
        var reported = 0
        host.timelineReport = { line in
            let fields = line.split(separator:" ")
            precondition(fields.count == 7 && fields[0] == "timeline" && fields[1] == "42" && fields[2] == "0")
            if fields[3] == "2" {
                let position = Int(fields[4])!
                precondition(position >= reported && fields[6] == "1" && abs(Int(fields[5])! - Int(expected*1000)) < 1000)
                reported = position
            }
        }
        host.audioReport = { events.append($0) }
        let external = URL(fileURLWithPath:CommandLine.arguments[3])
        let mounted = external.standardizedFileURL.path != root.standardizedFileURL.path
        let name = "Stereo 立體聲 ~長時間測試~ A.mp3"
        print("來源",external.path,"掛載模式",mounted)
        receive("file 42 " + (mounted ? "/media/外接 SSD/" : "/") + name)
        receive("rect 50 80 600 360 800 600")
        var last = 0.0, clock = ProcessInfo.processInfo.systemUptime, progress = clock
        let start = clock
        var next = 0.0, samples = 0, missing = 0
        var before43: (Double, Int)?, crossed43 = false
        while events.isEmpty {
            try await Task.sleep(nanoseconds:250_000_000)
            clock = ProcessInfo.processInfo.systemUptime
            guard clock-start < expected + 40, clock-progress < 10 else { fatalError("播放停止於 \(last)") }
            guard let view = canvas.subviews.first?.subviews.first as? AVPlayerView,
                  let player = view.player, let item = player.currentItem else { continue }
            let t = player.currentTime().seconds
            if !checked && t > 2 {
                checked = true
                let file = (item.asset as! AVURLAsset).url
                let compressed = CommandLine.arguments[4]=="compressed"
                precondition(file.pathExtension == (compressed ? "mp3" : "caf"))
                precondition(!file.path.hasPrefix(external.path + "/"))
                // 只改名本次產生的檔案，確認持續播放不依賴重新開啟原路徑。
                let fixture = external.appendingPathComponent(name)
                try FileManager.default.moveItem(at:fixture,to:fixture.appendingPathExtension("offline"))
                print("原始測試檔已改名，使用本機檔案播放",file.lastPathComponent)
            }
            if expected >= 46 && !crossed43 {
                if t >= 41 && t < 43 && before43 == nil {
                    before43 = (t, OutputProbe.shared.report().0)
                }
                if t >= 45, let (time, frames) = before43 {
                    let delivered = OutputProbe.shared.report().0 - frames
                    print("跨越第 43 秒",time,t,"音訊幀增量",delivered)
                    precondition(delivered > 0 && reported >= 43000)
                    crossed43 = true
                }
            }
            if t > last + 0.01 { progress = clock; last = t }
            if t >= next || clock-progress > 1 {
                print("輸出",OutputProbe.shared.report(),"位置",t,"總長",item.duration.seconds,"速率",player.rate,"狀態",player.timeControlStatus.rawValue,"錯誤",String(describing:item.error))
                fflush(stdout)
                next = floor(t/10)*10+10
            }
            if t > 1 && t < expected-1 {
                let values = view.contentOverlayView?.subviews.compactMap { $0 as? MusicSpectrum }.first?.samples.snapshot() ?? []
                if values.contains(where:{abs($0)>0.001}) { samples+=1 } else { missing+=1 }
            }
        }
        let (frames,silent,peak)=OutputProbe.shared.report()
        print("輸出幀數",frames,"靜音幀",silent,"峰值",peak)
        print("完成",events,"位置",last,"耗時",clock-start,"波形",samples,"缺訊",missing)
        fflush(stdout)
        print("最後一筆播放中回報（毫秒）",reported)
        precondition(expected < 46 || crossed43)
        precondition(reported > Int(expected*1000)-2000)
        precondition(frames-silent >= Int(expected*44100)-4410 && peak>0.01 && peak<=1)
        precondition(events == ["ended 42"] && abs(last-expected)<1 && samples>Int(expected*2) && missing<4)
        host.closeAll()
    }
}
SWIFT
xcrun swiftc -parse-as-library "$work/test.swift" -o "$work/test"
mkdir -p "$work/etc/alsa/conf.d"
printf '# AgenticOS HRTF standard\n' > "$work/etc/alsa/conf.d/99-agenticos-spatial.conf"
mkdir -p "$work/home/agenticos/.local/share/agenticos"
printf '%s\n' -10 >"$work/home/agenticos/.local/share/agenticos/spatial-elevation"
cp ../assets/audio/kemar-7.1-v2.bin "$work/"
ffmpeg -loglevel error -f lavfi -i "sine=frequency=523:duration=$duration:sample_rate=44100" -ac 2 -q:a 3 "$source_dir/Stereo 立體聲 ~長時間測試~ A.mp3"
"$work/test" "$work" "$duration" "$source_dir" "${3:-pcm}"
