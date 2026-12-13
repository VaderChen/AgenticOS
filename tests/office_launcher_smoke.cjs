// 由正式套件的 HTML 載入腳本，避免測試另行注入而漏掉入口故障。
const { webkit, chromium } = require("playwright");
const fs = require("node:fs"), assert = require("node:assert/strict");
async function check(engine) {
  const browser = await engine.launch();
  try {
    for (const app of ["suite","documents","spreadsheet","presentations"]) {
      const {view} = JSON.parse(fs.readFileSync(process.argv[2]+"/office."+app+".aosapp"));
      const page = await browser.newPage({locale:"zh-TW"});
      const errors = [];
      page.on("pageerror", error => errors.push(error.message));
      await page.addInitScript(() => {
        window.received = [];
        const postMessage = async command => {
          window.received.push(command);
          return command === "status" ? JSON.stringify({docx:true,pptx:true}) : "OK";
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
      assert.deepEqual(errors,[]);
      console.log(engine.name(),app,"通過");
      await page.close();
    }
  } finally { await browser.close(); }
}
(async()=>{for(const engine of [webkit,chromium])await check(engine)})().catch(e=>{console.error(e);process.exitCode=1;});
