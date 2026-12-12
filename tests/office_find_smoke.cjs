"use strict";

// 先以 Python（python-docx、python-pptx、openpyxl）產生樣本，再以有 Playwright 的 Node 執行。
// python3 tests/office_find_samples.py create /tmp/find-samples
// node tests/office_find_smoke.cjs /絕對路徑/agenticos /tmp/find-samples [--real]
// --real 使用 source.docx、source.pptx、source.xlsx 唯讀樣本，並以獨立解析器取得目標。
const assert = require("node:assert/strict");
const { execFile, execFileSync } = require("node:child_process");
const { createHash } = require("node:crypto");
const fs = require("node:fs/promises");
const path = require("node:path");
const { chromium, webkit } = require("playwright");

const root = path.resolve(__dirname, "..");
const [binary, directory, flag] = process.argv.slice(2);
assert.ok(binary && directory && (!flag || flag === "--real"), "請指定 CLI 及樣本資料夾");
const real = flag === "--real";
const load = name => fs.readFile(path.join(root, name), "utf8");
const hash = bytes => createHash("sha256").update(bytes).digest("hex");

function readCli(mode, args, body) {
  return new Promise((resolve, reject) => {
    const cmd = [mode, ...args, ...(body ? ["--stdin"] : [])];
    const process = execFile(binary, cmd, { timeout: 90000, maxBuffer: 5 * 1024 * 1024 }, (error, stdout) => {
      if (error) return reject(Error("Office CLI 執行失敗 " + (error.code || error.signal)));
      try { resolve(JSON.parse(stdout)); } catch { reject(Error("Office CLI 回應格式不符")); }
    });
    process.stdin.end(body ? JSON.stringify(body) : "");
  });
}

