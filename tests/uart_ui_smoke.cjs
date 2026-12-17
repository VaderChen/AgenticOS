// 在離線容器執行正式 UART 程序，由本機瀏覽器傳送桌面協定。
const {chromium,webkit}=require("playwright"),assert=require("node:assert/strict");
const {execFileSync,spawn}=require("node:child_process");
const docker=["exec","-i",process.env.UART_CONTAINER],base="/opt/agenticos/";
const apps=JSON.parse(execFileSync("docker",[...docker,base+"agenticos","--bundled-apps-json"],{encoding:"utf8",maxBuffer:32*1024*1024}));
const view=JSON.parse(apps.find(a=>a.id==="development.uart").package).view;
(async()=>{
for(const engine of [chromium,webkit]){
 const browser=await engine.launch(engine===webkit?{executablePath:process.env.WEBKIT_BIN}:{});
 try{for(const locale of ["zh-TW","ja","en","ko"]){
 const page=await browser.newPage({locale,viewport:{width:900,height:560}});
 page.setDefaultTimeout(4000);
 const errors=[];page.on("pageerror",e=>errors.push(e.message));
 const worker=spawn("docker",[...docker,base+(process.env.UART_BRIDGE||"bridge-aarch64")]);
 const lines=require("node:readline").createInterface({input:worker.stdout})[Symbol.asyncIterator]();
 let copied="",multiple=false;
 try{
 await page.exposeFunction("requestUART",async input=>{
   if(input.startsWith("clip\n")){copied=input.slice(5);return "OK"}
   worker.stdin.write(input+"\n");
   const raw=(await lines.next()).value;
   if(JSON.parse(input).op!=="list")return raw;
   const result=JSON.parse(raw);
   result.ports.push("ttyACM0","ttyUSB99");
   result.devices.push({port:"ttyACM0",access:"denied",usb:{vid:"1a86",pid:"55d4",product:multiple?"USB <b>Serial</b>":"USB Single Serial"}},
      {port:"ttyUSB99",access:"read_write",usb:null});
   if(multiple)result.devices.at(-1).usb={vid:"1234",pid:"4567"};
   return JSON.stringify(result);
 });
 await page.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:v=>window.requestUART(v)}}},configurable:true}));
 await page.route("**/*",r=>r.fulfill(r.request().url().endsWith("/app.js")?{body:view.script,contentType:"text/javascript; charset=utf-8"}:{body:view.html,contentType:"text/html; charset=utf-8"}));
 await page.goto("https://uart.test/");
 await page.waitForSelector("#refresh:enabled");
 assert.equal(await page.inputValue("#port"),"ttyACM0");
 if(locale==="zh-TW"){
   assert.equal(await page.innerText("#connect"),"授權連線");
   assert.match(await page.innerText("#device"),/^USB Single Serial .*1a86:55d4/);
   if(process.env.AUTH_SHOT && engine===chromium)await page.screenshot({path:process.env.AUTH_SHOT});
 }
 await page.click("#selftest");
 await page.waitForFunction(()=>document.querySelector("#notice").textContent.includes("TX 256 B · RX 256 B"));
 assert.equal(await page.inputValue("#port"),"ttyACM0");
 multiple=true;
 await page.selectOption("#port","");
 await page.click("#refresh");
 await page.waitForSelector("#refresh:enabled");
 assert.equal(await page.inputValue("#port"),"");
 await page.selectOption("#port","ttyACM0");
 assert.match(await page.innerText("#device"),/USB <b>Serial<\/b>.*1a86:55d4/);
 assert.equal(await page.locator("#device b").count(),0);
 assert(await page.isEnabled("#connect"));
 const unlock=await page.innerText("#connect");
 await page.click("#refresh");
 await page.waitForSelector("#refresh:enabled");
 assert.equal(await page.inputValue("#port"),"ttyACM0");
 await page.selectOption("#port","ttyUSB99");
 assert(await page.isEnabled("#connect"));
 assert.notEqual(await page.innerText("#connect"),unlock);
 assert(!(await page.innerText("#device")).includes("1a86"));
 await page.selectOption("#port","loopback");
 assert(await page.isHidden("#device"));await page.click("#connect");
 await page.waitForSelector('#link[data-on=true]');assert(await page.isDisabled('#selftest'));
 await page.fill("#data","測試 UART");await page.selectOption("#ending","CRLF");await page.press("#data","Enter");
 await page.waitForFunction(()=>document.querySelector("#log").childElementCount===2);
 assert.equal(await page.innerText("#counter"),"RX 13 B　 TX 13 B");
 await page.click("#pause");await page.selectOption("#format","HEX");await page.fill("#data","A0 0");await page.click("#send");
 assert.equal(await page.inputValue("#data"),"A0 0");
 await page.fill("#data","00 FF 1B 0A");await page.click("#send");
 await page.waitForFunction(()=>document.querySelector("#counter").textContent.includes("RX 17"));
 assert.equal(await page.locator("#log div").count(),2);
 await page.click("#pause");await page.selectOption("#view","HEX");await page.click("#copy");
 await page.waitForFunction(()=>document.querySelector("#notice").textContent.length>0);
 assert.match(copied,/00 FF 1B 0A/);
 if(process.env.SHOT&&engine===chromium&&locale==="zh-TW")await page.screenshot({path:process.env.SHOT});
 await page.setViewportSize({width:340,height:650});
 assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
 await page.click("#clear");await page.click("#connect");await page.waitForSelector('#link[data-on=false]');
 assert.deepEqual(errors,[]);
 }finally{worker.stdin.end();await page.close()}
 }}finally{await browser.close()}
 console.log(engine.name(),"四語系虛擬串列連線、文字、CRLF、HEX、暫停、複製和中斷通過");
}
})().catch(e=>{console.error(e);process.exitCode=1});
