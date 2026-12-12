"use strict";

// 以一般 Linux 桌面帳號執行，需安裝 Python 3、Playwright Chromium、Office 引擎與 Poppler。
// node tests/office_edit_history_smoke.cjs /路徑/agenticos [測試樣本資料夾]
// 選用的 source.docx、source.xlsx、source.pptx 會複製到暫存目錄。
// 提供多段落或多張投影片的樣本，可同時檢查跨段落、跨投影片的復原。
const assert = require("node:assert/strict");
const fs = require("node:fs/promises");
const os = require("node:os");
const path = require("node:path");
const { spawn, execFileSync } = require("node:child_process");
const { chromium, webkit } = require("playwright");

const root = path.resolve(__dirname, "..");
const binary = process.argv[2] || "agenticos";
const fixtures = process.argv[3];
const sourceText = file => fs.readFile(path.join(root, file), "utf8");

function cli(mode, args, payload) {
  return new Promise((resolve, reject) => {
    const child = spawn(binary, [mode, ...args, ...(payload ? ["--stdin"] : [])],
      { stdio: ["pipe", "pipe", "pipe"], timeout: 60000 });
    const stdout = [], stderr = [];
    child.stdout.on("data", data => stdout.push(data));
    child.stderr.on("data", data => stderr.push(data));
    child.on("error", reject);
    child.on("close", code => {
      try {
        assert.equal(code, 0, Buffer.concat(stderr).toString());
        resolve(JSON.parse(Buffer.concat(stdout).toString()));
      } catch (error) { reject(error); }
    });
    child.stdin.end(payload ? JSON.stringify(payload) : "");
  });
}

