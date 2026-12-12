// 只處理 WebKit 允許送至 Web Audio 的同源、未加密媒體。
// 受保護內容保留原生播放，避免建立輸出靜音的媒體來源。
((encoded) => {
    const samples = new Float32Array(Uint8Array.from(atob(encoded), c => c.charCodeAt(0)).buffer);
    const sources = new WeakMap();
    const encrypted = new WeakSet();
    let context;
    function connect(media) {
        if (!(media instanceof HTMLMediaElement) || media.mediaKeys || encrypted.has(media)
            || !media.currentSrc || new URL(media.currentSrc, location.href).origin !== location.origin) return;
        if (sources.has(media)) {
            context.resume().catch(() => {});
            return;
        }
        context ??= new AudioContext({sampleRate:48000});
        if (context.state !== 'running') {
            context.resume().then(() => {
                if (context.state === 'running' && !media.paused) connect(media);
            }).catch(() => {});
            return;
        }
        // 由 Web Audio 依實際聲道配置混成立體聲，再套用前方左右耳脈衝。
        const stereo = context.createGain();
        stereo.channelCountMode = 'explicit';
        stereo.channelCount = 2;
        const splitter = context.createChannelSplitter(2);
        stereo.connect(splitter);
        for (let speaker = 0; speaker < 2; speaker++) {
            const filter = context.createConvolver();
            filter.normalize = false;
            const impulse = context.createBuffer(2,576,48000);
            for (let ear = 0; ear < 2; ear++) {
                const offset = (speaker*2+ear)*576;
                impulse.copyToChannel(samples.subarray(offset,offset+576),ear);
            }
            filter.buffer = impulse;
            splitter.connect(filter,speaker);
            filter.connect(context.destination);
        }
        const input = context.createMediaElementSource(media);
        sources.set(media,input);
        input.connect(stereo);
    }
    document.addEventListener('encrypted', e => encrypted.add(e.target), true);
    document.addEventListener('playing', e => {
        try { connect(e.target); } catch { /* 裝置或媒體不支援時沿用原播放路徑。 */ }
    }, true);
})('__AGENTICOS_HRIR__');
