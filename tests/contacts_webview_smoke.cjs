// 使用打包後的頁面及真實 --contacts-ui，只模擬原生剪貼簿、郵件開啟與 WebView 傳輸。
"use strict";
const fs=require("node:fs"),os=require("node:os"),path=require("node:path"),assert=require("node:assert/strict");
const {execFileSync}=require("node:child_process");
const pw=require("playwright-core");
const binary=process.argv[2]||"target/debug/agenticos";
const bundled=JSON.parse(execFileSync(binary,["--bundled-apps-json"],{maxBuffer:64*1024*1024}));
const view=JSON.parse(bundled.find(x=>x.id==="office.contacts").package).view;
async function check(engine,locale){
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),"contacts-smoke-"));
 const env={...process.env,HOME:dir,XDG_DATA_HOME:dir};
 const cli=input=>JSON.parse(execFileSync(binary,["--contacts-ui"],{input:JSON.stringify(input),env}));
 const browser=await pw[engine].launch(engine==="webkit"?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
 try{
  const page=await browser.newPage({locale,viewport:{width:940,height:600}});
  const errors=[],commands=[];
  page.setDefaultTimeout(4200);
  page.on("pageerror",e=>errors.push(e.message));
  await page.route("**/*",route=>route.fulfill(route.request().url().endsWith("app.js")?
   {body:view.script,contentType:"application/javascript"}:{body:view.html,contentType:"text/html; charset=utf-8",
    headers:{"Content-Security-Policy":"default-src 'none';style-src 'unsafe-inline';script-src 'self'"}}));
  await page.exposeFunction("exchange",message=>{
   if(message[0]==="{")return JSON.stringify(cli(JSON.parse(message)));
   commands.push(message);return "OK";
  });
  await page.addInitScript(()=>{window.webkit={messageHandlers:{documentEditor:{postMessage:window.exchange}}}});
  const click=selector=>page.locator(selector).click();
  const wait=()=>page.waitForFunction(()=>!document.querySelector("main").hasAttribute("aria-busy"));
  const shot=async name=>{
   if(process.env.CONTACTS_SCREENSHOTS&&locale==="zh-TW")
    await page.screenshot({path:path.join(process.env.CONTACTS_SCREENSHOTS,engine+"-"+name+".png")});
  };
  const layout=async()=>{
   const overflow=await page.evaluate(()=>["html","body","aside","#app","#panel","#detail","#editor",".rowButton","#merge","#mergeBody","#mergeChoices","#mergeResult"].filter(s=>{
    const e=document.querySelector(s);return e&&e.clientWidth&&e.scrollWidth>e.clientWidth+1;
   }));
   assert.deepEqual(overflow,[]);
  };
  await page.goto("https://contacts.test/");
  await page.waitForSelector("#noRows");await click("#add");
  await page.fill('[name="name"]',"    ");await click("#save");assert(await page.isVisible("#editor"));
  await page.fill('[name="name"]',"林若晴");await page.fill('[name="organization"]',"日和設計工作室");
  await page.fill('[name="phone"]',"02 2345 6789");await page.fill('[name="email"]',"sunny+design@example.test");
  await page.fill('[name="note"]',"平日午後方便聯絡。\n週五遠端工作。");await page.check('[name="favorite"]');
  await page.evaluate(()=>window.dispatchEvent(new Event("agenticos-editor-close")));
  await page.waitForTimeout(60);assert.equal(commands.at(-1),"stay");
  await click("#save");await page.waitForSelector("#who");await wait();
  assert.equal(await page.textContent("#who"),"林若晴");
  await click("#mail");await wait();assert.equal(commands.at(-1),"mailto:sunny%2Bdesign@example.test");
  await click("#copy");await wait();assert.equal(commands.at(-1),"clip\n林若晴\n日和設計工作室\n02 2345 6789\nsunny+design@example.test");
  await click("#fields button:first-of-type >> nth=0");await wait();assert.equal(commands.at(-1),"clip\n02 2345 6789");
  const create=(name,organization,email,phone="")=>cli({op:"contacts_create",contact:{name,organization,email,phone},revision:cli({op:"contacts_query"}).revision});
  await click("#edit");
  create("王子安","青木建築","an@example.test");
  await page.fill('[name="name"]',"不應覆蓋");await click("#save");await page.waitForSelector("#problem");
  assert(await page.isVisible("#editor"));assert.equal(cli({op:"contacts_query",text:"林"}).total,1);
  await page.keyboard.press("Escape");await page.waitForSelector("#editor",{state:"hidden"});
  create("周芷涵","月光書店","zoe@example.test");create("徐博文","晴川科技","wen@example.test");
  create("許育玲","光合影像","lin@example.test");create("陳安琪","小木咖啡","angie@example.test");
  await click("#refresh");await wait();await page.waitForSelector("#who");await layout();await shot("detail");
  await click("#edit");await page.fill('[name="organization"]',"日和設計");await shot("edit");await click("#save");await wait();
  assert.equal(await page.innerText("#org"),"日和設計");
  await click('[data-t="favorites"]');await wait();assert.equal(await page.locator(".rowButton").count(),1);
  await click(".rowButton");await wait();await click("#star");await wait();
  assert.equal(await page.locator(".rowButton").count(),0);
  create("林工作室","另一筆","", "(02)2345-6789");
  await click('[data-t="duplicates"]');await wait();assert.equal(await page.locator(".rowButton").count(),2);
  await click(".rowButton >> nth=0");await wait();assert(await page.isVisible("#notice"));
  const compare=async()=>{await click("#compare");await wait();await page.waitForSelector("#merge[open]")};
  const choose=async()=>{
   await page.check("#merge-name-keep");await page.check("#merge-organization-other");
   await click("#mergeReview");await wait();await page.waitForSelector("#mergeSave");
  };
  await compare();await layout();await click("#mergeReview");
  assert(!await page.isVisible("#mergeSave"));
  await page.evaluate(()=>window.dispatchEvent(new Event("agenticos-editor-close")));
  await page.waitForTimeout(60);assert.equal(commands.at(-1),"stay");
  await choose();await layout();assert(await page.locator("#mergeCancel").evaluate(b=>b===document.activeElement));
  await click("#mergeBack");assert(await page.isChecked("#merge-organization-other"));
  await page.keyboard.press("Escape");await page.waitForSelector("#merge",{state:"hidden"});
  assert.equal(cli({op:"contacts_query"}).total,7);
  await click('[data-t="all"]');await wait();
  await page.fill("#search","0223 設計");await page.press("#search","Enter");await wait();
  assert.equal(await page.locator(".rowButton").count(),1);
  await page.setViewportSize({width:375,height:600});await layout();await click(".rowButton");await wait();
  await layout();await shot("phone");await click("#back");await page.waitForSelector("#search");
  await click(".rowButton");await wait();await click("#remove");await page.waitForSelector("#confirm");
  await page.keyboard.press("Escape");await page.waitForSelector("#confirm",{state:"hidden"});
  assert.equal(cli({op:"contacts_query"}).total,7);
  await click("#remove");await click("#delete");await wait();assert.equal(cli({op:"contacts_query"}).total,6);
  await page.waitForSelector("#search");await page.fill("#search","");await page.press("#search","Enter");await wait();
  for(let i=0;i<12;i++)create("User "+i,"Company "+i,"user"+i+"@example.test");
  await click("#refresh");await wait();await click("#next");await wait();assert.equal(await page.locator(".rowButton").count(),2);
  await click("#prev");await wait();assert.equal(await page.locator(".rowButton").count(),16);
  // 三人共用電話，若資料在確認前變更，預覽須失效且不可誤刪。
  const contact=create("Alice Wu","晴日設計","alice@example.test","0900-135-790");
  const other=cli({op:"contacts_create",revision:contact.revision,contact:{
   name:"Alice",organization:"晴日設計工作室",phone:"0900135790",note:"<script>bad()</script>",favorite:true}});
  create("Alice Team","團隊","team@example.test","0900135790");
  const selectTarget=async()=>{
   await click("#refresh");await wait();
   if(!await page.isVisible("#detail")){await click('[data-id="'+contact.id+'"]');await wait()}
   await compare();assert.equal(await page.locator("#matches .rowButton").count(),2);
   await click("#matches .rowButton >> nth=0");await wait();
  };
  await selectTarget();await choose();
  create("外部新增","通訊錄","new@example.test");
  await click("#mergeSave");await wait();await page.waitForSelector("#mergeProblem");
  assert(!await page.isVisible("#mergeSave"));assert.equal(cli({op:"contacts_query",matches_for:contact.id}).total,2);
  await click("#mergeCancel");await selectTarget();
  await page.setViewportSize({width:320,height:500});await layout();await shot("merge-mobile");
  await choose();await layout();assert.equal(await page.locator("#mergeResult script").count(),0);
  await page.setViewportSize({width:796,height:509});await click("#mergeBack");await layout();await shot("compare");
  await choose();await layout();await shot("preview");await click("#mergeSave");await wait();
  const kept=cli({op:"contacts_query",id:contact.id}).contact;
  assert.equal(kept.organization,"晴日設計工作室");assert.equal(kept.favorite,true);
  assert.equal(kept.note,"<script>bad()</script>\nAlice\n晴日設計");
  assert.equal(await page.locator("#fields script").count(),0);
  assert.equal(await page.innerText("#who"),kept.name);
  assert(!cli({op:"contacts_query",matches_for:contact.id}).contacts.some(c=>c.id===other.id));
  // 備註超長時不截斷、不提供寫入按鈕。
  for(const text of ["甲","乙"])cli({op:"contacts_create",revision:cli({op:"contacts_query"}).revision,
    contact:{name:"Aaron",phone:"0988000000",note:text.repeat(300)}});
  await click("#refresh");await wait();await click(".rowButton >> nth=0");await wait();await compare();
  assert(await page.isVisible("#mergeProblem"));assert(!await page.isVisible("#mergeSave"));await layout();await click("#mergeCancel");
  // 在主清單只剩一筆篩選結果時，候選仍能獨立換頁。從第二頁進入比較和預覽再退回。
  for(let i=0;i<18;i++)create("Group","Group","group"+i+"@example.test","0800123456");
  await page.fill("#search","group0@");await page.press("#search","Enter");await wait();
  assert.equal(await page.locator(".rowButton").count(),1);await click(".rowButton");await wait();await compare();
  assert.equal(await page.locator("#matches .rowButton").count(),16);
  await click("#matches .pager button:last-child");await wait();
  assert.equal(await page.locator("#matches .rowButton").count(),1);
  await click("#matches .rowButton");await wait();
  assert.equal(await page.locator("#mergeChoices input:enabled").count(),2);
  await page.check("#merge-email-other");await click("#mergeReview");await wait();
  assert(await page.isVisible("#mergeSave"));await click("#mergeBack");await click("#mergeBack");
  assert.equal(await page.locator("#matches .rowButton").count(),1);
  await click("#matches .pager button:first-child");await wait();
  assert.equal(await page.locator("#matches .rowButton").count(),16);await click("#mergeCancel");
  await page.setViewportSize({width:320,height:500});await click("#back");await click("#add");await layout();
  await page.fill('[name="name"]',"<img src=x>");await page.fill('[name="note"]',"<script>bad()</script>");
  await click("#save");await wait();await page.waitForSelector("#who");await layout();
  assert.equal(await page.locator("#who img,#fields script").count(),0);
  assert.equal(await page.textContent("#who"),"<img src=x>");
  await page.evaluate(()=>window.dispatchEvent(new Event("agenticos-editor-close")));
  await page.waitForTimeout(60);assert.equal(commands.at(-1),"close");
  assert.deepEqual(errors,[]);
  console.log(engine,locale,"通訊錄操作與排版通過");
 }finally{await browser.close();fs.rmSync(dir,{recursive:true,force:true})}
}
(async()=>{for(const name of ["chromium","webkit"])for(const lang of ["zh-TW","en-US","ko-KR","ja-JP"])await check(name,lang)})().catch(e=>{console.error(e);process.exitCode=1});
