// 從已封裝的套件載入頁面。只有剪貼簿與視窗訊息傳輸使用測試替身。
"use strict";
const {chromium, webkit} = require("playwright");
const {execFileSync} = require("node:child_process");
const assert = require("node:assert/strict");
const [binary="target/debug/agenticos",dir] = process.argv.slice(2);
const command = (args,input)=>execFileSync(binary,args,{input,encoding:"utf8",maxBuffer:32<<20});
const id="utilities.subscriptions";
const entry=JSON.parse(command(["--bundled-apps-json"])).find(app=>app.id===id);
const {view}=JSON.parse(entry.package);
const query={year:2028,items:[{name:"<img src=x>",cycle:"monthly",amount:"1.99",start:"2028-01-31"},
    {name:"甲",cycle:"yearly",amount:"1.00",start:"2024-02-29"}]};
(async()=>{
for(const engine of [webkit,chromium]) {
    const browser=await engine.launch(engine===webkit?{executablePath:process.env.WEBKIT_BIN}:{});
    try {
        for(const locale of ["zh-TW","en-US","ja-JP","ko-KR"]){
            const page=await browser.newPage({viewport:{width:940,height:680},locale,timezoneId:"America/Los_Angeles"});
            page.setDefaultTimeout(7000);
            const errors=[];
            let clip="",wait,release;
            page.on("pageerror",e=>{errors.push(e.message);console.error(e.message,e.stack)});
            await page.exposeFunction("nativeCall",async message=>{
                if(message.startsWith("clip\n")) {clip=message.slice(5);return "OK"}
                assert(message.startsWith("analysis\n"));
                if(wait)await wait;
                return command(["--local-tool","--analysis-request"],message.slice(9));
            });
            await page.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{
                documentEditor:{postMessage:m=>window.nativeCall(m)}
            }}}));
            await page.route("**/*",r=>r.fulfill(r.request().url().endsWith("app.js")?
                {body:view.script,contentType:"text/javascript"}:{body:view.html,contentType:"text/html;charset=utf-8"}));
            await page.goto("https://"+id+"/");
            await page.addStyleTag({path:__dirname+"/../linux/webview/controls.css"});
            await page.waitForSelector("#events li");
            assert.equal(await page.textContent("#annual"),"4,148.00");
            assert.equal(await page.locator("#months button").count(),12);
            assert.equal(await page.locator(".entry").count(),3);
            const fits=async()=>assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth &&
                [...document.querySelectorAll("input,select,button")].every(c=>!c.offsetWidth||c.getBoundingClientRect().right<=innerWidth+1)),locale);
            await fits();
            if(dir && locale==="zh-TW")await page.screenshot({path:dir+"/"+engine.name()+".png"});
            for(const width of [320,390,768]){
                await page.setViewportSize({width,height:780});await fits();
            }
            if(locale==="zh-TW"){
                if(dir)await page.screenshot({path:dir+"/"+engine.name()+"-mobile.png",fullPage:true});
                await page.click("summary");
                await page.fill("#json",JSON.stringify(query));await page.click("#load");
                await page.waitForFunction(()=>document.getElementById("annual").textContent==="24.88");
                await page.click("#copy");assert.deepEqual(JSON.parse(clip),query);
                await page.click("#next");
                await page.waitForFunction(()=>document.querySelector("#events time").textContent==="2028-06-30");
                await page.click("#prev");
                await page.waitForFunction(()=>document.querySelector("#events time").textContent==="2028-01-31");
                await page.focus('[data-month="2"]');await page.keyboard.press("Enter");
                await page.waitForFunction(()=>document.getElementById("subtotal").textContent==="2.99");
                assert.deepEqual(await page.locator("time").allTextContents(),["2028-02-29","2028-02-29"]);
                assert.equal(await page.locator("img").count(),0);
                await page.fill("#json",JSON.stringify({...query,year:0}));await page.click("#load");
                await page.waitForSelector("#status.bad");
                assert.equal(await page.inputValue("#year"),"2028");
                assert.equal(await page.textContent("#subtotal"),"2.99");
                await page.click("#add");
                assert.equal(await page.locator(".entry").count(),3);
                assert(await page.isDisabled("#copy"));
                await page.locator(".remove").last().click();
                assert.equal(await page.locator(".entry").count(),2);
                const amount=page.locator('[name="amount"]').first();
                await amount.fill("0");await page.click("#run");
                assert.equal(await amount.getAttribute("aria-invalid"),"true");
                await amount.fill("3.05");await page.click("#run");
                await page.waitForFunction(()=>document.getElementById("annual").textContent==="37.60");
                wait=new Promise(r=>release=r);
                await page.click("#all");
                await page.fill("#year","2030");release();
                await page.waitForFunction(()=>!document.getElementById("run").disabled);
                assert(await page.isHidden("#forecast"));
            }
            assert.deepEqual(errors,[]);
            await page.close();
            console.log(engine.name(),locale,"視窗檢查通過");
        }
    } finally {await browser.close()}
}
})().catch(e=>{console.error(e);process.exitCode=1});
