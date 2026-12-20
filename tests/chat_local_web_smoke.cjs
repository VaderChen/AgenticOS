'use strict';
const assert=require('node:assert/strict');
const {readFileSync}=require('node:fs');
const {chromium,webkit}=require('playwright');
const read=file=>readFileSync('linux/chat-web/'+file,'utf8');
const html='<!doctype html><html><head><meta charset=utf-8><style>'+read('style.css')+read('local.html');
const script=read('vendor-js/marked.js')+'\n;\n'+read('messages.js')+
 "\nconst emojiData='"+read('vendor-js/NotoEmoji.woff2.b64')+"';\n"+read('local.js');
(async()=>{
 for(const engine of [chromium,webkit]){
  const browser=await engine.launch(engine===webkit?{executablePath:process.env.WEBKIT_BIN}:{});
  try{
   const page=await browser.newPage({viewport:{width:375,height:480}});
   page.setDefaultTimeout(5000);
   const errors=[];
   page.on('pageerror',e=>errors.push(e.message));
   await page.route('**/*',r=>r.fulfill(r.request().url().endsWith('/app.js')?
    {body:script,contentType:'text/javascript; charset=utf-8'}:{body:html,contentType:'text/html; charset=utf-8'}));
   await page.addInitScript(()=>{
    window.calls=[];
    window.state={first:0,serial:1,top:0,font:16,lang:'zh-TW',dy:0,messages:[
     {role:'user',content:'你好 👋',copy:true},
     {role:'assistant',timestamp_ms:1700000000000,content:'# 標題\n\n|項目|數值|\n|---|---|\n|語系|繁體中文|\n\n<img src=x onerror=alert(1)>\n\n'+
      '1. 測試文字\n'.repeat(60)+'\n```sh\n./start.sh\n```',copy:true}
    ]};
    window.webkit={messageHandlers:{documentEditor:{postMessage:async text=>{
     calls.push(text);
     if(text.startsWith("thumb "))return btoa(String.fromCharCode(38,148,211).repeat(128*128));
     return ['init','sync'].includes(text)?JSON.stringify(state):'ok';
    }}}};
   });
   await page.goto('https://local.test/');
   await page.waitForSelector('.markdown table');
   assert.equal(await page.locator('img').count(),0);
   assert.equal(await page.locator('pre code').innerText(),'./start.sh');
   assert(await page.evaluate(()=>document.fonts.check('16px ChatEmoji')&&pane.scrollTop>600&&pane.scrollWidth<=innerWidth));
   await page.evaluate(async()=>{
    state.position=184;
    await sync(true);
   });
   await page.waitForFunction(()=>calls.some(c=>c.startsWith("rects ")&&c.split(" ")[5]==="184"));
   assert.equal(await page.evaluate(()=>pane.scrollTop),184);
   await page.evaluate(async()=>{
    state.position=-1;
    state.top=1;
    await sync(true);
    delete state.position;
   });
   await page.waitForFunction(()=>atBottom());
   const btn=page.locator('.assistant .copyMessage');
   assert.equal(await btn.evaluate(b=>getComputedStyle(b).opacity),'0');
   const bounds=await btn.boundingBox();
   await page.mouse.move(bounds.x+5,bounds.y-15);
   assert.equal(await btn.evaluate(b=>getComputedStyle(b).opacity),'1');
   assert.deepEqual(await btn.boundingBox(),bounds);
   assert.match(await btn.locator('time').textContent(),/^\d\d:\d\d$/);
   await page.mouse.move(bounds.x+5,bounds.y+8,{steps:12});
   await btn.click();
   await page.waitForFunction(()=>calls.includes('copy 1'));
   await page.evaluate(()=>{Object.assign(state,{first:2,messages:[],dy:-200});dispatchEvent(new Event('agenticos-editor-open'))});
   await page.waitForFunction(()=>pane.scrollHeight-pane.clientHeight-pane.scrollTop>150);
   const old=await page.evaluate(()=>pane.scrollTop);
   await page.evaluate(()=>{Object.assign(state,{first:2,dy:0,serial:2,messages:[{role:'assistant',content:'下一段'}]});dispatchEvent(new Event('agenticos-editor-open'))});
   await page.waitForFunction(()=>pane.children.length===3);
   assert.equal(await page.evaluate(()=>pane.scrollTop),old);
   await page.evaluate(()=>{
    window.oldOffset=pane.scrollTop;window.prior=pane.lastElementChild;
    window.fixed=prior.querySelector("p");
    window.appendPart=(content,stream=1,append=1)=>{
     Object.assign(state,{serial:state.serial+1,messages:[{role:"assistant",content,stream,append,copy:!stream}]});
     dispatchEvent(new Event("agenticos-editor-open"));
    };
    appendPart("\n\n**繁體");
   });
   await page.waitForFunction(()=>serial===3);
   await page.waitForSelector("article[aria-busy=true]");
   await page.evaluate(()=>appendPart("中文**",0));
   await page.waitForSelector("article:last-child strong");
   assert(await page.evaluate(()=>prior===pane.lastElementChild&&fixed===prior.querySelector("p")&&
    prior.querySelector("strong").textContent==="繁體中文"&&pane.scrollTop===oldOffset));
   assert.equal(await page.textContent("#latest span"),"回到底部");
   await page.click("#latest");
   await page.waitForFunction(()=>atBottom()&&latest.hidden);
   await page.hover("article:last-child");
   await page.click("article:last-child .copyMessage");
   await page.waitForFunction(()=>calls.includes("copy 2"));
   await page.evaluate(()=>appendPart("重寫內容",0,0));
   await page.waitForFunction(()=>pane.lastElementChild.textContent.includes("重寫內容"));
   assert.equal(await page.locator("article:last-child strong").count(),0);
   for(const width of [375,850,1080,1600]){
    await page.setViewportSize({width,height:480});
    const layout=await page.evaluate(()=>({
     left:[...pane.querySelectorAll("article.assistant")].map(el=>el.getBoundingClientRect().left),
     gap:pane.clientWidth-pane.querySelector("article.user").getBoundingClientRect().right,
     overflow:pane.scrollWidth>pane.clientWidth
    }));
    assert.deepEqual(layout.left,[0,0]);
    assert(Math.abs(layout.gap)<=1&&!layout.overflow,JSON.stringify({width,layout}));
   }
   await page.evaluate(()=>{
    pane.scrollTop=0;
    Object.assign(state,{first:3,messages:[],assets:{revision:7,open:"預覽",edit:"編輯",outputs:"產出",
     items:[{row:2,file:"<img src=x>.md",more:2,image:"已完成"}]}});
    dispatchEvent(new Event("agenticos-editor-open"));
   });
   await page.waitForSelector(".outputs");
   assert.equal(await page.locator(".outputs").textContent(),"<img src=x>.md  +2");
   assert.equal(await page.locator("img").count(),0);
   assert(!await page.evaluate(()=>calls.includes("thumb 7 2")));
   await page.click("#latest");
   await page.waitForFunction(()=>document.querySelector("canvas").getContext("2d").getImageData(0,0,1,1).data[0]===38);
   for(const name of ["open","edit","outputs"])await page.click("."+name);
   await page.waitForFunction(()=>calls.includes("outputs 7 2"));
   assert.deepEqual(await page.evaluate(()=>calls.filter(c=>c.endsWith(" 7 2"))),
    ["thumb 7 2","open 7 2","edit 7 2","outputs 7 2"]);
   await page.evaluate(async()=>{
    window.originalCanvas=document.querySelector("canvas");
    window.originalFile=document.querySelector(".outputs");
    originalFile.focus();
    for(let n=1;n<=8;n++){
     state.assets.items[0].more=n;
     await sync();
    }
    await new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve)));
   });
   assert(await page.evaluate(()=>originalCanvas===document.querySelector("canvas")&&
    originalFile===document.activeElement&&originalFile.textContent.endsWith("+8")&&
    calls.filter(c=>c.startsWith("thumb ")).length===1));
   await page.evaluate(()=>{
    state.assets.items[0].generation=2;
    dispatchEvent(new Event("agenticos-editor-open"));
   });
   await page.waitForFunction(()=>calls.filter(c=>c==="thumb 7 2").length===2&&!originalCanvas.isConnected);
   await page.evaluate(async()=>{
    state.assets.items[0].image="未偵測到明顯改色。請指定要改色的部位，並試用指令編輯模型。";
    state.assets.items[0].generation++;
    delete state.assets.items[0].file;
    await sync();
   });
   for(const [width,height] of [[640,142],[380,150],[350,120],[640,190],[860,480]]){
    await page.setViewportSize({width,height});
    await page.evaluate(()=>{pane.scrollTop=pane.scrollHeight});
    const layout=await page.evaluate(()=>{
     const rect=selector=>document.querySelector(selector).getBoundingClientRect();
     const box=rect(".open canvas"),edit=rect(".edit"),notice=rect(".notice");
     const copy=rect(".assistant:last-child .copyMessage");
     return {visible:box.top>=0&&box.bottom<=innerHeight&&edit.bottom<=innerHeight,
      side:box.right<=edit.left&&box.right<=notice.left,wide:pane.scrollWidth>pane.clientWidth,
      overlap:copy.top<edit.bottom&&copy.bottom>edit.top&&copy.left<edit.right,
      size:box.width,top:box.top,bottom:box.bottom};
    });
    assert(layout.visible&&!layout.wide&&!layout.overlap,JSON.stringify({width,height,layout}));
    if(width>=380&&height<=230)assert(layout.side);
    if(height>=142)assert.equal(Math.round(layout.size),128);
   }
   await page.waitForFunction(()=>calls.filter(c=>c==="thumb 7 2").length===3);
   assert.equal(await page.evaluate(()=>calls.filter(c=>c==="thumb 7 2").length),3);
   assert.deepEqual(await page.evaluate(async()=>{
    await chain;
    const bridge=window.webkit.messageHandlers.documentEditor;
    const post=bridge.postMessage;
    const received=[];
    let release;
    const stall=new Promise(resolve=>{release=resolve});
    bridge.postMessage=async text=>{
     if(text.startsWith("rects ")&&Number(text.split(" ")[1])>=100){
      received.push(Number(text.split(" ")[1]));
      await stall;
     }
     return post(text);
    };
    for(let n=100;n<=120;n++)reportBounds([n,innerWidth,innerHeight,1]);
    release();
    while(reporting)await new Promise(resolve=>setTimeout(resolve,0));
    bridge.postMessage=post;
    return received;
   }),[100,120]);
   await page.evaluate(()=>{
    state.assets={revision:0,items:[],title:"未完成",limit:"已截短",preview:"**暫存文字**"};
    dispatchEvent(new Event("agenticos-editor-open"));
   });
   await page.waitForSelector(".preview strong");
   assert.equal(await page.locator(".attachments").count(),0);
   assert.deepEqual(errors,[]);
   console.log(engine.name(),'本機對話通過');
  }finally{await browser.close()}
 }
})().catch(error=>{console.error(error);process.exitCode=1});
