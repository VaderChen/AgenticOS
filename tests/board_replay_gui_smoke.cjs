"use strict";
// 使用正式內嵌套件驗證回放不影響原局。
const {chromium,webkit}=require("playwright-core");
const assert=require("node:assert/strict");
const {execFileSync}=require("node:child_process");
const packages=JSON.parse(execFileSync(process.argv[2],["--bundled-apps-json"],{encoding:"utf8",maxBuffer:16*1024*1024}));
async function check(engine) {
  const browser=await engine.launch(engine===webkit?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
  try {
    for(const [kind,locale,width] of [["go","zh-TW",720],["gomoku","en",360],["go","ja",380],["gomoku","ko",690]]) {
      const {view}=JSON.parse(packages.find(item=>item.id==="games."+kind).package);
      const page=await browser.newPage({locale,viewport:{width,height:640}});
      page.setDefaultTimeout(4500);
      const errors=[];
      page.on("pageerror",e=>errors.push(e.message));
      await page.route("**/*",r=>{
        const js=r.request().url().endsWith("/app.js");
        return r.fulfill({body:js?view.script:view.html,contentType:(js?"text/javascript":"text/html")+"; charset=utf-8"});
      });
      await page.addInitScript(()=>{
        Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{
          async postMessage(request) {
            if (request === "open") return window.mockReply ?? "D\tgame.txt\n"+window.saved;
            if (!request.startsWith("copy\ntxt\n")) throw Error("unexpected request");
            window.saved = request.slice(9);
            return "S\tgame.txt";
          }
        }}}});
      });
      await page.goto("https://board.test/");
      await page.selectOption("#level","local");
      const go=kind==="go", buttons=page.locator("#board .point");
      const grid=page.locator("#review-grid .point");
      const side=i=>grid.nth(i).getAttribute("data-side");
      for(const at of go?[1,0,9]:[0,15,1,16,2,17,3,18,4])await buttons.nth(at).click();
      if(go){await page.click("#pass");await page.click("#pass");}
      const saved=await page.textContent("#status");
      await page.click("#review-open");
      assert.equal(await page.inputValue("#review-text"),go?"go 9 B9 A9 A8 pass pass":"gomoku 15 A15 A14 B15 B14 C15 C14 D15 D14 E15");
      assert.ok((await page.textContent("#review-info")).includes(saved.split(" · ")[0]));
      if(go)assert.match(await page.textContent("#review-info"),/81.*6\.5/);
      assert(await page.isDisabled("#branch"));
      const original=await page.inputValue("#review-text");
      await page.keyboard.press("Home");
      assert.equal(await side(1),"0");
      await page.click("#review-next");
      await page.click("#review-next");
      assert.equal(await side(0),go?"2":"1");
      await page.click("#review-next");
      assert.equal(await side(0),go?"0":"1");
      await page.click("#review-back");
      assert.equal(await side(0),go?"2":"1");
      assert.equal(await page.inputValue("#review-step"),"2");
      await page.click("#branch");
      assert(await page.isDisabled("#review-step"));
      assert(await page.isDisabled("#branch-undo"));
      assert.equal(await page.inputValue("#review-text"),original.split(" ").slice(0,4).join(" "));
      await grid.nth(go?9:1).press("Enter");
      assert.equal(await side(go?9:1),"1");
      assert.equal(await page.inputValue("#review-step"),"3");
      if(go){
        assert.equal(await side(0),"0");
        await page.click("#branch-pass");await page.click("#branch-pass");
        assert.match(await page.textContent("#review-info"),/81.*6\.5/);
        assert(await page.isDisabled("#branch-pass"));
        await page.click("#branch-undo");await page.click("#branch-undo");
      }else{
        assert(await page.isHidden("#branch-pass"));
        for(const at of [16,2,17,3,18,4])await grid.nth(at).click();
        assert.ok((await page.textContent("#review-info")).includes(saved.split(" · ")[0]));
        for(let i=0;i<6;i++)await page.click("#branch-undo");
      }
      await page.click("#branch-undo");
      assert.equal(await side(0),go?"2":"1");
      await grid.nth(go?2:4).click();
      assert.equal(await page.inputValue("#review-text"),go?"go 9 B9 A9 C9":"gomoku 15 A15 A14 E15");
      await page.click("#branch");
      assert.equal(await page.inputValue("#review-text"),original);
      assert.equal(await page.inputValue("#review-step"),"2");
      assert.equal(await side(go?2:4),"0");
      await page.fill("#review-text",kind+" 13 C1 C1");
      await page.click("#review-load");
      assert.match(await page.textContent("#review-error"),/#2/);
      assert(await page.isDisabled("#branch"));
      assert.equal(await grid.count(),go?81:225);
      await page.fill("#review-text",kind+" 13 C1 I8");
      await page.keyboard.press("Enter");
      assert.equal(await grid.count(),169);
      assert.equal(await side(5*13+8),"2");
      assert.equal(await page.textContent("#review-error"),"");
      assert.ok(await page.locator("#review").evaluate(d=>d.scrollWidth<=d.clientWidth+1));
      await page.keyboard.press("Control+z");
      await page.click("#review-close");
      await page.waitForFunction(()=>{
        const grid=document.getElementById("review-grid");
        return !grid.childElementCount && grid.onkeydown===null;
      });
      assert.equal(await page.textContent("#status"),saved);
      await page.click("#undo");
      await page.click("#review-open");
      assert.equal(await page.inputValue("#review-step"),go?"4":"8");
      await page.keyboard.press("Escape");
      await page.waitForSelector("#review",{state:"hidden"});
      await page.click("#reset");
      await page.click("#review-open");
      assert.equal(await page.inputValue("#review-step"),"0");
      await page.fill("#review-text",kind+" 13 C1 I8 A1");
      assert(await page.isDisabled("#review-save"));
      assert(await page.isDisabled("#review-resume"));
      await page.click("#review-load");
      await page.click("#review-back");
      await page.click("#review-save");
      const prefix=kind+" 13 C1 I8";
      assert.equal(await page.evaluate(()=>window.saved),prefix);
      await page.click("#review-close");
      await page.click("#review-open");
      await page.click("#review-file");
      assert.equal(await page.inputValue("#review-text"),prefix);
      await page.evaluate(k=>window.mockReply="D\tbad.txt\n"+k+" 13 C1 C1",kind);
      await page.click("#review-file");
      assert.match(await page.textContent("#review-error"),/#2/);
      assert.equal(await page.inputValue("#review-text"),prefix);
      await page.evaluate(()=>window.mockReply="C");
      await page.click("#review-file");
      await page.click("#review-resume");
      assert.equal(await buttons.count(),169);
      await page.click("#review-open");
      await page.click("#branch");
      if(go)await page.click("#branch-pass");
      else await grid.nth(0).click();
      const variation=await page.inputValue("#review-text");
      assert.equal(variation,prefix+(go?" pass":" A13"));
      await page.click("#review-resume");
      await page.click("#review-cancel");
      await page.click("#review-resume");
      await page.click("#review-confirm");
      await page.click("#review-open");
      assert.equal(await page.inputValue("#review-text"),variation);
      await page.click("#review-close");
      await page.click("#undo");
      await page.click("#review-open");
      assert.equal(await page.inputValue("#review-text"),prefix);
      assert.deepEqual(errors,[]);
      await page.close();
      console.log(engine.name(),kind,locale,"回放、另存、載入、分支續局、復原與重設通過");
    }
  } finally { await browser.close(); }
}
(async()=>{await check(webkit);await check(chromium);})().catch(e=>{console.error(e);process.exitCode=1;});