async function checkFormat(browser, folder, kind, storage) {
  const sheet = kind === "xlsx";
  const mode = sheet ? "--spreadsheet-ui" : "--office-ui";
  const source = path.join(folder, (storage === "inline" ? "inline." : "history.") + kind);
  const inspectRuns = action => JSON.parse(execFileSync("python3",
    [path.join(__dirname, "office_history_runs.py"), action, source], { encoding: "utf8" }));
  let baselineRuns;
  if (fixtures) {
    await fs.copyFile(path.join(fixtures, "source." + kind), source);
    await fs.chmod(source, 0o600);
  } else {
    const blank = sheet ? "-" : kind;
    const edits = sheet ? [{ sheet: 0, row: 1, column: 1, input: storage === "inline" ? "42" : "樣本" }] : [];
    const created = await cli(mode, ["save", blank, source], { edits });
    assert.equal(created.saved, true, created.error);
    const initial = inspectRuns("seed");
    if (sheet) assert.equal(initial.storage, storage);
    baselineRuns = initial.runs;
    assert.deepEqual(baselineRuns, [
      { text: "前😀文", bold: false, color: "125BB2" },
      { text: "粗體🎵字", bold: true, color: "BC233C" },
      { text: "末🙂", bold: false, color: "248050" }
    ]);
  }
  const read = () => cli(mode, ["read", source]);
  const getFirst = snapshot => sheet ? snapshot.cells[0][0].input : snapshot.blocks[0].text;
  const snapshot = await read();
  assert.equal(snapshot.error, undefined);
  const original = getFirst(snapshot);

  const page = await browser.newPage({ locale: "zh-TW", viewport: { width: 375, height: 640 } });
  page.setDefaultTimeout(50000);
  const failures = [];
  const writes = [];
  page.on("pageerror", error => failures.push(error.message));
  const title = sheet ? "#file" : "#title";
  const input = sheet ? "#input" : "#text";
  const ready = () => page.waitForFunction(() => !document.querySelector("#open").disabled);
  const expectValue = value => page.waitForFunction(
    ([selector, text]) => document.querySelector(selector).value === text, [input, value]);
  async function save(viaToolbar = false) {
    const count = writes.length;
    if (viaToolbar) await page.click("#quick-save");
    else await page.keyboard.press("Control+s");
    await page.waitForFunction(() => !document.querySelector("#update").disabled);
    assert.equal(writes.length, count + 1, "應送出一次原檔儲存");
    return writes[count];
  }
  async function location(second) {
    if (sheet) {
      const visible = snapshot.sheets.map((item, index) => ({ ...item, index })).filter(item => item.state === "visible");
      const target = second && visible.length > 1 ? visible[1].index : snapshot.sheet;
      const tab = page.locator(`#sheet-tabs button[data-sheet="${target}"]`);
      if (await tab.getAttribute("aria-pressed") !== "true") {
        await tab.click();
        await page.waitForFunction(index => document.querySelector(`#sheet-tabs button[data-sheet="${index}"]`).getAttribute("aria-pressed") === "true", target);
        await ready();
      }
      await page.click(`td[data-row="0"][data-column="${second ? 1 : 0}"]`);
    } else if (kind === "pptx" && snapshot.parts > 1) {
      const part = second ? 2 : 1;
      if (!(await page.textContent("#slide-number")).startsWith(part + " /")) {
        await page.fill("#slide-target", String(part));
        await page.click("#slide-jump");
        await page.waitForFunction(n => document.querySelector("#slide-number").textContent.startsWith(n + " /"), part);
        await ready();
      }
    } else if (snapshot.blocks.length > 1) {
      await page.selectOption("#block", second ? "1" : "0");
    }
  }

  try {
    // 取代 WebKit 訊息傳送與系統選檔，其餘讀、寫、驗證版本均經真正 CLI。
    await page.exposeFunction("officeHost", async raw => {
      const separator = raw.indexOf("\n");
      const command = (separator < 0 ? raw : raw.slice(0, separator)).replace(/^sheet-/, "");
      const body = separator < 0 ? undefined : JSON.parse(raw.slice(separator + 1));
      let result;
      if (command === "status") result = await cli(mode, ["status"]);
      else if (command === "new" || command.startsWith("new-")) result = await cli(mode, ["read", sheet ? "-" : kind]);
      else if (command === "open" || command === "page") result = await cli(mode, ["read", source], body);
      else if (command === "update") {
        result = await cli(mode, ["update", source], body);
        writes.push(result);
      } else throw new Error("測試沒有預期此操作 " + command);
      return JSON.stringify(result);
    });
    const app = sheet ? "apps/spreadsheet/" : "apps/office/";
    const html = (await sourceText(app + "index.html"))
      .replace("/* AGENTIC_OFFICE_CHROME */", await sourceText("apps/office-suite/ribbon.css"))
      .replace("<!-- AGENTIC_OFFICE_FIND -->", await sourceText("apps/office-suite/find.html"))
      .replace("<body>", '<body data-office-format="' + kind + '">');
    await page.setContent(html);
    await page.addStyleTag({ content: await sourceText("linux/webview/controls.css") });
    await page.evaluate(() => {
      window.webkit = { messageHandlers: { documentEditor: { postMessage: raw => window.officeHost(raw) } } };
    });
    for (const file of [app + (sheet ? "sheet.bundle.js" : "office.bundle.js"), "linux/webview/controls.js"]) {
      await page.addScriptTag({ content: await sourceText(file) });
    }
    await page.click("#open");
    await page.waitForFunction(([selector, name]) => document.querySelector(selector).textContent === name,
      [title, path.basename(source)]);
    await ready();
    for (const tab of ["#home-tab", "#view-tab", "#file-tab"]) {
      await page.click(tab);
      const icons = tab === "#home-tab" ? [["cut", "剪下"]] : tab === "#file-tab" ?
        [["save", sheet ? "另存 XLSX" : "另存新檔"]] : [];
      for (const [id, name] of icons) {
        const action = page.getByRole("button", { name, exact: true });
        assert.equal(await action.getAttribute("id"), id);
        assert.ok(await action.evaluate(node => node.classList.contains("aos-icon-action")));
      }
      for (const button of ["#quick-save", "#undo", "#redo"]) {
        const box = await page.locator(button).boundingBox();
        assert.ok(box && box.width > 0 && box.x >= 0 && box.x + box.width <= 375, "歷程按鈕應完整顯示");
      }
    }
    assert.equal(await page.isDisabled("#undo"), true);
    assert.equal(await page.isDisabled("#redo"), true);

    if (baselineRuns) {
      assert.equal(original, baselineRuns.map(run => run.text).join(""));
      const expected = baselineRuns.map(run => [...run.text].length);
      if (!sheet) assert.deepEqual(snapshot.blocks[0].runLengths, expected);
      await page.fill(input, "短");
      assert.equal((await save()).saved, true);
      const overwritten = await read();
      assert.equal(getFirst(overwritten), "短");
      if (!sheet) assert.notDeepEqual(overwritten.blocks[0].runLengths, expected);
      await page.keyboard.press("Control+z");
      await expectValue(original);
      await ready();
      assert.equal((await save()).saved, true);
      const restored = await read();
      assert.equal(getFirst(restored), original);
      if (!sheet) assert.deepEqual(restored.blocks[0].runLengths, expected);
      assert.deepEqual(inspectRuns("read").runs, baselineRuns, "復原應讓每一段文字回到原有字重及顏色");
      console.log([kind, storage].filter(Boolean).join(" ") + " 一般、粗體與 emoji 的三段 OOXML 文字及顏色均已復原");
    }
    const invalidDraft = "字".repeat(3000);
    await page.fill(input, invalidDraft);
    const compositionKeepsKey = await page.locator(input).evaluate(field =>
      field.dispatchEvent(new KeyboardEvent("keydown", { key: "z", ctrlKey: true, isComposing: true,
        bubbles: true, cancelable: true })));
    assert.equal(compositionKeepsKey, true, "輸入法組字期間應保留按鍵");
    await page.keyboard.press("Control+z");
    await expectValue(original);
    await page.click("#redo");
    await expectValue(invalidDraft);
    await page.keyboard.press("Meta+z");
    await expectValue(original);

    const saved = sheet ? "=6*7" : "測試第一次修改";
    await page.fill(input, saved);
    await page.keyboard.press("Control+z");
    await expectValue(original);
    assert.equal(await page.textContent(title), path.basename(source));
    await page.keyboard.press("Meta+Shift+z");
    await expectValue(saved);
    await page.click("#apply");
    await ready();
    await page.click("#home-tab");
    assert.equal((await save(true)).saved, true);
    await page.click("#file-tab");
    const firstSave = await read();
    assert.equal(getFirst(firstSave), saved);
    if (sheet) assert.equal(firstSave.cells[0][0].display, "42");
    console.log(kind + " 草稿復原、重做及儲存已核對");

    await location(true);
    const otherOriginal = await page.inputValue(input);
    const otherEdit = sheet ? "=7*9" : "第二處的修改";
    await page.fill(input, otherEdit);
    await page.click("#apply");
    await ready();
    await page.click("#undo");
    await expectValue(otherOriginal);
    await ready();
    assert.equal(await page.textContent(title), path.basename(source), "應先復原第二處修改");
    await page.click("#redo");
    await expectValue(otherEdit);
    await ready();
    await page.click("#undo");
    await expectValue(otherOriginal);
    await ready();
    await page.click("#undo");
    await ready();
    await expectValue(original);
    if (sheet) {
      assert.equal(await page.inputValue("#address"), "A1");
      assert.equal(await page.inputValue("#sheet"), String(snapshot.sheet));
    } else {
      assert.equal(await page.inputValue("#block"), "0");
      if (kind === "pptx") assert.ok((await page.textContent("#slide-number")).startsWith("1 /"));
    }
    await page.keyboard.press("Control+y");
    await ready();
    await location(false);
    await expectValue(saved);
    assert.equal(await page.textContent(title), path.basename(source), "重做到磁碟版本應為已儲存");
    await page.click("#undo");
    await ready();
    assert.equal((await save()).saved, true);
    assert.equal(getFirst(await read()), original, "已儲存的修改應可復原並再次寫回");
    if (baselineRuns) assert.deepEqual(inspectRuns("read").runs, baselineRuns);
    assert.equal(await page.isDisabled("#redo"), false);

    const branch = sheet ? "新值" : "另一個修改";
    await location(false);
    await page.fill(input, branch);
    await page.click("#apply");
    await ready();
    assert.equal(await page.isDisabled("#redo"), true, "新編輯應清除舊的重做分支");
    await page.click("#open");
    await page.click("dialog[open] #cancel");
    await expectValue(branch);
    assert.equal(await page.isEnabled("#undo"), true);

    const external = await read();
    const edit = sheet ? { sheet: 0, row: 1, column: 1, input: "另一個程序" }
      : { part: 1, id: external.blocks[0].id, before: original, text: "另一個程序" };
    assert.equal((await cli(mode, ["update", source], { revision: external.revision, edits: [edit] })).saved, true);
    assert.ok((await save()).error, "舊版儲存應回報衝突");
    await expectValue(branch);
    assert.equal(await page.isEnabled("#undo"), true);
    assert.equal(getFirst(await read()), "另一個程序");
    await page.click("#open");
    await page.click("dialog[open] #discard");
    await expectValue("另一個程序");
    await ready();
    assert.equal(await page.isDisabled("#undo"), true, "重開文件應開始新的歷程");
    assert.equal(await page.isDisabled("#redo"), true);
    if (!sheet) {
      const slides = kind === "pptx";
      const add = slides ? "#append-slide" : "#append-paragraph";
      const lastText = "新增末尾 🎵";
      await page.click("#home-tab");
      assert.equal(await page.isVisible(slides ? "#append-paragraph" : "#append-slide"), false);
      const label = slides ? "在末尾新增投影片" : "在末尾新增段落";
      const action = page.getByRole("button", {name:label, exact:true});
      assert.equal(await action.getAttribute("id"), add.slice(1));
      assert.ok(await action.evaluate(el => el.classList.contains("aos-icon-action") &&
        getComputedStyle(el, "::before").maskImage.includes("image/svg+xml")));
      const bounds = await action.boundingBox();
      assert.ok(bounds && bounds.x >= 0 && bounds.x + bounds.width <= 375);
      await action.hover();
      assert.equal(await page.locator(".aos-icon-hint").innerText(), label);
      await page.click(add);
      await expectValue("");
      await ready();
      assert.equal(await page.locator(input).evaluate(el => el === document.activeElement), true);
      await page.fill(input, "第一筆追加");
      if (slides) await page.keyboard.press("Control+m");
      else await page.click(add);
      await expectValue("");
      await ready();
      await page.click("#undo");
      await expectValue("第一筆追加");
      await page.click("#redo");
      await expectValue("");
      await ready();
      await page.fill(input, lastText);
      await page.keyboard.press("Control+f");
      await page.fill("#find-query", lastText);
      if (slides) {
        const before = await page.textContent("#slide-number");
        await page.keyboard.press("Control+m");
        await ready();
        assert.equal(await page.textContent("#slide-number"), before, "尋找時應保持目前投影片");
        assert.equal(await page.locator("#find-query").evaluate(el => el === document.activeElement), true);
      }
      await page.click("#find-submit");
      await page.click("#find-results button");
      await expectValue(lastText);
      await ready();
      await page.click("#view-tab");
      await page.click("#preview");
      await ready();
      assert.equal(await page.locator("#image").evaluate(el => el.src.startsWith("data:image/png;base64,")), true);
      await page.click("#file-tab");
      await page.click("#open");
      await page.click("dialog[open] #cancel");
      await expectValue(lastText);
      assert.equal((await save()).saved, true);
      const reread = await cli(mode, ["read", source], {select_last:true});
      assert.equal(reread.blocks[0].text, lastText, "新增的文字應寫入最後的段落或投影片");
      if (slides) assert.equal(reread.parts, snapshot.parts + 2);
      await page.click("#undo");
      await expectValue("");
      assert.equal(await page.isDisabled("#undo"), true, "儲存後應在新增操作處停止復原");
      await page.click("#redo");
      await expectValue(lastText);
      console.log(kind + " 連續新增、編輯焦點、復原重做、搜尋、預覽、取消與儲存均已核對");
    }
    assert.deepEqual(failures, []);
    console.log(kind + " 切換位置、原檔復原再存、分支、取消與版本衝突均已核對");
  } catch (error) {
    const status = await page.locator(sheet ? "#file-state" : "#state").textContent({ timeout: 1000 }).catch(() => "");
    throw new Error(kind + " 編輯器回報 " + status, { cause: error });
  } finally { await page.close(); }
}

async function main() {
  const folder = await fs.mkdtemp(path.join(os.tmpdir(), "agentic-office-history-"));
  const browser = await (process.env.OFFICE_TEST_BROWSER === "webkit" ? webkit : chromium).launch();
  try {
    const formats = process.env.OFFICE_TEST_FORMAT ? process.env.OFFICE_TEST_FORMAT.split(",") : ["docx", "pptx", "xlsx"];
    for (const kind of formats) {
      assert.ok(["docx", "pptx", "xlsx"].includes(kind), "測試格式須為 docx、pptx 或 xlsx");
      await checkFormat(browser, folder, kind, kind === "xlsx" ? "shared" : undefined);
      if (!fixtures && kind === "xlsx") await checkFormat(browser, folder, kind, "inline");
    }
  } finally {
    await browser.close();
    await fs.rm(folder, { recursive: true, force: true });
  }
}
main().catch(error => { console.error(error); process.exitCode = 1; });
