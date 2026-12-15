// 模擬郵件 WebView 的本機訊息，不讀取或傳送真實郵件。
const fs=require("node:fs"),assert=require("node:assert/strict");
const {webkit,chromium}=require("playwright");
const read=p=>fs.readFileSync(p,"utf8");
async function test(browser,locale){
  const page=await browser.newPage({locale,viewport:{width:760,height:650}});
  page.setDefaultTimeout(3500);
  const errors=[];
  page.on("pageerror",e=>errors.push(e.message));
  await page.setContent(read("apps/mail/index.html").replace(/<script src="\/app\.js"[^>]*><\/script>/,""));
  await page.evaluate(()=>{
    window.commands=[];
    const bridge={postMessage:async message=>{
      const op=message.split("\n")[0];
      window.commands.push(op);
      if(op==="mail-send"){
        window.sent=JSON.parse(message.slice(message.indexOf("\n")+1));
        return "C";
      }
      if(op==="mail-draft")return JSON.stringify(window.draft);
      if(op==="mail-unlock")return JSON.stringify({ok:true,value:{preferred:"a",accounts:[{id:"a",enabled:true,email:"local@example.test"}]}});
      throw Error("不應觸發 "+op);
    }};
    window.webkit={messageHandlers:{documentEditor:bridge}};
  });
  await page.addScriptTag({content:read("apps/mail/mail.js")});
  const load=draft=>page.evaluate(value=>{
    window.draft=value;
    window.dispatchEvent(new Event("agenticos-editor-open"));
  },draft);
  const draft={cc:"copy@example.test",to:"first@example.test,second@example.test",subject:"會議 & 測試",body:"第一行\n第二行"};
  await load(draft);
  await page.waitForFunction(()=>document.getElementById("subject").value==="會議 & 測試");
  assert(await page.isHidden("#compose-pane"));
  await page.fill("#phrase","mock-test-only");
  await page.click("#unlock");
  await page.waitForSelector("#compose-pane");
  for(const [id,value] of Object.entries(draft))assert.equal(await page.inputValue("#"+id),value);
  assert(await page.evaluate(()=>document.querySelector("#to").checkValidity()));
  await page.fill("#body","尚未儲存");
  await load({...draft,body:"新草稿"});
  await page.click("#cancel");
  assert.equal(await page.inputValue("#body"),"尚未儲存");
  await load({...draft,body:"新草稿"});
  await page.click("#confirm-action");
  assert.equal(await page.inputValue("#body"),"新草稿");
  assert.deepEqual(await page.evaluate(()=>window.commands),["mail-draft","mail-unlock","mail-draft","mail-draft"]);
  await page.fill("#bcc","COPY@example.test");
  await page.click("#send");
  assert.equal(await page.isVisible("#confirm"),false);
  assert.equal(await page.evaluate(()=>document.activeElement.id),"bcc");
  await page.fill("#bcc","private@example.test");
  await page.click("#send");
  const confirmation=await page.textContent("#confirm-text");
  for(const id of ["to","cc","bcc"]) {
    const label=await page.textContent("#"+id+"-label");
    assert(label && confirmation.includes(label+" · "+(await page.inputValue("#"+id)).split(",")[0]));
  }
  await page.click("#cancel");
  assert.equal(await page.evaluate(()=>window.sent),undefined);
  await page.click("#send");
  await page.click("#confirm-action");
  await page.waitForFunction(()=>window.sent?.bcc==="private@example.test");
  assert.equal(await page.evaluate(()=>window.sent.cc),draft.cc);
  await page.setViewportSize({width:390,height:680});
  assert(await page.evaluate(()=>document.querySelector("#cc").getBoundingClientRect().bottom <
    document.querySelector("#bcc").getBoundingClientRect().top));
  await load({to:draft.to,subject:"next",body:"ok",bcc:"ignored@example.test"});
  await page.click("#confirm-action");
  await page.waitForFunction(()=>document.getElementById("subject").value==="next");
  assert.equal(await page.inputValue("#cc"),"");
  assert.equal(await page.inputValue("#bcc"),"");
  assert.deepEqual(errors,[]);
  await page.close();
}
(async()=>{
  for(const type of [webkit,chromium]){
    const browser=await type.launch();
    try{for(const locale of ["zh-TW","en","ja","ko"]){await test(browser,locale);console.log(type.name(),locale,"通過");}}
    finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
