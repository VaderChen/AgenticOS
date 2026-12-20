"use strict";
// 在正式套件放入固定局面，確認提示不會代替玩家操作。
const assert=require("node:assert/strict");
const {execFileSync}=require("node:child_process");
const {chromium,webkit}=require("playwright-core");
const apps=JSON.parse(execFileSync(process.argv[2],["--bundled-apps-json"],{encoding:"utf8",maxBuffer:16777216}));
const {view}=JSON.parse(apps.find(a=>a.id==="games.minesweeper").package);
(async()=>{
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
    try{
      for(const locale of ["zh-TW","en","ja","ko"]){
        const page=await browser.newPage({locale,viewport:{width:420,height:640}});
        const errors=[];
        page.on("pageerror",e=>errors.push(e.message));
        await page.setContent(view.html.replace(/<script[^>]*src="\/app.js"><\/script>/,""));
        await page.addScriptTag({content:view.script});
        const first=page.locator(".point").first();
        for(const expected of ["true","false"]){
          await first.click({button:"right"});
          assert.equal(await first.getAttribute("data-flag"),expected);
          assert.equal(await page.locator('[data-open="true"]').count(),0);
          assert.equal(await page.getAttribute("#flag","aria-pressed"),"false");
          assert(await page.evaluate(()=>started===null));
        }
        await page.evaluate(()=>{
          board=new Uint8Array(points.length);
          board[0]=board[1]=1;
          opened[0]=opened[1]=1;
          revealed=2;
          show();
        });
        await page.click("#hint");
        const info=await page.evaluate(()=>({
          lit:points.flatMap((p,i)=>p.style.boxShadow?[i]:[]),
          opened:[...opened].reduce((a,b)=>a+b), marked,focus:points.indexOf(document.activeElement)
        }));
        assert.deepEqual(info,{lit:[0,1,2,11],opened:2,marked:0,focus:0});
        assert.match(await page.textContent("#status"),/1 \/ 1 .*\+ 1 \/ 2/);
        await page.evaluate(()=>{
          opened.fill(0);
          for(const i of [0,2,4]) { opened[i]=1;board[i]=i===2?3:1; }
          revealed=3;
          show();
        });
        await page.click("#hint");
        const linked=await page.evaluate(()=>({
          lit:points.flatMap((p,i)=>p.style.boxShadow?[i]:[]),
          opened:[...opened].reduce((a,b)=>a+b),marked,focus:points.indexOf(document.activeElement)
        }));
        assert.deepEqual(linked,{lit:[0,2,4,5,9,13,14],opened:3,marked:0,focus:0});
        assert.match(await page.textContent("#status"),/× 3/);
        await page.click("#reset");
        assert.equal(await page.locator(".point").evaluateAll(ps=>ps.filter(p=>p.style.boxShadow).length),0);
        assert(await page.isDisabled("#hint"));
        assert.deepEqual(errors,[]);
        await page.close();
      }
      console.log(engine.name(),"四語雙格與多格提示及重設通過");
    }finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
