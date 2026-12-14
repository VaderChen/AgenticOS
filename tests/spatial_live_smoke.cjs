"use strict";
const {chromium,webkit}=require("playwright");
const assert=require("node:assert/strict");
const {execFileSync}=require("node:child_process");
const fs=require("node:fs"),path=require("node:path");
const base=path.join(__dirname,"../apps/spatial-audio");
const home=fs.mkdtempSync(path.join(require("node:os").tmpdir(),"aos-height-"));
process.on("exit",()=>fs.rmSync(home,{recursive:true,force:true}));
const request=input=>execFileSync(process.argv[2],["--audio-spatial","--ui"],{input,env:{...process.env,HOME:home},encoding:"utf8",maxBuffer:4*1024*1024});
async function test(engine){
  const browser=await engine.launch();
  try{
    const page=await browser.newPage({viewport:{width:1080,height:720}});
    const errors=[];
    page.on("pageerror",e=>errors.push(e.message));
    const auditions=[];
    await page.exposeFunction("send",input=>{
      const req=JSON.parse(input);
      if(req.op==="web-audition")auditions.push(req.speaker);
      return request(input);
    });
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
    await page.waitForSelector("#scene[data-head=scan]");
    await page.click('[data-view="top"]');
    async function verifyMap(){
      const points=await page.evaluate(async()=>{
        await new Promise(r=>requestAnimationFrame(()=>requestAnimationFrame(r)));
        const box=document.querySelector("#scene").getBoundingClientRect();
        return Object.fromEntries(Array.from(document.querySelectorAll("#labels button"),b=>
          [b.textContent,[parseFloat(b.style.left)-box.width/2,parseFloat(b.style.top)-box.height/2]]));
      });
      for(const [left,right] of [["FL","FR"],["SL","SR"],["BL","BR"]]){
        assert.ok(points[left][0]<0 && points[right][0]>0,left);
        assert.ok(Math.abs(points[left][1]-points[right][1])<0.01,left);
      }
      assert.ok(points.C[1]<0 && points.FL[1]<0 && points.BL[1]>0);
    }
    await verifyMap();
    const levels = new Map([[20,"高"],[10,"稍高"],[0,"標準"],[-10,"稍低"],[-20,"低"]]);
    assert.deepEqual(await page.locator("#elevation option").evaluateAll(
      options=>options.map(o=>[Number(o.value),o.textContent])),[...levels]);
    const curves=new Set();
    for(const degrees of [-20,-10,0,10,20,-10]){
      await page.selectOption("#elevation",String(degrees));
      await page.waitForFunction(d=>!document.querySelector("#elevation").disabled &&
        document.querySelector("#bearing").textContent.endsWith("高度 "+d),levels.get(degrees));
      const measurement=JSON.parse(request(JSON.stringify({op:"measure",speaker:"fl",profile:"standard",route:"preview"})));
      assert.equal(measurement.elevation,degrees);
      curves.add(JSON.stringify([measurement.left,measurement.right]));
      await verifyMap();
    }
    assert.equal(curves.size,5);
    for(const [speaker,azimuth] of [["SL",-90],["SR",90]]){
      const point=await page.evaluate(s=>{
        const label=[...document.querySelectorAll("#labels button")].find(b=>b.textContent===s);
        return {x:parseFloat(label.style.left),y:parseFloat(label.style.top)-1};
      },speaker);
      await page.locator("#scene").click({position:point});
      await page.waitForFunction(s=>document.querySelector("#selected").textContent.startsWith(s) &&
        document.querySelector("#status").textContent==="播放中",speaker,{timeout:12000});
      assert.equal(auditions.at(-1),speaker.toLowerCase());
      assert.equal(await page.locator("#bearing-dial").evaluate(el=>el.style.getPropertyValue("--bearing")),azimuth+"deg");
      if(process.env.SCENE_CAPTURE)await page.screenshot({path:path.join(process.env.SCENE_CAPTURE,engine.name()+"-"+speaker+".png")});
      await page.click("#stop");
      await page.waitForFunction(()=>!document.querySelector("#play").disabled);
    }
    console.log(engine.name(),await page.getAttribute("#scene","data-renderer"),"頂視角、五階高度、左右點擊與聲道一致");
    await page.reload();
    await page.waitForFunction(()=>document.querySelector("#elevation").value==="-10");
    assert.equal(await page.locator("#elevation option:checked").textContent(),"稍低");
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
