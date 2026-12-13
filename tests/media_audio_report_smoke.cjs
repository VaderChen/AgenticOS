// 測試隔離環境中的音軌回報，受保護內容不可接上 Web Audio。
const assert = require("node:assert/strict");
const fs = require("node:fs");
const vm = require("node:vm");
const source = fs.readFileSync("apple-app/Sources/DesktopWorkspace.swift","utf8");
const report = source.split('private final class AudioReport:')[1].split('"""')[1];
const spatial = fs.readFileSync("apple-app/Native/MediaSpatial.js","utf8")
    .replace("__AGENTICOS_HRIR__",Buffer.alloc(14*576*4).toString("base64"));
const reports = [], listeners = {}, routes = [];
let tick, connections = 0;
class HTMLMediaElement { currentSrc = "https://example.test/video"; }
let media = new HTMLMediaElement();
const node = {connect() {}, frequency:{}, gain:{}};
class AudioContext {
    state = "running";
    createChannelSplitter(n) {
        assert.equal(n,8);
        return {connect(_,index) { routes.push(index); }};
    }
    createGain() { return node; }
    createBiquadFilter() { return node; }
    createConvolver() { return node; }
    createBuffer() { return {copyToChannel(data) { assert.equal(data.length,576); }}; }
    createMediaElementSource() { connections++; return node; }
}
const context = vm.createContext({
    document: {
        querySelectorAll() { return [media]; },
        addEventListener(name,fn) { (listeners[name] ??= []).push(fn); }
    },
    setInterval(fn) { tick=fn; }, HTMLMediaElement, AudioContext, URL, atob,
    location:new URL(media.currentSrc),
    webkit:{messageHandlers:{aosAudio:{postMessage(value){ reports.push(Array.from(value)); }}}}
});
function fire(event) { listeners[event].forEach(fn=>fn({target:media})); }
vm.runInContext(spatial,context);
vm.runInContext(report,context);
fire("encrypted");
fire("playing");
assert.equal(connections,0);
assert.deepEqual(reports.at(-1),[2,0,0]);
media.audioTracks=[{enabled:true,configuration:{numberOfChannels:6,sampleRate:48000}}];
tick();
assert.deepEqual(reports.at(-1),[2,6,48000]);
media.paused=true;
fire("pause");
assert.deepEqual(reports.at(-1),[0,0,0]);
media=new HTMLMediaElement();
fire("playing");
assert.deepEqual(routes.sort(),[0,1,2,3,4,5,6,7]);
assert.equal(connections,1);
assert.deepEqual(reports.at(-1),[3,0,0]);
console.log("音軌未知、受保護直出、六聲道回報、暫停及八路分流通過");
