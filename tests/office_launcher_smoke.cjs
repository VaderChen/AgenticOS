// 由正式套件的 HTML 載入腳本，避免測試另行注入而漏掉入口故障。
const { webkit, chromium } = require("playwright");
const fs = require("node:fs"), assert = require("node:assert/strict");
async function check(engine) {
  const browser = await engine.launch();
  try {
    for (const app of ["suite","documents","spreadsheet","presentations"]) {
      const {view} = JSON.parse(fs.readFileSync(process.argv[2]+"/office."+app+".aosapp"));
      if (view.html.includes("<!-- AGENTIC_EDITOR_RIBBON -->")) {
        const source = fs.readFileSync("apps/office/index.html","utf8");
        view.html = view.html.replace("<!-- AGENTIC_EDITOR_RIBBON -->",()=>source.match(/<header class="office-ribbon">[\s\S]*?<\/header>/)[0])
          .replace("/* AGENTIC_EDITOR_STYLE */",()=>source.split("<style>")[1].split("</style>")[0])
          .replace("<!-- AGENTIC_EDITOR_TRANSLATIONS -->",()=>source.split('<template id="office-translations">')[1].split("</template>")[0])
          .replace("/* AGENTIC_OFFICE_CHROME */",()=>fs.readFileSync("apps/office-suite/ribbon.css","utf8"))
          .replace("<!-- AGENTIC_OFFICE_FIND -->",()=>fs.readFileSync("apps/office-suite/find.html","utf8"));
      }
      const page = await browser.newPage({locale:"zh-TW"});
      const errors = [];
      page.on("pageerror", error => errors.push(error.message));
      await page.addInitScript(() => {
        window.received = [];
        window.ready = !sessionStorage.missing;
        const postMessage = async command => {
          window.received.push(command);
          return command === "status" ? JSON.stringify({docx:window.ready,pptx:window.ready,python3:window.ready,install:"mock"}) : "OK";
        };
        Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage}}}});
      });
      await page.route("https://office.test/**",route=>route.fulfill(route.request().url().endsWith("/app.js") ?
        {contentType:"application/javascript",body:view.script} : {contentType:"text/html",body:view.html}));
      await page.goto("https://office.test/");
      if(app === "suite") {
        for (const id of ["new-docx","new-xlsx","new-pptx","open"]) await page.click("#"+id,{timeout:3000});
        await page.evaluate(()=>window.dispatchEvent(new Event("agenticos-editor-close")));
        assert.deepEqual(await page.evaluate(()=>window.received),["status","new-docx","new-xlsx","new-pptx","open","close"]);
      } else {
        assert.equal(await page.locator('script[src="/app.js"]').count(),1);
      }
      await page.evaluate(() => { sessionStorage.missing = "1"; });
      await page.reload();
      if (app === "spreadsheet") await page.click("#file-tab",{timeout:3000});
      await page.click("#install-office",{timeout:3000});
      await page.waitForFunction(()=>window.received.includes("install-office"),null,{timeout:3000});
      assert.equal(await page.evaluate(()=>window.received.filter(c=>c==="install-office").length),1);
      if (app !== "spreadsheet") {
        await page.evaluate(()=>{ window.ready = true; });
        await page.click(app === "suite" ? "#check" : "#refresh-runtime",{timeout:3000});
        await page.waitForSelector("#setup",{state:"hidden",timeout:3000});
      }
      assert.deepEqual(errors,[]);
      console.log(engine.name(),app,"通過");
      await page.close();
    }
  } finally { await browser.close(); }
}
(async()=>{for(const engine of [webkit,chromium])await check(engine)})().catch(e=>{console.error(e);process.exitCode=1;});
