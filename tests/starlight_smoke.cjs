"use strict";
const assert = require("node:assert/strict");
const {execFileSync} = require("node:child_process");
const {chromium,webkit} = require("playwright-core");
const run = (args,input) => execFileSync(process.argv[2],args,{input,encoding:"utf8",maxBuffer:16777216});
const {view} = JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(p=>p.id==="games.starlight").package);
const tools=run(["--find-tools","app:games.starlight"]);
for(const name of ["starlight_hint","starlight_play"]) assert(tools.includes(name));
const board="0011/0111/1111/1111";
const params={name:"starlight_hint",arguments:{board}};
const solution={next:"A1",remaining:1,moves:["A1"]};
assert.deepEqual(JSON.parse(run(["--local-tool",params.name,JSON.stringify({board})])),solution);
const msgs=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},
  {method:"notifications/initialized"},{method:"tools/call",id:2,params}];
const replies=run(["--mcp","--allow",params.name],msgs.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
assert.deepEqual(replies.trim().split("\n").map(JSON.parse).find(r=>r.id===2).result.structuredContent,solution);
const play=(code,moves)=>JSON.parse(run(["--starlight-hint",code,"--moves",moves]));
const solved={board:"1111/1111/1111/1111",played:1,solved:true,remaining:0,next:null};
assert.deepEqual(play(board,"a1"),solved);
assert.equal(play(board,"B1 B1").board,board);
for(const bad of ["","A0","Z1","A1 A1","A10"]) assert.throws(()=>play(board,bad));
params.name="starlight_play";
params.arguments.moves="A1";
const played=run(["--mcp","--allow",params.name],msgs.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
assert.deepEqual(played.trim().split("\n").map(JSON.parse).find(r=>r.id===2).result.structuredContent,solved);
(async()=>{
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch({executablePath:engine===webkit?process.env.GAMES_WEBKIT_BIN:process.env.GAMES_CHROMIUM_BIN});
    try{
      for(const locale of ["zh-TW","en","ja","ko"]){
        const page=await browser.newPage({locale,viewport:{width:locale==="zh-TW"?580:345,height:706}});
        const errors=[];
        page.on("pageerror",e=>errors.push(e.message));
        await page.setContent(view.html.replace('<script src="/app.js"></script>',""));
        await page.addScriptTag({content:view.script});
        assert.deepEqual(errors,[]);
        assert.equal(await page.locator("html").getAttribute("lang"),locale);
        for(const size of [4,5,6]){
          await page.selectOption("#board-size",String(size));
          await page.selectOption("#level",String(size-4));
          const code=()=>page.inputValue("#code");
          const initial=await code();
          const sol=JSON.parse(run(["--starlight-hint",initial]));
          assert.equal(sol.remaining,Math.round(size*size*[.18,.35,.55][size-4]));
          assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
          await page.focus(".point");
          await page.keyboard.press("ArrowRight");
          await page.keyboard.press("Enter");
          const stepped=play(initial,"B1");
          assert.equal(await code(),stepped.board);
          await page.click("#undo");
          assert.equal(await code(),initial);
          await page.click("#redo");
          assert.equal(await code(),stepped.board);
          await page.keyboard.press("Control+z");
          assert.equal(await code(),initial);
          await page.keyboard.press("Meta+Shift+z");
          assert.equal(await code(),stepped.board);
          await page.click("#undo");
          await page.click("#hint");
          assert.equal(await code(),initial);
          assert.equal((await page.getAttribute(".hint","aria-label")).split(",")[0],sol.next);
          await page.evaluate((moves)=>{
            for(const coord of moves)document.querySelector('[aria-label^="'+coord+'"].point').click();
          },sol.moves);
          assert(await page.isDisabled("#redo"));
          assert(!/0/.test(await code()));
          assert(await page.isDisabled("#hint"));
          await page.click("#retry");
          assert.equal(await code(),initial);
          await page.evaluate(()=>document.querySelector("details").open=true);
          await page.fill("#puzzle",stepped.board);
          await page.click("#load");
          assert.equal(await code(),stepped.board);
          assert((await page.textContent("#status")).endsWith(" "+stepped.remaining));
          assert(await page.isDisabled("#undo") && await page.isDisabled("#redo"));
          assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
          await page.fill("#puzzle","100/010/1x0");
          await page.press("#puzzle","Enter");
          assert(await page.textContent("[role=alert]"));
          assert.equal(await code(),stepped.board);
          await page.fill("#puzzle",board);
          await page.press("#puzzle","Enter");
          assert.equal(await page.inputValue("#board-size"),"4");
          await page.keyboard.press("Enter");
          assert.equal(await code(),solved.board);
          await page.click("#retry");
          assert.equal(await code(),board);
        }
        assert.deepEqual(errors,[]);
        await page.close();
      }
      console.log(engine.name(),"四語、三種尺寸、盤面載入、試走、鍵盤、提示、復原、重做與重試通過");
    }finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
