const {chromium,webkit}=require("playwright");
const assert=require("node:assert/strict"),fs=require("node:fs");
(async()=>{
 for(const engine of [webkit,chromium]){
  const browser=await engine.launch();
  try{
   for(const width of [375,1100]){
    const p=await browser.newPage({viewport:{width,height:740}});
    p.setDefaultTimeout(4000);
    const sent=[],images=[],edits=[];let remembered=false;let hits=[{id:"abc",title:"測試"}];
    await p.route("**/*",route=>{
     const req=route.request(),path=new URL(req.url()).pathname;
     if(path==="/api"){
      const q=req.postDataJSON();
      if(q.op==="resume")return route.fulfill({status:remembered?200:401,json:{}});
      if(q.op==="login"){remembered=q.remember;return route.fulfill({headers:remembered?{}:{"X-Chat-Session":"test"},json:{}})}
      if(remembered){assert.equal(req.headers().authorization,undefined);if(q.op==="logout")remembered=false}
      else
      assert.equal(req.headers().authorization,"Bearer test");
      if(q.op==="send")sent.push(q);
      if(q.op==="rename"){edits.push(q);hits[0].title=q.text}
      if(q.op==="delete"){edits.push(q);hits=[]}
      if(["thumbnail","image"].includes(q.op)){
       images.push(q.op);
       return route.fulfill({contentType:"image/png",body:Buffer.from("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=","base64")});
      }
      return route.fulfill({json:({live:{state:"idle"},list:{hits},send:{thread_id:"abc"},history:{messages:[{role:"assistant",content:"<b>純文字</b>"},{role:"assistant",content:"模型 · cpu · PNG · --seed 1\n\n`/tmp/agenticos-12345678-1111-2222-3333-123456789abc.png`"}]}})[q.op]||{}});
     }
     const file={"/":"index.html","/app.js":"app.js","/style.css":"style.css"}[path];
     return file?route.fulfill({path:"linux/chat-web/"+file}):route.abort();
    });
    await p.goto("http://127.0.0.1:8080/");
    assert(await p.isVisible("#warning"));
    assert(!await p.isChecked("#remember"));
    if(width===375)await p.check("#remember");
    await p.fill("#user","test");await p.fill("#pwd","test");await p.click("#login button");
    if(width===375){await p.waitForSelector("#workspace");await p.reload();await p.waitForSelector("#workspace")}
    for(const mode of ["chat","generate","edit"]){
     await p.click('[data-mode="'+(mode==="chat"?"chat":"generate")+'"]');
     if(mode==="chat")await p.selectOption("#effort","high");
     if(mode==="edit")await p.check("#last");
     await p.fill("#prompt","測試");
     await p.dispatchEvent("#prompt","keydown",{key:"Enter",isComposing:true});
     assert.equal(sent.length,["chat","generate","edit"].indexOf(mode));
     await p.click("#send");
     await p.waitForFunction(()=>!document.querySelector("#send").disabled);
     assert.equal(sent.at(-1).mode,mode);
    }
    assert((await p.innerText("#messages")).includes("<b>純文字</b>"));
    assert.equal(sent[0].effort,"high");
    assert.equal(sent[1].effort,undefined);
    assert.equal(await p.locator("#modes button").count(),2);
    assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth&&document.querySelector("#send").getBoundingClientRect().top-document.querySelector("#prompt").getBoundingClientRect().bottom>=12));
    await p.waitForSelector(".thumbnail img");
    assert(!images.includes("image"));
    assert(!(await p.innerText("#messages")).includes("--seed"));
    await p.click(".thumbnail");await p.waitForSelector("#viewer #full");
    assert.equal(images.at(-1),"image");await p.click("#closeImage");
    if(width<720)await p.click("#menu");
    await p.click(".options");await p.click("#rename");await p.fill("#name","新名稱");await p.click("#apply");
    await p.waitForSelector('[aria-label="管理對話 新名稱"]');
    await p.click(".options");await p.click("#delete");await p.click("#cancel");assert.equal(edits.length,1);
    await p.click(".options");await p.click("#delete");await p.click("#apply");
    await p.waitForSelector(".options",{state:"detached"});
    assert.deepEqual(edits[1],{op:"delete",thread:"abc",confirm:true});
    if(width<720)await p.click("#menu");
    await p.click("#logout");await p.waitForSelector("#login");assert(!remembered);await p.close();
    console.log(engine.name(),width,"通過");
   }
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