async function verify(browser, kind) {
  const source = path.resolve(directory, "source." + kind);
  const before = hash(await fs.readFile(source));
  const sheet = kind === "xlsx", mode = sheet ? "--spreadsheet-ui" : "--office-ui";
  const expected = real ? JSON.parse(execFileSync(process.env.OFFICE_TEST_PYTHON || "python3", [
    path.join(__dirname, "office_find_samples.py"), "inspect", source
  ], { encoding: "utf8" })) : {
    text: "第二處 🎼 TargetMarker 混合文字", sheet: 2, address: "BC9876", part: 3
  };
  const read = body => readCli(mode, ["read", source], body);
  const page = await browser.newPage({ locale: "zh-TW", viewport: { width: 375, height: 680 } });
  page.setDefaultTimeout(80000);
  const input = sheet ? "#input" : "#text";
  const errors = [], lookups = [];
  page.on("pageerror", () => errors.push("頁面指令錯誤"));
  const ready = () => page.waitForFunction(() => !document.querySelector("#open").disabled);
  const buttons = page.locator("#find-results li>button:first-child");
  const waitCount = n => page.waitForFunction(n => document.querySelectorAll("#find-results li>button:first-child").length === n, n);
  async function openFind() {
    await ready();
    await page.keyboard.press("Control+f");
    await page.waitForFunction(() => document.querySelector("#office-find").open &&
      document.activeElement === document.querySelector("#find-query"));
  }
  async function marks(term, count) {
    const marked = await buttons.locator("mark").allTextContents();
    assert.ok(marked.length === count && marked.every(text => text.toLowerCase() === term.toLowerCase()),
      "每筆摘要應完整反白該筆實際符合字串");
  }
  async function search(term, count) {
    await page.fill("#find-query", term);
    await page.press("#find-query", "Enter");
    await waitCount(count);
    assert.ok(lookups.some(item => item.search.query === term), "搜尋應呼叫讀取文件的 CLI");
    await marks(term, count);
  }
  async function follow(index, text, selected, keyboard = false) {
    if (keyboard) {
      await buttons.nth(index).focus();
      await page.keyboard.press("Enter");
    } else await buttons.nth(index).click();
    await page.waitForFunction(() => !document.querySelector("#office-find").open);
    await page.waitForFunction(([id, expected]) => document.querySelector(id).value === expected, [input, text]);
    await ready();
    if (!sheet && selected) {
      assert.ok(await page.locator(input).evaluate((field, word) =>
        field.value.slice(field.selectionStart, field.selectionEnd) === word, selected),
      "文件應反白實際符合文字");
    }
  }

  try {
    await page.exposeFunction("findHost", async raw => {
      const at = raw.indexOf("\n");
      const cmd = (at < 0 ? raw : raw.slice(0, at)).replace(/^sheet-/, "");
      const body = at < 0 ? undefined : JSON.parse(raw.slice(at + 1));
      let result;
      if (cmd === "open" || cmd === "page") {
        result = await read(body);
        if (body?.search) lookups.push(body);
      } else if (cmd === "status") result = await readCli(mode, ["status"]);
      else if (cmd === "new" || cmd.startsWith("new-")) result = await readCli(mode, ["read", sheet ? "-" : kind]);
      else throw Error("搜尋期間出現非讀取操作");
      return JSON.stringify(result);
    });
    const app = sheet ? "apps/spreadsheet/" : "apps/office/";
    const html = (await load(app + "index.html"))
      .replace("/* AGENTIC_OFFICE_CHROME */", await load("apps/office-suite/ribbon.css"))
      .replace("<!-- AGENTIC_OFFICE_FIND -->", await load("apps/office-suite/find.html"))
      .replace("<body>", '<body data-office-format="' + kind + '">');
    await page.setContent(html);
    await page.addStyleTag({ content: await load("linux/webview/controls.css") });
    await page.evaluate(() => {
      window.webkit = { messageHandlers: { documentEditor: { postMessage: message => window.findHost(message) } } };
    });
    await page.addScriptTag({ content: await load(app + (sheet ? "sheet.bundle.js" : "office.bundle.js")) });
    await page.addScriptTag({ content: await load("linux/webview/controls.js") });

    await page.click("#open");
    await page.waitForFunction(id => document.querySelector(id).textContent.includes("source."),
      sheet ? "#file" : "#title");
    await ready();
    await page.click("#home-tab");
    const find = page.getByRole("button", { name: "尋找", exact: true });
    assert.equal(await find.getAttribute("id"), "find");
    assert.ok(await find.evaluate(button => button.classList.contains("aos-icon-action") &&
      getComputedStyle(button, "::before").maskImage.includes("image/svg+xml")));
    await find.click();
    await page.waitForFunction(() => document.querySelector("#office-find").open);
    await page.keyboard.press("Escape");
    await page.waitForFunction(() => !document.querySelector("#office-find").open &&
      document.activeElement.id === "find");
    await page.focus(input);
    await openFind();
    if (!real) {
      const matchCase = page.getByRole("checkbox", {name:"區分大小寫"});
      const whole = page.getByRole("checkbox", {name:sheet ? "符合整個儲存格" : "全字拼寫須相符"});
      async function noMatch(term) {
        await page.fill("#find-query",term);
        await page.press("#find-query","Enter");
        await page.waitForFunction(()=>document.querySelector("#find-status").textContent.includes("找不到"));
        assert.equal(await buttons.count(),0);
      }
      await matchCase.check();
      await noMatch("targetmarker");
      await search("TargetMarker",1);
      await whole.check();
      assert.equal(await buttons.count(),0);
      await noMatch(sheet ? "TargetMarker" : "Target");
      await search(sheet ? expected.text : "TargetMarker",1);
      if (!sheet) {
        const toggle=page.locator("#replace-tools summary"), action=page.locator("#find-results li>button+button");
        assert.equal(await action.isVisible(),false);
        await toggle.click();
        await action.waitFor({state:"visible",timeout:4000});
        await toggle.click();
        await action.waitFor({state:"hidden",timeout:4000});
        assert.equal(await buttons.count(),1);
      }
      await matchCase.uncheck();
      await whole.uncheck();
      assert.ok(await page.locator("#office-find").evaluate(el=>el.scrollWidth<=el.clientWidth));
    }
    if (real) {
      await page.getByRole("checkbox", {name:"區分大小寫"}).check();
      if (sheet) await page.getByRole("checkbox", {name:"符合整個儲存格"}).check();
    }
    await search(real ? expected.text : "🎼 targetmarker", 1);
    await follow(0, expected.text, real ? expected.text : "🎼 TargetMarker");
    if (sheet) {
      assert.equal(await page.inputValue("#sheet"), String(expected.sheet));
      assert.equal(await page.inputValue("#address"), expected.address);
    } else if (kind === "pptx") {
      assert.ok((await page.textContent("#slide-number")).startsWith(expected.part + " /"));
    }
    if (!real) {
      await openFind();
      await search("sIGnaL", 32);
      const first = await buttons.allTextContents();
      await page.click("#find-more");
      await waitCount(64);
      assert.ok(await buttons.nth(32).evaluate(node => node === document.activeElement));
      await page.keyboard.press("ArrowUp");
      assert.ok(await buttons.nth(31).evaluate(node => node === document.activeElement));
      await page.keyboard.press("ArrowDown");
      assert.ok(await buttons.nth(32).evaluate(node => node === document.activeElement));
      assert.deepEqual((await buttons.allTextContents()).slice(0, 32), first);
      await page.click("#find-more");
      await waitCount(70);
      await marks("signal", 70);
      assert.equal(new Set(await buttons.allTextContents()).size, 70, "續頁應無重複結果");
      await follow(69, "Signal 70", "Signal", true);
      if (sheet) {
        assert.equal(await page.inputValue("#address"), "B70");
        const waitInput=text=>page.waitForFunction(text=>document.querySelector("#input").value===text,text);
        await page.keyboard.press("Control+h");
        await page.fill("#find-query","signal");
        await page.fill("#replacement","編號🎵");
        await page.getByRole("checkbox",{name:"只限目前工作表"}).check();
        await page.click("#replace-all");
        await waitInput("編號🎵 70");
        assert.equal(lookups.at(-1).search.only_sheet,2);
        assert.ok((await page.textContent("#file-state")).includes("70"));
        await page.keyboard.press("Control+z");await waitInput("Signal 70");
        await page.keyboard.press("Control+y");await waitInput("編號🎵 70");
        await page.keyboard.press("Control+z");await waitInput("Signal 70");
        await openFind();
        await search("Signal 70",1);
        await page.fill("#replacement","單筆");
        await page.click("#find-results li>button+button");
        await waitInput("單筆");
        await page.keyboard.press("Control+z");await waitInput("Signal 70");
        await openFind();
        await search("65021",1);
        assert.ok(await page.locator("#find-results li>button+button").isDisabled());
        await page.getByRole("checkbox",{name:"包含公式"}).check();
        await search("65000",1);
        await page.fill("#replacement","70000");
        await page.click("#find-results li>button+button");
        await waitInput("=70000+21");
        await page.keyboard.press("Control+z");await waitInput("=65000+21");
        await openFind();
        await page.getByRole("checkbox",{name:"包含公式"}).uncheck();
        await search("Signal 70",1);
        await follow(0,"Signal 70");
      } else {
        // 不先展開結果分頁，批次仍須處理全部 70 個區塊。
        await page.keyboard.press("Control+h");
        await page.fill("#find-query","sIGnal");
        await page.fill("#replacement","批次🎵");
        await page.click("#replace-all");
        const waitText = text=>page.waitForFunction(text=>document.querySelector("#text").value===text,text);
        await waitText("批次🎵 70");
        await ready();
        assert.ok((await page.textContent("#state")).includes("70"));
        await openFind();
        await search("批次🎵",32);
        assert.equal(lookups.at(-1).edits.length,70);
        await page.keyboard.press("Escape");
        await page.keyboard.press("Control+z");await waitText("Signal 70");
        await page.keyboard.press("Control+y");await waitText("批次🎵 70");
        await page.keyboard.press("Control+z");await waitText("Signal 70");
        await ready();
        await openFind();
        await page.fill("#find-query","RangeKey");
        await page.click("#replace-all");
        await page.waitForFunction(()=>document.querySelector("#find-status").textContent.includes("唯讀"));
        await page.keyboard.press("Escape");
        assert.equal(await page.inputValue(input),"Signal 70");
      }

      // 只輸入、不按套用或儲存，檢查查詢快照與原檔 SHA-256。
      const draft = "未儲存測試 DraftOnly42";
      await page.fill(input, draft);
      await openFind();
      await search("draftonly42", 1);
      assert.ok(lookups.at(-1).edits.length, "草稿須包含在唯讀搜尋請求中");
      await follow(0, draft, "DraftOnly42");
      await page.focus(input);
      await openFind();
      await page.fill("#find-query", "不存在的字串 NoMatchForSuite");
      await page.press("#find-query", "Enter");
      await page.waitForFunction(() => !document.querySelector("#find-results li>button:first-child") &&
        /沒有|找不到|無符合|無相符|未找到/.test(document.querySelector("#find-status").textContent));
      await page.keyboard.press("Escape");
      await page.waitForFunction(id => !document.querySelector("#office-find").open &&
        document.activeElement.id === id, input.slice(1));
      if (!sheet) {
        await openFind();
        await search("rangekey", 2);
        await buttons.nth(1).click();
        await page.waitForFunction(id => {
          const field = document.querySelector(id);
          return !document.querySelector("#office-find").open && field.readOnly &&
            field.value.slice(field.selectionStart, field.selectionEnd) === "RangeKey" &&
            field.value.slice(field.selectionEnd).includes("結尾") &&
            !field.value.slice(field.selectionEnd).includes("RangeKey");
        }, input);
      } else {
        await openFind();
        await search("65021", 1);
        await follow(0, "=65000+21");
        assert.equal(await page.inputValue("#address"), "BC9877");
      }
    }
    assert.deepEqual(errors, []);
    assert.ok(hash(await fs.readFile(source)) === before, "唯讀搜尋應保留檔案內容");
    console.log(kind + (real ? " 真實文件的跨頁位置及原檔雜湊一致" :
      " 大小寫搜尋、跨頁跳轉、兩次續查、草稿、無結果與焦點還原通過"));
  } catch (error) {
    // 實檔模式的紀錄僅包含數量，保留私有文件內文與檔名。
    const state = await page.evaluate(() => ({
      focus: document.activeElement.id, open: document.querySelector("#office-find")?.open,
      matches: document.querySelectorAll("#find-results li>button:first-child").length
    })).catch(() => ({}));
    throw new Error(kind + " 搜尋測試失敗，已完成 " + lookups.length + " 次查詢 " + JSON.stringify(state),
      { cause: error });
  } finally { await page.close(); }
}

(async () => {
  const browser = await (process.env.OFFICE_TEST_BROWSER === "webkit" ? webkit : chromium).launch();
  try {
    for (const fmt of (process.env.OFFICE_TEST_FORMAT || "docx,pptx,xlsx").split(",")) {
      assert.ok(["docx", "pptx", "xlsx"].includes(fmt));
      await verify(browser, fmt);
    }
  } finally { await browser.close(); }
})().catch(error => { console.error(error); process.exitCode = 1; });
