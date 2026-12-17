"use strict";
// 以橋接次數和實際 DOM 變動量驗證，避免在不同硬體上依賴固定毫秒數。
const {chromium,webkit}=require("playwright");
const fs=require("node:fs"), assert=require("node:assert/strict");
const read=f=>fs.readFileSync(f,"utf8");
const png="iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=";
async function check(browser,kind,batch=false,preload=false,far=false){
  const page=await browser.newPage({locale:"zh-TW",viewport:{width:1280,height:1100}});
  let release;
  const gate=new Promise(resolve=>release=resolve);
  const sheet=kind==="xlsx", slides=kind==="pptx", root=sheet?"apps/spreadsheet/":"apps/office/";
  const calls=[], errors=[];
  page.setDefaultTimeout(10000);
  page.on("pageerror",e=>errors.push(e.message));
  await page.exposeFunction("bridge",async raw=>{
    const [cmd,body="{}"]=raw.split("\n"), q=JSON.parse(body);
    if(cmd==="status")return JSON.stringify({preview_max_edge:far,docx:true,prefetch_blocks:far,docx_preview_only:batch,pptx:true,pptx_preview_only:batch,calc:true,pdf:true,python3:true});
    calls.push({cmd,q});
    if(sheet){
      if(q.filter_range){
        const {choices,query="",offset=0,criteria}=q.filter_range;
        const meta={revision:"r1",sheet:0};
        if(choices){
          const options=choices===1?[["北區",12],["南區",24],["AbC",20]]:[["截斷",1],["末筆",1]];
          const clipped=choices===2 && !query;
          return JSON.stringify({...meta,clipped,choices:clipped?options.slice(0,1):
            options.filter(([v])=>v.toLowerCase().includes(query.toLowerCase()))});
        }
        const matches=criteria.length?12:56;
        return JSON.stringify({...meta,headers:["區域","名稱"],matches,next_offset:offset+28<matches?offset+28:null,
          rows:Array.from({length:Math.min(28,matches-offset)},(_,i)=>({row:i+offset+2,cells:["北區","項目"]}))});
      }
      const cells=Array.from({length:24},()=>Array.from({length:12},()=>({input:"",display:""})));
      const value=q.edits?.[0]?.input || "1";
      cells[1][3]={input:"=A141",display:q.edits?.find(e=>e.row===141 && e.column===1)?.input || "0"};
      cells[0][2]={input:"不變",display:"不變"};
      cells[0][0]={input:value,display:value};
      cells[0][1]={input:"=A1*2",display:String(Number(value)*2)};
      const describeSheet=({row=1,column=1})=>({name:"test.xlsx",used_rows:57,used_columns:2,revision:"r1",sheet:q.sheet??0,
        sheets:[{name:"Sheet1",state:"visible"},{name:"Hidden",state:"hidden"},
          {name:"Private",state:"veryHidden"},{name:"Sheet4",state:"visible"}],row,column,
        cells:cells.map((line,i)=>i?line:[...line.slice(0,3),{input:String(row),display:String(row)},...line.slice(4)])});
      return JSON.stringify({...describeSheet(q),adjacent_pages:q.adjacent_pages?.map(describeSheet)});
    }
    if(q.outline){
      const offset=q.offset||0;
      const outline=Array.from({length:256},(_,i)=>({
        offset:offset+i,id:"body/"+(offset+i),level:i%3+1,text:"ＡＢＣ 章節 "+(offset+i)
      }));
      return JSON.stringify({outline,next_offset:offset<768?offset+256:null,revision:"r1"});
    }
    const parts=slides?(far?40:preload?4:batch?5:2):1;
    function describe(part){
      const blocks=Array.from({length:slides?1:24},(_,i)=>({id:"body/"+i,editable:true,text:"段落"+part+"-"+i}));
      const preview={page:part,pages:parts,png,width:1,height:1};
      const slide_geometry=slides && !batch && !preload ? {width:10000000,height:10000000,
        objects:Array.from({length:32},(_,i)=>({id:i+1,name:"物件"+i,x:100000+i*100000,y:100000,w:90000,h:90000}))}:undefined;
      return {slide_geometry,format:kind,name:"test."+kind,part,parts,offset:0,revision:"r1",blocks,preview};
    }
    if(far && !slides){
      const chunk=offset=>({part:1,parts:1,offset,next_offset:offset<96?offset+24:null,
        blocks:Array.from({length:24},(_,i)=>({id:"body/"+(offset+i+1),text:"段落"+(offset+i),editable:true}))});
      const offset=q.offset||0;
      const result={format:kind,name:"sample.docx",revision:"r1",...chunk(offset)};
      if(q.prefetch_blocks)result.block_batches=[24,48,72].map(n=>offset+n).filter(n=>n<=96).map(chunk);
      if(cmd==="open")result.preview={page:1,pages:4,png,width:1,height:1};
      return JSON.stringify(result);
    }
    const result=describe(q.part||1);
    if(preload && cmd==="open")result.preview_pages=[2,3,4].map(describe);
    if(batch && !slides){
      const preview=n=>({page:n,pages:7,png,width:1,height:1});
      if(q.preview_only)delete result.blocks;
      result.preview=preview(q.page||1);
      // 大型文件的段落資料不應隨每張 PDF 預覽複製進快取。
      for(const item of result.blocks?.slice(1) || []) item.text+="長".repeat(28000);
      if(q.preview_pages) result.preview_pages=q.preview_pages.filter(n=>n!==5).map(n=>({
        part:1,page:n,revision:result.revision,preview:preview(n)
      }));
    }else if(far && q.preview_pages){
      result.preview_pages=q.preview_pages.map(describe);
    }else if(batch && q.preview_pages){
      // 延遲縮圖，最後一張模擬回覆容量不足。
      await gate;
      result.preview_pages=q.preview_pages.filter(n=>n!==5).map(describe);
    }
    if(slides && q.preview_only){
      for(const item of [result,...result.preview_pages||[]]){
        delete item.blocks;
        delete item.offset;
      }
    }
    return JSON.stringify(result);
  });
  await page.setContent(read(root+"index.html").replace("<body>",'<body data-office-format="'+kind+'">')
    .replace("/* AGENTIC_OFFICE_CHROME */",read("apps/office-suite/ribbon.css"))
    .replace("<!-- AGENTIC_OFFICE_FIND -->",read("apps/office-suite/find.html")));
  await page.evaluate(()=>window.webkit={messageHandlers:{documentEditor:{postMessage:m=>window.bridge(m)}}});
  await page.addScriptTag({content:read(root+(sheet?"sheet":"office")+".bundle.js")});
  const click=id=>page.evaluate(id=>document.getElementById(id).click(),id);
  if(sheet){
    await page.waitForSelector("#rows td");
    const metrics=await page.evaluate(()=>{
      const grid=document.querySelector("#grid");
      const selected=()=>grid.querySelectorAll("td[aria-selected=true]").length;
      const changes=new MutationObserver(()=>{});
      changes.observe(grid,{subtree:true,attributes:true,attributeFilter:["aria-selected"]});
      const press=(key,shiftKey=true,ctrlKey=false)=>grid.querySelector("td[tabindex='0']")
        .dispatchEvent(new KeyboardEvent("keydown",{key,shiftKey,ctrlKey,bubbles:true,cancelable:true}));
      const start=performance.now();
      for(let n=0;n<11;n++)press("ArrowRight");
      for(let n=0;n<23;n++)press("ArrowDown");
      const duration=performance.now()-start;
      const writes=changes.takeRecords().length;
      changes.disconnect();
      const counts=[selected()];
      press("ArrowLeft");
      counts.push(selected());
      press("Escape",false);
      counts.push(selected());
      press("a",false,true);
      counts.push(selected());
      press("Escape",false);
      grid.querySelector("td").click();
      counts.push(selected());
      return {writes,counts,duration};
    });
    assert.deepEqual(metrics.counts,[288,264,1,288,1]);
    assert.equal(metrics.writes,287);
    console.log("試算表擴選 288 格，選取屬性寫入次數及毫秒",metrics.writes,metrics.duration);
    await page.evaluate(()=>{
      window.rowChanges=0;
      new MutationObserver(records=>{
        for(const record of records)window.rowChanges+=record.removedNodes.length;
      }).observe(document.querySelector("#rows"),{childList:true});
    });
    await page.evaluate(()=>window.other=document.querySelectorAll("#rows td")[2].firstChild);
    await page.fill("#input","8");
    await page.press("#input","Enter");
    await page.waitForFunction(()=>document.querySelectorAll("#rows td")[1].textContent==="16" && !document.querySelector("#input").readOnly);
    assert(await page.evaluate(()=>window.other && window.other===document.querySelectorAll("#rows td")[2].firstChild));
    const before=calls.length;
    await page.press("#input","Enter");
    await page.waitForTimeout(300);
    assert.equal(calls.length,before);
    const turn=async (row,direction="down")=>{
      await click(direction);
      await page.waitForFunction(row=>document.querySelectorAll("#rows td")[3].textContent===String(row)
        && !document.querySelector("#input").readOnly,row);
    };
    for(const row of [29,57,85,113]) await turn(row);
    assert.equal(calls.length,before+1);
    assert.deepEqual(calls.at(-1).q.adjacent_pages.map(p=>p.row),[57,85,113]);
    const loaded=calls.length;
    for(const row of [85,57,29]) await turn(row,"up");
    for(const row of [57,85,113]) await turn(row);
    const replacedRows=await page.evaluate(()=>window.rowChanges);
    assert.equal(replacedRows,0);
    console.log("試算表十次翻頁替換資料列數",replacedRows);
    console.log("往返六次新增橋接",calls.length-loaded);
    assert.equal(calls.length,loaded);
    await turn(141);
    await page.fill("#input","9");
    await turn(169);
    assert.equal(calls.at(-1).q.row,169);
    assert(calls.at(-1).q.edits.some(e=>e.input==="9"));
    await turn(141,"up");
    assert.equal(calls.at(-1).q.row,141);
    assert(calls.at(-1).q.adjacent_pages.some(p=>p.row===113));
    await turn(113,"up");
    assert.equal(await page.evaluate(()=>document.querySelectorAll("#rows td")[15].textContent),"9");
    await page.locator("#rows td").first().click();
    const switchTab=async (key,index)=>{
      await page.keyboard.press(key);
      await page.waitForFunction(index=>document.querySelector("#sheet").value===String(index) &&
        !document.querySelector("#open").disabled,index);
    };
    await switchTab("Control+PageDown",3);
    const end=calls.length;
    await switchTab("Control+PageDown",3);
    assert.equal(calls.length,end);
    await switchTab("Control+PageUp",0);
    assert.equal(await page.locator("#sheet-tabs button").count(),2);
    assert(!calls.some(({q})=>q.sheet===1 || q.sheet===2));
    console.log("跳過隱藏工作表與末端停止通過");
    assert(calls.at(-1).q.edits.some(e=>e.input==="9"));
    const start=calls.length;
    await click("range-filter");
    const waitRow=n=>page.waitForFunction(n=>document.querySelector("#filter-scroll tbody th")?.textContent===String(n),n);
    await waitRow(2);
    for(const id of ["filter-next","filter-prev","filter-next","filter-prev"]){
      await click(id);
      await waitRow(id==="filter-next"?30:2);
    }
    await click("filter-col-1");
    const labels=n=>page.waitForFunction(n=>document.querySelectorAll("#filter-values label").length===n,n);
    await labels(3);
    await page.evaluate(()=>window.firstChoice=document.querySelector("#filter-values input"));
    for(const term of ["北","abc","南"]){
      await page.fill("#filter-search",term);
      await page.waitForFunction(q=>document.querySelectorAll("#filter-values label").length===1 &&
        document.querySelector("#filter-values span").textContent.toLowerCase().includes(q),term);
      await page.fill("#filter-search","");
      await labels(3);
    }
    assert(await page.evaluate(()=>window.firstChoice===document.querySelector("#filter-values input")));
    const reads=calls.length-start;
    console.log("篩選五頁與六次搜尋，含選項讀取",reads);
    await page.click("#filter-values input");
    await click("filter-apply");
    await page.waitForFunction(()=>document.querySelectorAll("#filter-scroll tbody tr").length===12);
    await click("filter-col-2");
    await labels(1);
    await page.fill("#filter-search","末");
    await page.waitForFunction(()=>document.querySelector("#filter-values span")?.textContent==="末筆");
    assert.equal(calls.at(-1).q.filter_range.query,"末");
    assert.equal(reads,3);
    const reopened=calls.length;
    await page.evaluate(()=>{
      document.querySelector("#filter-menu").close();
      document.querySelector("#filter-panel").close();
      document.querySelector("#range-filter").click();
    });
    await waitRow(2);
    assert.equal(calls.length,reopened+1);
    assert.equal(await page.locator("#filter-scroll tbody tr").count(),28);
  }else{
    await page.click("#open");
    await page.waitForSelector("#text:not([readonly])");
    if(far && !slides){
      const turn=async (n,id)=>{
        await click(id);
        await page.waitForFunction(n=>document.querySelector("#text").value==="段落"+n,n);
      };
      for(const n of [24,48,72,96])await turn(n,"next-block");
      for(const n of [72,48,24,0])await turn(n,"prev-block");
      assert.equal(calls.length,2);
      assert.equal(calls[1].q.prefetch_blocks,true);
      await page.fill("#text","改寫第一段");
      await turn(24,"next-block");
      assert.equal(calls.length,3);
      assert.equal(calls[2].q.edits[0].text,"改寫第一段");
      console.log("Word 八次段落切換只追加一次讀取，編輯後重新取得草稿");
    }else if(batch && !slides){
      await page.evaluate(()=>{
        const text=document.querySelector("#text");
        text.setSelectionRange(1,4,"backward");
        window.replaced=0;
        new MutationObserver(list=>{
          for(const change of list)window.replaced+=change.removedNodes.length;
        }).observe(document.querySelector("#block"),{childList:true});
      });
      const turn=async(n,id)=>{
        await click(id);
        await page.waitForFunction(n=>document.querySelector("#page-number").textContent===n+" / 7",n);
        assert.equal(await page.inputValue("#text"),"段落1-0");
      };
      for(const n of [2,3,4,5,6,7])await turn(n,"next-page");
      for(const n of [6,5,4,3,2,1])await turn(n,"prev-page");
      const metrics=await page.evaluate(()=>{
        const text=document.querySelector("#text");
        return [window.replaced,text.selectionStart,text.selectionEnd,text.selectionDirection];
      });
      console.log("DOCX 往返 12 頁，含開啟共呼叫",calls.length,"次，移除選項",metrics[0],"個");
      assert.deepEqual(metrics,[0,1,4,"backward"]);
      assert.deepEqual(calls.map(c=>c.q.page),[undefined,2,5]);
      assert(calls.slice(1).every(c=>c.q.preview_only));
      assert.deepEqual(calls[1].q.preview_pages,[3,4,5]);
      await page.fill("#text","新草稿");
      await click("preview");
      await page.waitForFunction(()=>!document.querySelector("#text").readOnly);
      assert(calls.at(-1).q.edits.some(e=>e.text==="新草稿"));
      assert.equal(await page.inputValue("#text"),"新草稿");
      assert.equal(await page.evaluate(()=>window.replaced),0);
    }else if(far){
      const target="#slide-list button[value='30']";
      await page.evaluate(sel=>document.querySelector(sel).scrollIntoView({block:"center"}),target);
      await page.waitForSelector(target+" img",{state:"attached"});
      const batch=calls.find(({q})=>q.page===30 || q.preview_pages?.includes(30));
      assert.equal(batch.q.preview_max_edge,256);
      assert.equal(batch.q.preview_only,true);
      await page.click(target);
      await page.waitForFunction(()=>document.querySelector("#text").value==="段落30-0");
      assert(calls.some(({q})=>q.part===30 && !q.preview_max_edge && !q.preview_only));
      const editCalls=()=>calls.filter(({cmd,q})=>cmd==="page" && !q.preview_max_edge && !q.preview_only);
      assert.deepEqual(editCalls().find(({q})=>q.part===30).q.preview_pages,[31,32,33]);
      const turn=async (n,id)=>{
        await click(id);
        await page.waitForFunction(n=>document.querySelector("#text").value==="段落"+n+"-0",n);
      };
      const count=editCalls().length;
      // 捲動瀏覽遠頁縮圖後，預讀的完整頁仍應可立即編輯。
      for(const n of [8,18,38]){
        const sel="#slide-list button[value='"+n+"']";
        await page.evaluate(sel=>document.querySelector(sel).scrollIntoView({block:"center"}),sel);
        await page.waitForSelector(sel+" img",{state:"attached"});
      }
      for(const n of [31,32,33])await turn(n,"next-slide");
      assert.equal(editCalls().length,count);
      await page.evaluate(()=>document.getElementById("slide-target").value=18);
      await turn(18,"slide-jump");
      assert.deepEqual(editCalls().find(({q})=>q.part===18).q.preview_pages,[17,16,15]);
      const reverseCount=editCalls().length;
      for(const n of [17,16,15])await turn(n,"prev-slide");
      assert.equal(editCalls().length,reverseCount);
      console.log("簡報遠頁縮圖、正反向各四張編輯僅各讀取一次");
    }else if(preload){
      await page.waitForSelector("#slide-list button[value='2'] img",{state:"attached"});
      assert.equal(await page.textContent("#slide-list button[value='2'] small"),"段落2-0");
      for(const n of [2,3,4,3,2,1]){
        await click(n>Number(await page.inputValue("#slide-target"))?"next-slide":"prev-slide");
        await page.waitForFunction(n=>document.querySelector("#text").value==="段落"+n+"-0",n);
      }
      assert.equal(calls.length,1);
      await page.fill("#text","新標題");
      await click("next-slide");
      await page.waitForFunction(()=>document.querySelector("#text").value==="段落2-0");
      assert(calls[1].q.edits.some(e=>e.text==="新標題"));
      console.log("簡報首次預讀、標題、六次切換與草稿失效通過");
    }else if(batch){
      try{
        await page.waitForTimeout(750);
        assert.deepEqual(calls[1]?.q.preview_pages,[3,4,5]);
        await page.evaluate(()=>document.getElementById("slide-target").value=3);
        await click("slide-jump");
      }finally{release();}
      await page.waitForFunction(()=>document.querySelector("#text").value==="段落3-0");
      for(const n of [4,5]){
        await click("next-slide");
        await page.waitForFunction(n=>document.querySelector("#text").value==="段落"+n+"-0",n);
      }
      assert.deepEqual(calls.map(v=>v.q.part),[undefined,2,5]);
      await page.fill("#text","放映草稿");
      await page.keyboard.press("F5");
      const shown=n=>page.waitForFunction(n=>document.querySelector("#slide-show output")?.textContent===n+" / 5",n);
      await shown(1);
      const start=calls.length;
      assert(calls.at(-1).q.preview_only);
      assert.deepEqual(calls.at(-1).q.preview_pages,[2]);
      await page.keyboard.press("ArrowRight");
      await shown(2);
      assert.equal(calls.length,start);
      await page.keyboard.press("Escape");
      await page.waitForSelector("#slide-show",{state:"detached"});
      await page.evaluate(()=>document.getElementById("slide-target").value=2);
      await click("slide-jump");
      await page.waitForFunction(()=>document.querySelector("#text").value==="段落2-0");
      assert(calls.slice(start).some(v=>!v.q.preview_only && v.q.part===2));
    }else if(slides){
      await page.waitForSelector("#slide-list button:nth-child(2) img",{state:"attached"});
      assert.equal(calls.length,2);
      for(const id of ["next-slide","prev-slide","next-slide"]){
        await click(id);
        await page.waitForFunction(n=>document.querySelector("#text").value==="段落"+n+"-0",id==="next-slide"?2:1);
      }
      assert.equal(calls.length,2);
      await click("preview");
      await page.waitForFunction(()=>!document.querySelector("#text").readOnly);
      assert.equal(calls.length,3);
      await page.fill("#text","修改後");
      await click("prev-slide");
      await page.waitForFunction(()=>document.querySelector("#text").value==="段落1-0");
      assert(calls[3].q.edits.some(e=>e.text==="修改後"));
      const count=calls.length;
      const writes=await page.evaluate(async()=>{
        const layer=document.querySelector("#slide-objects"),items=[...layer.querySelectorAll("button")];
        const first=items[0], frame=()=>new Promise(resolve=>requestAnimationFrame(resolve));
        const event=(x,ctrlKey=false)=>({button:0,isPrimary:true,pointerId:1,clientX:x,clientY:10,
          target:first,ctrlKey,preventDefault(){}});
        first.setPointerCapture=()=>{};
        const width=first.style.width;
        first.onpointerdown({...event(0),target:first.querySelector("span")});
        first.onpointermove(event(20));
        await frame();
        if(first.style.width===width)throw Error("未更新縮放");
        first.onlostpointercapture();
        if(first.style.width!==width)throw Error("未復原縮放");
        first.onpointerdown(event(0));
        first.onpointermove(event(10));
        await frame();
        if(!first.style.transform)throw Error("單一物件未移動");
        first.onpointermove(event(20));
        first.onkeydown({key:"Escape"});
        await frame();
        if(first.style.transform)throw Error("取消後仍有位移");
        for(const b of items){
          b.setPointerCapture=()=>{};
          b.onpointerdown(event(0,true));
        }
        if(layer.querySelectorAll(".object-selected").length!==32)throw Error("多選失敗");
        first.onpointerdown(event(0));
        let writes=0;
        const changes=new MutationObserver(rows=>writes+=rows.length);
        changes.observe(layer,{subtree:true,attributes:true,attributeFilter:["style"]});
        const original=first.getBoundingClientRect().x;
        for(let i=1;i<=120;i++)first.onpointermove(event(i));
        await frame();
        writes+=changes.takeRecords().length;
        changes.disconnect();
        if(first.getBoundingClientRect().x<=original)throw Error("未更新拖曳預覽");
        first.onpointermove(event(80));
        first.onlostpointercapture();
        await frame();
        if(Math.abs(first.getBoundingClientRect().x-original)>0.1)throw Error("取消後位置錯誤");
        first.onpointerdown(event(0));
        first.onpointermove(event(15));
        first.onpointermove(event(30));
        const expected=Math.min(6710000,Math.round(300000000/layer.getBoundingClientRect().width));
        first.onpointerup(event(30));
        return {writes,expected};
      });
      await page.waitForFunction(()=>!document.querySelector("#open").disabled);
      assert.equal(calls.length,count+1);
      const rects=calls[count].q.slide_objects;
      assert.equal(rects.length,32);
      assert(rects.every(r=>r.x===100000*r.id+writes.expected));
      console.log("32 個物件連續移動 120 次，樣式變更",writes.writes);
      assert(writes.writes<=64);
    }else{
      await click("word-navigation");
      for(let part=1;part<=4;part++){
        if(part>1) await click("outline-more");
        await page.waitForFunction(n=>document.querySelectorAll("#outline-list button").length===n,part*256);
      }
      const reads=calls.length;
      const metrics=await page.evaluate(()=>{
        const list=document.querySelector("#outline-list"),input=document.querySelector("#outline-filter");
        const observer=new MutationObserver(()=>{});
        observer.observe(list,{subtree:true,childList:true,attributes:true});
        const counts=[];
        for(const query of ["a","ab","abc","abc 章節","abc 章節 10","abc 章節 1023",""]){
          input.value=query;
          input.dispatchEvent(new Event("input"));
          counts.push(list.querySelectorAll("button:not([hidden])").length);
        }
        const records=observer.takeRecords();
        observer.disconnect();
        return {counts,text:records.filter(r=>r.type==="childList").length,
          current:records.filter(r=>r.attributeName==="aria-current").length};
      });
      console.log("1024 個標題，七次搜尋",metrics);
      assert.deepEqual(metrics.counts,[1024,1024,1024,1024,35,1,1024]);
      assert.equal(metrics.text,0);
      assert.equal(metrics.current,0);
      assert.equal(calls.length,reads);
      await click("outline-close");
      await page.fill("#text","A");
      await page.evaluate(()=>window.other=document.querySelector("#slide-draft button:last-child"));
      await page.fill("#text","中文輸入");
      assert(await page.evaluate(()=>window.other && window.other===document.querySelector("#slide-draft button:last-child")));
      assert.equal(await page.textContent("#slide-draft button:first-child"),"中文輸入");
      assert.equal(calls.length,reads);
    }
  }
  assert.deepEqual(errors,[]);
  console.log(kind,"橋接與重繪檢查通過",calls.length);
  await page.close();
}
(async()=>{
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit && process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
    try{for(const kind of ["docx","pptx","xlsx"]) await check(browser,kind);await check(browser,"pptx",true);await check(browser,"docx",true);await check(browser,"pptx",false,true);await check(browser,"pptx",true,true,true);await check(browser,"docx",false,false,true);}
    finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
