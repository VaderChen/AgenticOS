// 只處理 WebKit 允許送至 Web Audio 的同源、未加密媒體。
// 受保護內容保留原生播放，避免建立輸出靜音的媒體來源。
((encoded) => {
    const samples = new Float32Array(Uint8Array.from(atob(encoded), c => c.charCodeAt(0)).buffer);
    const sources = globalThis.aosSpatial = new WeakMap();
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
        // 對應 KEMAR 的前左、前右、中央、後左、後右、側左及側右。缺少的聲道保持靜音。
        const splitter = context.createChannelSplitter(8);
        const bass = context.createBiquadFilter();
        bass.type = 'lowpass';
        bass.frequency.value = 120;
        const main = context.createGain();
        main.gain.value = 1.5;
        const limiter = context.createDynamicsCompressor();
        limiter.threshold.value = -2;
        limiter.knee.value = 0;
        limiter.ratio.value = 16;
        limiter.attack.value = 0.002;
        limiter.release.value = 0.2;
        main.connect(limiter);
        limiter.connect(context.destination);
        const gain = context.createGain();
        gain.gain.value = 0.5;
        splitter.connect(bass,3);
        bass.connect(gain);
        gain.connect(main);
        for (let speaker = 0; speaker < 7; speaker++) {
            const filter = context.createConvolver();
            filter.normalize = false;
            const impulse = context.createBuffer(2,576,48000);
            for (let ear = 0; ear < 2; ear++) {
                const offset = (speaker*2+ear)*576;
                impulse.copyToChannel(samples.subarray(offset,offset+576),ear);
            }
            filter.buffer = impulse;
            splitter.connect(filter,speaker < 3 ? speaker : speaker+1);
            filter.connect(main);
        }
        const input = context.createMediaElementSource(media);
        input.connect(splitter);
        sources.set(media,context);
    }
    document.addEventListener('encrypted', e => encrypted.add(e.target), true);
    document.addEventListener('playing', e => {
        try { connect(e.target); } catch { /* 裝置或媒體不支援時沿用原播放路徑。 */ }
    }, true);
})('__AGENTICOS_HRIR__');
