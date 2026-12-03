#!/usr/bin/env node
'use strict';

const fs = require('node:fs');
const zlib = require('node:zlib');

function trackKey(event) {
    const id = event.id2;
    // 追蹤匯出格式中的 local ID 只在程序內唯一，且同一軌道會依序重用 ID。
    if (id?.local !== undefined)
        return JSON.stringify([event.cat, event.scope, event.pid, id.local]);
    if (id?.global !== undefined)
        return JSON.stringify([event.cat, event.scope, 'global', id.global]);
    if (event.id !== undefined)
        return JSON.stringify([event.cat, event.scope, event.pid, event.id]);
    return null;
}

const stages = [
    'GenerationToBrowserMain',
    'BrowserMainToRendererCompositor',
    'RendererCompositorQueueingDelay',
    'RendererCompositorProcessing',
    'RendererCompositorToMain',
    'RendererMainProcessing',
    'RendererMainFinishedToCommit',
    'RendererMainFinishedToBeginImplFrame',
    'BeginImplFrameToSendBeginMainFrame',
    'SendBeginMainFrameToCommit',
    'Commit',
    'EndCommitToActivation',
    'Activation',
    'EndActivateToSubmitCompositorFrame',
    'SubmitToReceiveCompositorFrame',
    'ReceiveCompositorFrameToStartDraw',
    'StartDrawToSwapStart',
    'SwapEndToPresentationCompositorFrame',
];

function extractReleases(events) {
    const active = new Map();
    const results = [];
    const relevant = events.filter(e => (e.ph === 'b' || e.ph === 'e') &&
        (e.name === 'EventLatency' || stages.includes(e.name)));
    relevant.sort((a, b) => a.ts - b.ts);

    for (const e of relevant) {
        const track = trackKey(e);
        if (track === null) continue;
        if (e.name === 'EventLatency' && e.ph === 'b') {
            active.delete(track);
            if (e.args?.event_latency?.event_type === 'MOUSE_RELEASED')
                active.set(track, {start: e.ts, pid: e.pid, durations: new Map(), opened: new Map()});
            continue;
        }
        const row = active.get(track);
        if (!row) continue;
        if (e.name === 'EventLatency') {
            results.push({pid: row.pid, start: row.start, duration: e.ts - row.start, stages: row.durations});
            active.delete(track);
        } else if (e.ph === 'b') {
            row.opened.set(e.name, e.ts);
        } else if (row.opened.has(e.name)) {
            row.durations.set(e.name, (row.durations.get(e.name) || 0) + e.ts - row.opened.get(e.name));
            row.opened.delete(e.name);
        }
    }
    return results.sort((a, b) => a.start - b.start);
}

function main() {
    if (process.argv.length !== 3) {
        console.error('用法：node tests/browser_input_trace.cjs Chrome原生trace.json[.gz]');
        return 2;
    }
    let data = fs.readFileSync(process.argv[2]);
    if (data[0] === 0x1f && data[1] === 0x8b) data = zlib.gunzipSync(data);
    const trace = JSON.parse(data);
    const results = extractReleases(Array.isArray(trace) ? trace : trace.traceEvents);
    if (!results.length) {
        console.error('未找到完整的 MOUSE_RELEASED EventLatency 記錄');
        return 1;
    }
    console.log(['放鍵序號', 'Renderer_PID', '客體總時間_ms', ...stages.map(s => s + '_ms')].join('\t'));
    for (const [i, r] of results.entries()) {
        const format = us => us === undefined ? '—' : (us / 1000).toFixed(3);
        console.log([i + 1, r.pid, format(r.duration), ...stages.map(s => format(r.stages.get(s)))].join('\t'));
    }
    return 0;
}

if (require.main === module) {
    try { process.exitCode = main(); } catch (error) {
        console.error(error.message);
        process.exitCode = 1;
    }
}
module.exports = {extractReleases};
