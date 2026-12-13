"use strict";
const {chromium,webkit}=require("playwright");
const assert=require("node:assert/strict");
const {execFileSync}=require("node:child_process");
const fs=require("node:fs"),path=require("node:path");
const base=path.join(__dirname,"../apps/spatial-audio");
const request=input=>execFileSync(process.argv[2],["--audio-spatial","--ui"],{input,encoding:"utf8",maxBuffer:4*1024*1024});
async function test(engine){
  const browser=await engine.launch();
  try{
    const page=await browser.newPage({viewport:{width:1080,height:720}});
    const errors=[];
    page.on("pageerror",e=>errors.push(e.message));
    await page.exposeFunction("send",request);
    await page.addInitScript(()=>{
      window.aosWebAudition=true;
      Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:window.send}}}});
      const create=AudioContext.prototype.createGain;
      AudioContext.prototype.createGain=function(){
        const gain=create.call(this);
        const analyser=window.probe=this.createAnalyser();
        gain.connect(analyser);
        const sink=this.createGainOriginal();sink.gain.value=0;
        analyser.connect(sink);sink.connect(this.destination);
        gain.connect=()=>{};
        return gain;
      };
      AudioContext.prototype.createGainOriginal=create;
    });
    await page.route("**/*",r=>{const js=r.request().url().endsWith(".js");
      return r.fulfill({contentType:js?"text/javascript":"text/html; charset=utf-8",body:fs.readFileSync(path.join(base,js?"app.bundle.js":"index.html"))});});
    await page.goto("https://audio.test/");
    await page.waitForFunction(()=>document.querySelector("#itd").textContent.includes("µs"));
    await page.selectOption("#signal","sample-voice");
    await page.click("#play");
    await page.waitForFunction(()=>document.querySelector("#status").textContent==="播放中",null,{timeout:12000});
    const seen=await page.evaluate(async()=>{
      const samples=new Float32Array(2048),ids=new Set(),stats=new Set(),angles=new Set();
      let peak=0;
      for(let i=0;i<160;i++){
        await new Promise(r=>setTimeout(r,50));
        window.probe.getFloatTimeDomainData(samples);
        peak=Math.max(peak,...samples.map(Math.abs));
        for(const b of document.querySelectorAll("#speakers [data-live]")){
          ids.add(b.textContent);stats.add(document.querySelector("#ild").textContent);
          angles.add(document.getElementById("bearing-dial").style.getPropertyValue("--bearing"));
        }
        if(ids.size>=3&&stats.size>=2&&angles.size>=2&&peak>.001)break;
      }
      return [[...ids],[...stats],[...angles],peak];
    });
    console.log(engine.name(),seen);
    assert.ok(seen[0].length>=2 && seen[1].length>=2 && seen[2].length>=2 && seen[3]>.001);
    await page.click("#stop");
    await page.waitForFunction(()=>!document.querySelector("#play").disabled);
    assert.equal(await page.locator("[data-live]").count(),0);
    assert.deepEqual(errors,[]);
  }finally{await browser.close();}
}
(async()=>{for(const engine of [chromium,webkit])await test(engine)})().catch(e=>{console.error(e);process.exitCode=1});
