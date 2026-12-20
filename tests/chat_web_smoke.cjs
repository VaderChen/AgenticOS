const {chromium,webkit}=require("playwright");
const assert=require("node:assert/strict"),fs=require("node:fs");
(async()=>{
 for(const engine of [webkit,chromium]){
  const browser=await engine.launch(engine===webkit?{executablePath:process.env.WEBKIT_BIN}:{});
  try{
   for(const width of [375,1100]){
    const p=await browser.newPage({locale:width===375?"ko-KR":"ja-JP",viewport:{width,height:740}});
    p.setDefaultTimeout(4000);
    const sent=[],images=[],edits=[];let unanswered=false,waiting=false,remembered=false,polls=0;let profile={model:"Qwen4",image_model:"qwen-image-2.1-turbo",efforts:["none","low","high","xhigh"]};let hits=[{id:"abc",title:"測試"}];
    await p.route("**/*",route=>{
     const req=route.request(),path=new URL(req.url()).pathname;
     if(req.url().startsWith("blob:"))return route.continue();
     if(path==="/api"){
      const q=req.postDataJSON();
      if(q.op==="resume")return route.fulfill({status:remembered?200:401,json:{preferences:"test-user"}});
      if(q.op==="login"){remembered=q.remember;return route.fulfill({headers:remembered?{}:{"X-Chat-Session":"test"},json:{preferences:q.user+"-user"}})}
      if(remembered){assert.equal(req.headers().authorization,undefined);if(q.op==="logout")remembered=false}
      else
      assert.equal(req.headers().authorization,"Bearer test");
      if(q.op==="history"&&unanswered)return route.fulfill({json:{messages:[{role:"user",content:"查詢"}]}});
      if(q.op==="send"){sent.push(q);waiting=q.mode==="chat"&&!process.env.PLAN_CHAT_ONLY}
      if(q.op==="live"&&waiting&&!polls++)return route.fulfill({json:{state:"running",thread_id:"abc",phase:"thinking",elapsed_ms:2100,reasoned:true,summary:"即時進度 <b>測試</b>"}});
      if(q.op==="live"&&waiting)return route.fulfill({json:{state:"running",thread_id:"abc",tools:[{name:"system_pressure"}],summary:"公開摘要",run_id:"run-1",question:{id:"52",prompt:"選擇",options:["A","B"]}}});
      if(q.op==="answer"){
       assert.deepEqual(q,{op:"answer",question:"52",thread:"abc",run:"run-1",text:"B"});waiting=false;
      }
      if(q.op==="rename"){edits.push(q);hits[0].title=q.text}
      if(q.op==="delete"){edits.push(q);hits=[]}
      if(["thumbnail","image"].includes(q.op)){
       images.push(q.op);
       return route.fulfill({contentType:"image/png",body:Buffer.from("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=","base64")});
      }
      return route.fulfill({json:({live:{state:"idle",profile},list:{hits},send:{thread_id:"abc"},history:{messages:[{role:"user",content:"測試"},{role:"assistant",content:"<b>純文字</b>\n\n**狀態**\n\n- 測試 `top`\n- [不允許](javascript:alert(1))\n\n|名稱|數量|\n|---|---|\n|CPU|16|\n\n```sh\necho ok\n```"},{role:"assistant",content:"模型 · cpu"+(width===375?" · edit-check=color_unconfirmed":"")+" · PNG · --seed 1\n\n`/tmp/agenticos-12345678-1111-2222-3333-123456789abc.png`"}]}})[q.op]||{}});
     }
     if(path==="/app.js")return route.fulfill({contentType:"text/javascript; charset=utf-8",body:["messages.js","app.js"].map(f=>fs.readFileSync("linux/chat-web/"+f,"utf8")).join("\n")});
     const file={"/":"index.html","/mark.svg":"mark.svg","/i18n.js":"i18n.js","/marked.js":"vendor-js/marked.js","/app.js":"app.js","/style.css":"style.css"}[path];
     return file?route.fulfill({path:"linux/chat-web/"+file}):route.abort();
    });
    await p.goto("http://127.0.0.1:8080/");
    assert(await p.isVisible("#warning"));
    assert.equal(await p.innerText("#station"),"127.0.0.1:8080");
    assert.equal(await p.inputValue("#login .language"),"auto");
    assert.equal(await p.innerText("#login button"),width===375?"로그인":"ログイン");
    await p.selectOption("#login .language","en");
    assert.equal(await p.innerText("#login button"),"Sign in");
    await p.selectOption("#login .language","zh");
    assert.equal(await p.innerText("#duration"),"8 小時");
    assert(!await p.isChecked("#remember"));
    if(width===375)await p.check("#remember");
    await p.fill("#user","test");await p.fill("#pwd","test");await p.click("#login button");
    if(width===375){await p.waitForSelector("#workspace");await p.reload();await p.waitForSelector("#workspace")}
    await p.waitForSelector(".empty .logo");
    assert.equal(await p.locator(".logo").count(),3);
    assert(await p.evaluate(()=>[...document.querySelectorAll(".logo")].every(el=>getComputedStyle(el).backgroundImage.includes("/mark.svg"))));
    await p.waitForFunction(()=>document.querySelector("#effort").title==="Qwen4");
    if(process.env.PLAN_CHAT_ONLY){
     await p.selectOption("#effort","low");
     await p.fill("#prompt","/");
     assert.equal(await p.locator("#planCommands button").count(),3);
     await p.press("#prompt","Escape");
     assert(!await p.isVisible("#planCommands"));
     await p.fill("#prompt","/han");
     await p.click("#planCommands button");
     assert.equal(await p.inputValue("#prompt"),"/handoff ");
     assert.equal(sent.length,0);
     await p.fill("#prompt","/pl");
     await p.selectOption("#modes","generate");
     assert(!await p.isVisible("#planCommands"));
     await p.selectOption("#modes","chat");
     await p.click("#planCommands button");
     await p.press("#prompt","Enter");
     await p.waitForFunction(()=>!document.getElementById("prompt").value);
     assert.equal(sent.length,1);
     assert.equal(sent[0].text.trim(),"/plans");
     assert(!("model" in sent[0]||"effort" in sent[0]));
     assert.equal(await p.inputValue("#model"),"Qwen4");
     await p.waitForSelector("#send:enabled");
     await p.fill("#prompt","/comp");
     await p.click("#planCommands button");
     assert.equal(await p.inputValue("#prompt"),"/compare ");
     await p.press("#prompt","Enter");
     await p.waitForFunction(()=>!document.getElementById("prompt").value);
     assert.equal(sent[1].text.trim(),"/compare");
     assert(!("model" in sent[1]||"effort" in sent[1]));
     await p.close();
     console.log(engine.name(),width,"計畫指令通過");
     continue;
    }
    assert.deepEqual(await p.locator("#effort option:enabled").evaluateAll(os=>os.map(o=>o.value)),["auto","none","low","high","xhigh"]);
    profile.group="local";profile.local_chat_enabled=false;profile.local_images_enabled=true;
    await p.click("#sync");await p.waitForSelector("#send:disabled");
    await p.fill("#prompt","保留草稿");assert(await p.isDisabled("#send"));
    await p.fill("#prompt","/plans");assert(await p.isEnabled("#send"));
    await p.fill("#prompt","保留草稿");await p.selectOption("#modes","generate");
    assert(await p.isEnabled("#send"));
    profile.local_images_installed=false;
    await p.click("#sync");await p.waitForSelector("#send:disabled");
    assert.equal(await p.textContent("#status"),"尚未設定生圖模型");
    profile.local_images_installed=true;
    profile.group="account";profile.local_images_enabled=false;
    await p.click("#sync");await p.waitForSelector("#send:disabled");
    await p.waitForFunction(()=>document.querySelector("#status").textContent.includes("本地圖片生成已關閉"));
    await p.selectOption("#modes","chat");assert(await p.isEnabled("#send"));
    assert.equal(await p.inputValue("#prompt"),"保留草稿");await p.fill("#prompt","");
    profile={model:"Inkling",efforts:["none","low","medium","high","xhigh"]};
    await p.click("#sync");await p.waitForFunction(()=>document.querySelector("#effort").title==="Inkling");
    assert.equal(await p.inputValue("#model"),"Inkling");
    await p.selectOption("#effort","medium");
    profile={model:"Qwen4",image_model:"qwen-image-2.1-turbo",efforts:["none","low","high","xhigh"]};
    await p.click("#sync");await p.waitForFunction(()=>document.querySelector("#effort").title==="Qwen4");
    assert.equal(await p.inputValue("#effort"),"auto");
    assert.equal(await p.inputValue("#model"),"Qwen4");
    assert.equal(await p.locator("#connected").count(),0);
    profile.models=[{name:"Inkling",efforts:["medium"]},{name:"Qwen4",efforts:profile.efforts}];
    profile.automatic_edit_model="qwen-image-edit-2511-uncensored";
    profile.image_models=["qwen-image-2.1-turbo","z-image-turbo","qwen-image-edit-2511-uncensored"];
    await p.click("#sync");await p.waitForSelector("#model:enabled");
    await p.selectOption("#model","Inkling");await p.selectOption("#effort","medium");
    await p.selectOption("#modes","generate");await p.selectOption("#model","z-image-turbo");
    await p.selectOption("#modes","chat");assert.equal(await p.inputValue("#model"),"Inkling");
    assert.equal(await p.inputValue("#effort"),"medium");
    await p.selectOption("#model","Qwen4");
    await p.selectOption("#modes","generate");assert.equal(await p.inputValue("#model"),"z-image-turbo");
    await p.selectOption("#model","qwen-image-2.1-turbo");
    await p.selectOption("#modes","chat");
    const language=p.locator("#chat header .language");
    assert.equal(await language.count(),1);
    assert.equal(await p.locator("#sidebar .language").count(),0);
    for(const lang of ["en","ja","ko","zh"]){
     await language.selectOption(lang);
     assert(await p.evaluate(()=>{
      const rect=id=>document.getElementById(id).getBoundingClientRect();
      const modes=rect("modes"),prompt=rect("prompt"),send=rect("send"),strength=rect("strength");
      return modes.top>=prompt.bottom+11&&Math.abs(modes.left-prompt.left)<2&&send.right<=prompt.right+1&&
       (modes.right<=strength.left||modes.bottom<=strength.top)&&!document.querySelector("#composer small");
     }));
     assert(await language.evaluate(el=>{
      const a=el.getBoundingClientRect(),b=document.querySelector("#sync").getBoundingClientRect();
      return a.right+5<=b.left&&b.right<=innerWidth&&Math.abs(a.top-b.top)<2&&el.nextElementSibling.id==="sync";
     }));
    }
    for(const mode of ["chat","generate","edit"]){
     await p.selectOption("#modes",mode==="chat"?"chat":"generate");
     assert.equal(await p.inputValue("#model"),mode==="chat"?"Qwen4":"qwen-image-2.1-turbo");
     assert(await p.isHidden("#file"));
     assert(await p.isVisible("#attach"));
     assert(await p.evaluate(()=>{
       const a=document.querySelector("#attach").getBoundingClientRect(),m=document.querySelector("#modes").getBoundingClientRect();
       return a.left>=m.right&&a.left-m.right<14&&Math.abs(a.top-m.top)<2;
     }));
     const paste=async(name,type,b64)=>p.evaluate(({name,type,b64})=>{
      const transfer=new DataTransfer();
      transfer.items.add(new File([Uint8Array.from(atob(b64),c=>c.charCodeAt(0))],name,{type}));
      const e=new Event("paste",{bubbles:true,cancelable:true});
      Object.defineProperty(e,"clipboardData",{value:transfer});
      return !document.querySelector("#prompt").dispatchEvent(e);
     },{name,type,b64});
     if(mode==="chat"){
      await p.selectOption("#effort","high");
      assert(await paste("報表.csv","text/csv","YSxiCjEsMg=="));
      assert.equal(await p.innerText("#filename"),"報表.csv");
     }
     if(mode==="generate"){
      assert.equal(await p.locator("#last").count(),0);
      assert.deepEqual(await p.locator("#resolution optgroup").evaluateAll(groups=>groups.map(g=>[g.label,g.children.length])),[["標準",7],["高解析",7]]);
      for(const group of await p.locator("#resolution optgroup").evaluateAll(gs=>gs.map(g=>[...g.children].map(o=>[o.value,o.textContent])))){
       const ratios=["1:1","4:3","3:2","16:9","3:4","2:3","9:16"];
       group.forEach(([value,label],i)=>{
        const [w,h]=value.split("x").map(Number),[a,b]=ratios[i].split(":").map(Number);
        assert.equal(w*b,h*a);
        assert.equal(label,[w===h?"正方形":w>h?"橫向":"直向",ratios[i],Math.max(w,h)].join(" · "));
       });
      }
      assert(await p.isVisible("#keepFace") && await p.isVisible("#keepPose"));
      assert(await p.evaluate(()=>{
        const [field,face,pose,send]=["prompt","keepFace","keepPose","send"].map(id=>document.getElementById(id).getBoundingClientRect());
        return field.bottom<face.top && face.right<pose.left && pose.right<send.left &&
          face.top===pose.top && pose.top>=send.top && pose.bottom<=send.bottom;
      }));
      await p.selectOption("#resolution","768x432");
      assert(await p.evaluate(()=>{
       const size=document.querySelector("#resolution").getBoundingClientRect(),prompt=document.querySelector("#prompt").getBoundingClientRect();
       return size.bottom<prompt.top&&Math.abs(prompt.right-size.right)<2;
      }));
     }
     if(mode==="edit"){
      await p.selectOption("#model","z-image-turbo");
      const photo={name:"tiny.png",mimeType:"image/png",buffer:Buffer.from("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=","base64")};
      const [chooser]=await Promise.all([p.waitForEvent("filechooser"),p.click("#attach")]);
      await chooser.setFiles(photo);
      await p.waitForSelector("#preview:visible");
      assert.equal(await p.inputValue("#model"),profile.automatic_edit_model);
      await p.selectOption("#model","qwen-image-2.1-turbo");
      await p.click("#clear");assert(await p.isHidden("#file"));assert(!await p.isVisible("#preview"));
      assert.equal(await p.inputValue("#model"),"z-image-turbo");
      assert(await paste(photo.name,photo.mimeType,photo.buffer.toString("base64")));await p.waitForSelector("#preview:visible");
      assert.equal(await p.inputValue("#model"),"qwen-image-2.1-turbo");
      await p.selectOption("#model",profile.automatic_edit_model);
      await p.selectOption("#resolution","720x1280");
      assert(!await p.isChecked("#keepFace")&&!await p.isChecked("#keepPose"));
      await p.check("#keepPose");assert(await p.isHidden("#markFace"));
      await p.check("#keepFace");await p.uncheck("#keepPose");
      await p.click("#markFace");await p.keyboard.press("ArrowRight");await p.click("#saveBox");
      assert.equal(await p.innerText("#markFace"),"已框選臉部");
      await p.selectOption("#resolution","512x512");
      assert.equal(await p.innerText("#markFace"),"框選臉部");
      await p.selectOption("#resolution","720x1280");
      await p.check("#keepPose");
      await p.click("#markFace");
      const canvas=await p.locator("#faceCanvas").boundingBox();
      await p.mouse.move(canvas.x+canvas.width*.2,canvas.y+canvas.height*.2);
      await p.mouse.down();
      await p.mouse.move(canvas.x+canvas.width*.7,canvas.y+canvas.height*.6);
      await p.mouse.up();
      await p.click("#saveBox");
      assert.equal(await p.innerText("#markFace"),"已框選臉部");
     }
     await p.fill("#prompt","測試");
     assert(await p.locator("#prompt").evaluate(el=>{
      const style=getComputedStyle(el);
      if(el.offsetHeight!==62||style.outlineWidth!=="0px")throw Error([el.rows,el.offsetHeight,style.lineHeight,style.outlineWidth,style.borderTopWidth].join(","));
      return el.rows===2&&style.borderTopWidth==="1px"&&style.outlineWidth==="0px"&&Math.abs(el.offsetHeight-2*parseFloat(style.lineHeight)-14)<=1;
     }));
     await p.dispatchEvent("#prompt","keydown",{key:"Enter",isComposing:true});
     assert.equal(sent.length,["chat","generate","edit"].indexOf(mode));
     await p.click("#send");
     if(mode==="chat"){
      await p.waitForFunction(()=>document.querySelector("#activity")?.textContent.includes("正在推理 · 2 s"));
      assert.equal(await p.textContent("#summary"),"即時進度 <b>測試</b>");
      assert.equal(await p.locator("#summary b").count(),0);
      await p.waitForFunction(()=>document.querySelector("#summary")?.textContent==="公開摘要");
      assert.equal(await p.locator("#pending>b").evaluate(el=>getComputedStyle(el).textAlign),"right");
      assert.equal(await p.innerText("#summary"),"公開摘要");
      assert((await p.innerText("#activity")).includes("system_pressure"));
      assert.equal(await p.evaluate(()=>getComputedStyle(document.querySelector("#activity"),"::before").animationName),"waiting");
      await p.click("#question button:nth-of-type(2)");
      await p.click("#question .primary");
     }
     await p.waitForFunction(()=>!document.querySelector("#send").disabled);
     assert.equal(sent.at(-1).mode,mode);
    }
    assert((await p.innerText("#messages")).includes("<b>純文字</b>"));
    assert.equal(await p.locator("#waiting").count(),0);
    const copies=p.locator("#messages article>.copyMessage");
    assert.equal(await copies.count(),3);
    assert(await copies.evaluateAll(buttons=>buttons.every(b=>{
     const r=b.getBoundingClientRect(),a=b.parentNode.getBoundingClientRect();
     return r.top>=a.bottom&&r.right<=a.right&&a.right-r.right<10;
    })));
    await p.evaluate(()=>{
     window.copied=[];
     Object.defineProperty(navigator,"clipboard",{configurable:true,value:{writeText:async text=>window.copied.push(text)}});
    });
    await copies.nth(1).locator("..").hover();
    await copies.nth(1).click();
    assert.equal(await copies.nth(1).getAttribute("data-state"),"done");
    const copied=await p.evaluate(()=>window.copied[0]);
    assert(copied.startsWith("<b>純文字</b>\n\n**狀態**")&&copied.endsWith("echo ok\n```"));
    await p.evaluate(()=>{
     Object.defineProperty(navigator,"clipboard",{value:undefined});
     document.execCommand=command=>{
      const input=document.activeElement;
      if(command!=="copy"||input.tagName!=="TEXTAREA")return false;
      window.copied.push(input.value.slice(input.selectionStart,input.selectionEnd));return true;
     };
    });
    await copies.first().locator("..").hover();
    await copies.first().click();
    await copies.last().locator("..").hover();
    await copies.last().click();
    assert.deepEqual(await p.evaluate(()=>window.copied.slice(1)),["測試",width===375?"未偵測到明顯改色。請指定要改色的部位，並試用指令編輯模型。":"圖片已經生成好了，點選縮圖就能查看原圖。"]);
    assert.equal(await p.locator(".copySource").count(),0);
    assert.equal(await p.locator("article.user>b").first().evaluate(el=>getComputedStyle(el).textAlign),"right");
    assert.notEqual(await p.locator("article.assistant>b").first().evaluate(el=>getComputedStyle(el).textAlign),"right");
    assert.equal(await p.innerText(".markdown strong"),"狀態");
    assert.equal(await p.innerText(".markdown li code"),"top");
    assert.equal(await p.locator(".markdown tr").count(),2);
    assert.equal(await p.locator(".markdown a").count(),0);
    assert.equal(await p.innerText(".markdown pre code"),"echo ok");
    unanswered=true;
    await p.evaluate(()=>refresh());
    await p.waitForFunction(()=>document.querySelector("#status").textContent.includes("尚未收到回覆"));
    assert.equal(await p.isDisabled("#send"),false);
    unanswered=false;
    await p.evaluate(()=>refresh());
    await p.waitForFunction(()=>document.querySelector("#status").textContent==="已與桌面同步");
    await p.selectOption("#modes","chat");
    assert.equal(await p.inputValue("#model"),"Qwen4");
    await p.selectOption("#modes","generate");
    assert.deepEqual(sent.map(q=>q.model),["Qwen4","qwen-image-2.1-turbo","qwen-image-edit-2511-uncensored"]);
    assert.equal(sent[0].file,"報表.csv");
    assert.equal(sent[0].data,"YSxiCjEsMg==");
    assert.equal(sent[0].effort,"high");
    assert.equal(sent[1].effort,undefined);
    assert.equal(await p.locator("select#modes option").count(),2);
    assert.equal(sent[1].size,"768x432");assert.equal(sent[2].size,"720x1280");
    assert(!sent[0].keepFace&&!sent[1].keepPose);
    assert(sent[2].keepFace&&sent[2].keepPose);
    assert(sent[2].faceBox.every((n,i)=>Math.abs(n-[2000,2000,7000,6000][i])<100));
    assert(sent[2].data);assert(!await p.isVisible("#preview"));
    assert.equal(await p.inputValue("#modes"),"generate");
    assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth&&document.querySelector("#send").getBoundingClientRect().top-document.querySelector("#prompt").getBoundingClientRect().bottom>=12));
    await p.waitForSelector(".thumbnail img");
    assert(!images.includes("image"));
    assert(!(await p.innerText("#messages")).includes("--seed"));
    assert.equal((await p.innerText("#messages")).includes("未偵測到明顯改色"),width===375);
    await p.click(".thumbnail");await p.waitForSelector("#viewer #full");
    assert.equal(images.at(-1),"image");await p.click("#closeImage");
    if(width<720)await p.click("#menu");
    await p.click(".options");
    assert.equal(await p.locator("dialog[open]").count(),0);
    assert(await p.evaluate(()=>{const box=document.querySelector("#manage").getBoundingClientRect();return box.left>=0&&box.right<=innerWidth&&box.bottom<=innerHeight}));
    await p.keyboard.press("ArrowDown");assert(await p.evaluate(()=>document.activeElement.id==="delete"));
    await p.keyboard.press("Escape");await p.waitForSelector("#actions",{state:"hidden"});
    await p.click(".options");await p.click("#rename");await p.fill("#name","新名稱");await p.click("#apply");
    await p.waitForSelector('[aria-label="管理對話 新名稱"]');
    await p.click(".options");await p.click("#delete");await p.click("#cancel");assert.equal(edits.length,1);
    await p.click(".options");await p.click("#delete");await p.click("#apply");
    await p.waitForSelector(".options",{state:"detached"});
    assert.deepEqual(edits[1],{op:"delete",thread:"abc",confirm:true});
    if(width<720)await p.click("#menu");
    assert.equal(await p.inputValue("#modes"),"generate");
    assert(await p.isChecked("#keepFace")&&await p.isChecked("#keepPose"));
    assert(await p.isHidden("#markFace"));
    assert.equal(await p.inputValue("#resolution"),"720x1280");
    assert.equal(await p.inputValue("#effort"),"high");
    if(remembered){
     await p.evaluate(()=>localStorage.setItem("aos.chat.test-user.size","768x1280"));
     await p.reload();await p.waitForSelector("#workspace");
     await p.waitForFunction(()=>document.querySelector("#effort").value==="high");
     assert.equal(await p.inputValue("#resolution"),"720x1280");assert.equal(await p.inputValue("#modes"),"generate");
     assert(!await p.isVisible("#preview"));
     if(width<720)await p.click("#menu");
    }
    await p.click("#logout");await p.waitForSelector("#login");assert(!remembered);
    await p.fill("#user","other");await p.fill("#pwd","test");await p.click("#login button");await p.waitForSelector("#workspace");
    assert.equal(await p.inputValue("#modes"),"chat");assert.equal(await p.inputValue("#resolution"),"512x512");
    assert.equal(await p.inputValue("#effort"),"auto");
    await p.close();
    console.log(engine.name(),width,"通過");
   }
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
