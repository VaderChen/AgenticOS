"use strict";
// 在離線瀏覽器中操作正式棋盤，刻意延後系統 AI 回覆以檢查撤回。
const {chromium,webkit}=require("playwright-core");
const assert=require("node:assert/strict");
const fs=require("node:fs");
const read=file=>fs.readFileSync(__dirname+"/../apps/games/"+file,"utf8");
(async()=>{
  const browser=process.env.GAMES_WEBKIT_BIN
    ? await webkit.launch({executablePath:process.env.GAMES_WEBKIT_BIN})
    : await chromium.launch({executablePath:process.env.CHROME_BIN});
  try {
    for (const kind of ["go","gomoku","mines"]) {
      const page=await browser.newPage({locale:"zh-TW"});
      page.setDefaultTimeout(4000);
      const errors=[];
      page.on("pageerror",e=>errors.push(e.message));
      const mines=kind==="mines", size=kind==="gomoku"?15:9;
      await page.setContent(read("game.html").replace("__GAME__",kind)
        .replace("__LABELS__",mines?"":read("chess-text.json"))
        .replace("__BOARD_SIZES__","<option>"+size+"</option>").replace("__FLAG_ICON__","")
        .replace('<script src="/app.js"></script>',""));
      const script=mines?"mines":"chess";
      await page.addScriptTag({content:read("grid.js")+read(script+"-rules.js")+read(script+".js")});
      const points=page.locator(".point"), undo=page.locator("#undo");
      assert.equal(await points.count(),size*size);
      await points.nth(size+1).focus();
      for (const [key,index] of [["End",2*size-1],["Home",size],["Control+End",size*size-1],["Control+Home",0]]) {
        await page.keyboard.press(key);
        assert.equal(await page.locator(".point:focus").getAttribute("data-position"),String(index));
      }
      if (!mines) {
        await points.first().click();
        await page.waitForSelector('[data-side="2"]');
        await page.keyboard.press("Control+z");
        assert.equal(await page.locator('[data-side="0"]').count(),size*size);
        assert(await undo.isDisabled());
        await page.evaluate(()=>{window.webkit={messageHandlers:{gameAI:{postMessage:()=>new Promise(r=>window.reply=r)}}};});
        await page.selectOption("#level","system");
        await points.first().click();
        await page.waitForFunction(()=>!!window.reply);
        assert(await page.isDisabled("#review-open"));
        await undo.click();
        await page.evaluate(()=>window.reply(1));
        async function checkRecord(expected) {
          await page.click("#review-open");
          assert.equal(await page.inputValue("#review-text"),expected);
          await page.click("#review-close");
          await page.waitForSelector("#review-grid .point",{state:"detached"});
        }
        await checkRecord(kind+" "+size);
        assert.equal(await page.locator('[data-side="0"]').count(),size*size);
        assert(await undo.isDisabled());
        if (kind==="go") {
          await page.click("#pass");
          await undo.click();
          assert(await page.locator("#pass").isEnabled());
        }
        // 系統 AI 仍在等候時交給第二位玩家，舊回覆不能代替玩家下棋。
        await page.evaluate(()=>{window.reply=null;});
        await points.first().click();
        await page.waitForFunction(()=>!!window.reply);
        await page.selectOption("#level","local");
        const status=()=>page.textContent("#status");
        const side=i=>points.nth(i).getAttribute("data-side");
        assert.equal(await status(),"輪到白棋");
        await page.evaluate(()=>window.reply(1));
        assert.equal(await side(1),"0");
        await points.nth(2).focus();
        await page.keyboard.press("Enter");
        assert.equal(await side(2),"2");
        assert.equal(await status(),"輪到黑棋");
        await page.keyboard.press("Control+z");
        assert.equal(await side(0),"1");
        assert.equal(await side(2),"0");
        assert.equal(await status(),"輪到白棋");
        // 來回切換不會漏手，也不會在同一回合下兩次。
        await page.selectOption("#level","normal");
        await page.waitForSelector('[data-side="2"]');
        await undo.click();
        assert.equal(await page.locator('[data-side="0"]').count(),size*size);
        await page.selectOption("#level","local");
        await page.evaluate(()=>{window.calls=0;window.webkit.messageHandlers.gameAI.postMessage=()=>++window.calls;});
        if (kind==="go") {
          for (const i of [1,0,size]) await points.nth(i).click();
          assert.equal(await side(0),"0");
          await undo.click();
          assert.equal(await side(0),"2");
          await points.nth(size).click();
          await page.click("#pass");
          assert.equal(await status(),"白棋 停一手 · 輪到黑棋");
          await page.click("#pass");
          assert.match(await status(),/^黑棋獲勝/);
          await undo.click();
          assert.equal(await status(),"白棋 停一手 · 輪到黑棋");
          await points.nth(3).click();
          assert.equal(await status(),"輪到白棋");
        } else {
          for (const i of [0,15,1,16,2,17,3,18,4]) await points.nth(i).click();
          assert.equal(await status(),"黑棋獲勝");
          await undo.click();
          await points.nth(10).click();
          await points.nth(19).click();
          assert.equal(await status(),"白棋獲勝");
        }
        await checkRecord(kind==="go"?"go 9 B9 A9 A8 pass D9":"gomoku 15 A15 A14 B15 B14 C15 C14 D15 D14 K15 E14");
        assert.equal(await page.evaluate(()=>window.calls),0);
        await page.click("#reset");
        assert.equal(await status(),"輪到黑棋");
        assert(await undo.isDisabled());
      } else assert(await undo.isHidden());
      assert.deepEqual(errors,[]);
      await page.close();
      console.log(kind,"操作通過");
    }
  } finally {await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
