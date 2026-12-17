"use strict";
// 以實際簡報讀取預覽，再由 MCP 寫回最後一組變更並重開。
const {chromium,webkit}=require("playwright");
const assert=require("node:assert/strict");
const {execFileSync}=require("node:child_process");
const {readFileSync}=require("node:fs");
const cli=process.argv[2];
const read=p=>readFileSync(p,"utf8");
const run=(args,input)=>execFileSync(cli,args,{input,encoding:"utf8",timeout:35000,maxBuffer:8388608});
const office=(args,q)=>JSON.parse(run(["--office",...args,"--stdin"],JSON.stringify(q)));
async function check(engine){
  const path="/tmp/group-"+require("node:crypto").randomUUID()+".pptx";
  const shapes=[[900000,1500000,600000,400000],[2100000,2500000,800000,600000],[7000000,5100000,1000000,500000]]
    .map(([x,y,w,h],i)=>({part:1,id:i+100,x,y,w,h,insert_shape:"rect",fill:"#208c8a"}));
  office(["save","pptx",path],{slide_objects:shapes});
  const browser=await engine.launch();
  try{
    const page=await browser.newPage({locale:"zh-TW",viewport:{width:1280,height:850}});
    const errors=[];
    page.on("pageerror",e=>{errors.push(e.message);console.error(e.message);});
    let last,geometry,fail=false,lock=false;
    await page.exposeFunction("bridge",raw=>{
      const [cmd,body="{}"]=raw.split("\n");
      if(cmd==="status")return JSON.stringify({pptx:true,docx:true});
      const q=JSON.parse(body);
      if(fail && q.slide_objects){fail=false;return JSON.stringify({error:"預覽失敗"});}
      const result=office(["read",path],{...q,preview:true});
      if(lock) result.slide_geometry.objects.find(o=>o.id===100).lockAspect=true;
      return JSON.stringify(result);
    });
    await page.setContent(read("apps/office/index.html").replace("<body>",'<body data-office-format="pptx">')
      .replace("/* AGENTIC_OFFICE_CHROME */",read("apps/office-suite/ribbon.css"))
      .replace("<!-- AGENTIC_OFFICE_FIND -->",read("apps/office-suite/find.html")));
    await page.addStyleTag({content:read("linux/webview/controls.css")});
    await page.evaluate(()=>window.webkit={messageHandlers:{documentEditor:{postMessage:raw=>window.bridge(raw)}}});
    // 復原可直接命中預覽快取。讀取畫面實際使用的物件和草稿，不能依賴最後一次主機請求。
    const source=["apps/office-suite/edit-history.js","apps/office/office.js",
      "apps/office-suite/ribbon.js","apps/office-suite/find.js"].map(read).join("\n");
    await page.addScriptTag({content:"(()=>{\n"+source+
      "\nwindow.snapshot=()=>[view.slide_geometry,JSON.parse(payload({}))];window.clearReads=resetPageReads;})();"});
    await page.addScriptTag({content:read("linux/webview/controls.js")});
    await page.click("#open");
    const shape=n=>page.locator('#slide-objects [data-object="'+n+'"]');
    await shape(102).waitFor();
    await page.click("#object-tab");
    await shape(100).click();
    assert(await page.isHidden("#object-grid-gap"));
    await shape(101).click({modifiers:["Control"]});
    assert(await page.isDisabled("#object-distribute-x"));
    await shape(102).click({modifiers:["Meta"]});
    const selected=()=>page.locator("#slide-objects .object-selected").count();
    assert.equal(await selected(),3);
    assert(await page.isDisabled("#object-w"));
    const settled=async()=>{
      await page.waitForSelector("#open:enabled",{state:"attached"});
      [geometry,last]=await page.evaluate(()=>window.snapshot());
      last.slide_objects??=[];
    };
    const act=async (name,count=3)=>{
      await page.click("#"+name);
      await settled();
      assert.equal(await selected(),count);
    };
    fail=true;
    await act("object-top");
    assert(!fail && await page.isDisabled("#undo"));
    const coords=g=>g.objects.filter(o=>o.id>=100).map(o=>[o.x,o.y,o.w,o.h]);
    const original=coords(geometry);
    const grid={part:1,ids:[100,101,102],columns:2};
    const reqGrid={part:1,revision:office(["read",path],{part:1}).revision,slide_grid:grid};
    for(const axis of ["x","y"]){
      const preview=office(["read",path],{part:1,revision:reqGrid.revision,
        slide_spread:{part:1,ids:[102,100,101],axis}}).slide_geometry;
      const index=axis==="x"?0:1;
      const extent=index?preview.height:preview.width;
      const expected=coords(preview);
      const gaps=[];
      let end=0;
      for(const [i,r] of expected.entries()){
        gaps.push(r[index]-end);
        end=r[index]+r[index+2];
        assert.deepEqual(r.filter((_,k)=>k!==index),original[i].filter((_,k)=>k!==index));
      }
      gaps.push(extent-end);
      assert(Math.min(...gaps)>=0 && Math.max(...gaps)-Math.min(...gaps)<=1);
      await page.selectOption("#object-match","spread-"+axis);
      await settled();
      assert.deepEqual(coords(geometry),expected);
      await act("undo");
      assert.deepEqual(coords(geometry),original);
    }
    for(const anchor of ["top-left","top-right","bottom-left","bottom-right"]){
      const aligned=office(["read",path],{part:1,revision:reqGrid.revision,
        slide_align:{part:1,ids:[102,100,101],anchor}}).slide_geometry;
      const dx=anchor.endsWith("left")?-900000:aligned.width-8000000;
      const dy=anchor.startsWith("top")?-1500000:aligned.height-5600000;
      const expected=original.map(([x,y,w,h])=>[x+dx,y+dy,w,h]);
      assert.deepEqual(coords(aligned),expected);
      await page.selectOption("#object-match","slide-"+anchor);
      await settled();
      assert.equal(await selected(),3);
      assert.deepEqual(coords(geometry),expected);
      await act("undo");
      assert.deepEqual(coords(geometry),original);
    }
    for(const axis of ["x","y","both"]){
      const centered=office(["read",path],{part:1,revision:reqGrid.revision,
        slide_center:{part:1,ids:[102,100,101],axis}}).slide_geometry;
      const dx=axis==="y"?0:Math.round((centered.width-8900000)/2);
      const dy=axis==="x"?0:Math.round((centered.height-7100000)/2);
      const group=original.map(([x,y,w,h])=>[x+dx,y+dy,w,h]);
      assert.deepEqual(coords(centered),group);
      await page.selectOption("#object-match",{x:"slide-horizontal",y:"slide-vertical",both:"slide-center"}[axis]);
      await settled();
      assert.equal(await selected(),3);
      assert.deepEqual(coords(geometry),group);
      await act("undo");
      assert.deepEqual(coords(geometry),original);
      const mirrored=office(["read",path],{part:1,revision:reqGrid.revision,
        slide_mirror:{part:1,ids:[102,100,101],axis}});
      const expected=original.map(([x,y,w,h])=>[
        axis==="y"?x:8900000-x-w,axis==="x"?y:7100000-y-h,w,h]);
      assert.deepEqual(coords(mirrored.slide_geometry),expected);
      await page.selectOption("#object-match","mirror-"+axis);
      await settled();
      assert.equal(await selected(),3);
      assert.deepEqual(coords(geometry),expected);
      await act("undo");
      assert.deepEqual(coords(geometry),original);
    }
    const preview=office(["read",path],reqGrid);
    const expectedGrid=[[1100000,1600000,600000,400000],[7200000,1500000,800000,600000],[900000,5100000,1000000,500000]];
    assert.deepEqual(coords(preview.slide_geometry),expectedGrid);
    const arrangeGrid=async columns=>{
      await page.selectOption("#object-match","grid-"+columns);
      await settled();
      assert.equal(await selected(),3);
    };
    await arrangeGrid(2);
    assert.deepEqual(coords(geometry),expectedGrid);
    await act("undo");
    assert.deepEqual(coords(geometry),original);
    await act("redo");
    assert.deepEqual(coords(geometry),expectedGrid);
    await act("undo");
    for(const columns of [1,3]){
      await arrangeGrid(columns);
      const cliGrid=office(["read",path],{...reqGrid,slide_grid:{...grid,columns}});
      assert.deepEqual(coords(geometry),coords(cliGrid.slide_geometry));
      await act("undo");
    }
    const gap=page.locator("#object-grid-gap");
    assert(await gap.isVisible());
    for(const value of ["-1","1000"]){
      await gap.fill(value);
      await arrangeGrid(2);
      assert(await page.isDisabled("#undo"));
      assert.deepEqual(coords(geometry),original);
    }
    for(const value of ["0","2.5"]){
      await gap.fill(value);
      await arrangeGrid(2);
      const gap_emu=Number(value)*36000;
      const cliGrid=office(["read",path],{...reqGrid,slide_grid:{...grid,gap_emu}});
      const rows=coords(geometry);
      assert.deepEqual(rows,coords(cliGrid.slide_geometry));
      assert.equal(rows[1][0]-rows[2][0]-rows[2][2],gap_emu);
      assert.equal(rows[2][1]-rows[1][1]-rows[1][3],gap_emu);
      await act("undo");
      assert.deepEqual(coords(geometry),original);
    }
    await act("object-grid-split");
    const rowGap=page.locator("#object-grid-row-gap");
    assert.equal(await rowGap.inputValue(),"2.5");
    await gap.fill("1.25");
    await rowGap.fill("-1");
    await arrangeGrid(2);
    assert(await page.isDisabled("#undo"));
    await rowGap.fill("3.5");
    await arrangeGrid(2);
    const independent=office(["read",path],{...reqGrid,slide_grid:{...grid,column_gap_emu:45000,row_gap_emu:126000}});
    assert.deepEqual(coords(geometry),coords(independent.slide_geometry));
    await act("undo");
    assert.deepEqual(coords(geometry),original);
    await act("object-grid-split");
    assert(await rowGap.isHidden());
    await gap.fill("");
    await act("object-distribute-x");
    const item=id=>last.slide_objects.find(r=>r.id===id);
    assert.equal(item(101).x,3850000);
    await act("object-distribute-y");
    assert.equal(item(101).y,3200000);
    await act("object-left");
    assert.equal(item(101).x,900000);
    assert.equal(item(102).x,900000);
    await act("undo");
    assert.equal(item(101).x,3850000);
    assert.equal(item(101).y,3200000);
    await act("redo");
    assert.equal(item(102).x,900000);
    const box=await shape(101).boundingBox();
    await page.mouse.move(box.x+10,box.y+10);
    await page.mouse.down();
    await page.mouse.move(box.x-210,box.y+10,{steps:5});
    await page.mouse.up();
    await settled();
    assert.deepEqual([100,101,102].map(id=>item(id).x),[0,0,0]);
    await page.keyboard.press("ArrowRight");
    await settled();
    assert.deepEqual([100,101,102].map(id=>item(id).x),[36000,36000,36000]);
    await act("undo");
    await act("undo");
    assert.equal(item(102).x,900000);
    await page.click("#object-multi");
    assert.equal(await selected(),1);
    await page.click("#object-multi");
    await page.selectOption("#object-picker","100");
    assert.equal(await selected(),2);
    await page.click("#object-multi");
    await page.selectOption("#object-picker","102");
    assert(await page.isHidden("#object-match"));
    await page.click("#object-multi");
    await page.selectOption("#object-picker","100");
    await page.selectOption("#object-match","swap");
    await settled();
    assert.deepEqual([item(102).y,item(100).y,item(100).w],[1500000,5100000,600000]);
    await act("undo",2);
    assert.equal(item(100),undefined);
    await page.selectOption("#object-picker","101");
    const match=async key=>{
      await page.selectOption("#object-match",key);
      await settled();
      assert.equal(await selected(),3);
      assert.equal(await page.inputValue("#object-match"),"");
    };
    await match("w");
    assert.deepEqual([item(100).w,item(101).w,item(100).h],[1000000,1000000,400000]);
    await match("h");
    assert.deepEqual([item(100).h,item(101).h],[500000,500000]);
    await act("undo");
    assert.equal(item(101).h,600000);
    await act("undo");
    assert.equal(item(100),undefined);
    assert.equal(item(101).w,800000);
    lock=true;
    await page.evaluate(()=>window.clearReads());
    await act("redo");
    await act("undo");
    const previous=last;
    await match("both");
    assert.deepEqual(last,previous);
    lock=false;
    await page.evaluate(()=>window.clearReads());
    await match("w");
    assert.equal(item(100).h,666667);
    await act("undo");
    await match("both");
    await match("swap");
    assert.deepEqual([102,100,101].map(id=>item(id).y),[1500000,3200000,5100000]);
    const {width,height}=geometry;
    const cx=Math.round((width-1000000)/2),cy=Math.round((height-4100000)/2);
    const checkGroup=(x,y)=>assert.deepEqual([100,101,102].map(id=>[item(id).x,item(id).y]),
      [[x,y+1700000],[x,y+3600000],[x,y]]);
    await match("slide-right");
    checkGroup(width-1000000,1500000);
    await match("slide-top");
    checkGroup(width-1000000,0);
    await match("slide-left");
    checkGroup(0,0);
    await match("slide-bottom");
    checkGroup(0,height-4100000);
    await match("slide-horizontal");
    checkGroup(cx,height-4100000);
    await match("slide-vertical");
    checkGroup(cx,cy);
    await match("slide-left");
    await match("slide-top");
    await match("slide-center");
    checkGroup(cx,cy);
    await act("undo");
    checkGroup(0,0);
    await act("redo");
    checkGroup(cx,cy);
    const req={revision:last.revision,slide_objects:last.slide_objects};
    const data=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},
      {id:2,method:"tools/call",params:{name:"office_update",arguments:{path,request:JSON.stringify(req)}}}]
      .map(row=>JSON.stringify({jsonrpc:"2.0",...row})).join("\n")+"\n";
    const reply=JSON.parse(run(["--mcp","--allow","office_update"],data).trim().split("\n").at(-1));
    assert(reply.result.structuredContent?.saved,JSON.stringify(reply));
    const objects=office(["read",path],{part:1}).slide_geometry.objects.filter(o=>o.id>=100);
    assert.deepEqual(objects.map(o=>[o.x,o.y,o.w,o.h]),shapes.map((s,i)=>[cx,cy+[1700000,3600000,0][i],1000000,500000]));
    const fresh=office(["read",path],{part:1});
    const reverse={...grid,ids:[102,101,100],gap_emu:90000};
    const request={revision:fresh.revision,part:1,slide_grid:reverse};
    const next=office(["read",path],request);
    const mcpGrid=data.split("\n").filter(Boolean).map(s=>JSON.parse(s));
    mcpGrid[2].params.arguments.request=JSON.stringify(request);
    const updated=JSON.parse(run(["--mcp","--allow","office_update"],mcpGrid.map(m=>JSON.stringify(m)).join("\n")+"\n").trim().split("\n").at(-1));
    assert(updated.result.structuredContent?.saved,JSON.stringify(updated));
    const reopened=office(["read",path],{part:1});
    assert.deepEqual(coords(reopened.slide_geometry),coords(next.slide_geometry));
    assert.equal(coords(reopened.slide_geometry)[0][1]-coords(reopened.slide_geometry)[2][1],590000);
    await page.setViewportSize({width:375,height:660});
    assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
    assert.deepEqual(errors,[]);
    console.log(engine.name(),"多選、交換及輪換位置、統一尺寸、等距、格線自動與固定間距、單列單欄、整組對齊投影片、整批復原、預覽失敗回復、MCP 寫回與重開通過");
  }finally{await browser.close();}
}
(async()=>{for(const engine of [chromium,webkit])await check(engine);})().catch(e=>{console.error(e);process.exitCode=1;});
