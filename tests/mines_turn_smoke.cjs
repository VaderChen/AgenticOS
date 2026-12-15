"use strict";
// 固定亂數讓同一局可重現正確與錯誤插旗，透過正式 WebView 腳本操作。
const {chromium} = require("playwright-core");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const read = file => fs.readFileSync(__dirname+"/../apps/games/"+file,"utf8");
(async () => {
    const browser = await chromium.launch({executablePath:process.env.CHROME_BIN});
    try {
        const page = await browser.newPage({locale:"zh-TW", viewport:{width:420,height:740}});
        const errors = [];
        page.on("pageerror",e => errors.push(e.message));
        page.setDefaultTimeout(4000);
        await page.setContent(read("game.html").replace("__GAME__","mines").replace("__LABELS__","")
            .replace("__BOARD_SIZES__","<option>9</option><option>16</option>").replace("__FLAG_ICON__","")
            .replace('<script src="/app.js"></script>',""));
        await page.evaluate(() => {Math.random = () => .42;});
        await page.addScriptTag({content:read("grid.js")+read("mines-rules.js")+read("mines.js")});
        const cells = page.locator(".point"), hint = page.locator("#hint");
        const opened = () => page.locator('[data-open="true"]').count();
        const pressF = async i => {await cells.nth(i).focus(); await page.keyboard.press("f");};
        assert(await hint.isDisabled());
        await pressF(0);
        assert.equal(await cells.first().textContent(),"⚑");
        await pressF(0);
        await cells.nth(40).click();
        await page.waitForFunction(() => document.querySelector("#detail").textContent.endsWith("0:01"));
        assert.equal(await opened(),60);
        await cells.nth(9).click();
        assert.equal(await opened(),60);
        await hint.click();
        assert.match(await page.textContent("#status"),/都應插旗/);
        assert.equal(await opened(),60);
        await pressF(0);
        await hint.click();
        assert.match(await page.textContent("#status"),/可翻開/);
        assert.equal(await page.locator(".point:focus").getAttribute("data-position"),"9");
        await page.keyboard.press("Enter");
        assert.equal(await opened(),61);
        assert.equal(await cells.nth(1).textContent(),"2");
        assert.equal(await page.locator('.point[style*="inset"]').count(),0);
        await page.click("#reset");
        await cells.nth(40).click();
        await cells.nth(1).click({button:"right"});
        await cells.nth(9).click();
        assert.equal(await page.textContent("#status"),"踩到地雷");
        assert.equal(await cells.first().getAttribute("data-hit"),"true");
        assert.equal(await cells.nth(1).textContent(),"✕");
        assert(await hint.isDisabled());
        const finalTime = await page.textContent("#detail");
        await page.waitForTimeout(1100);
        assert.equal(await page.textContent("#detail"),finalTime);
        await page.click("#reset");
        await cells.nth(40).click();
        // 依固定棋局產生通關路徑，保留 1 號格，最後透過數字格一次展開。
        const safe = await page.evaluate(() => Array.from(board.keys())
            .filter(i => !opened[i] && board[i] !== 9 && i !== 1));
        await pressF(0);
        for (const i of safe) await cells.nth(i).click();
        assert.equal(await opened(),70);
        await cells.nth(9).click();
        assert.equal(await page.textContent("#status"),"排雷完成");
        assert(await hint.isDisabled());
        assert.equal(await page.locator('[data-hit="true"]').count(),0);
        await page.selectOption("#board-size","16");
        assert.equal(await cells.count(),256);
        assert.equal(await opened(),0);
        assert.match(await page.textContent("#detail"),/0:00$/);
        assert(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
        assert.deepEqual(errors,[]);
        console.log("踩地雷插旗、提示、快速展開、錯誤旗子、計時與換盤通過");
    } finally { await browser.close(); }
})().catch(e => {console.error(e); process.exitCode=1;});
