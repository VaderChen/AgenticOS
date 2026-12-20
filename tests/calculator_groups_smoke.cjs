"use strict";
// 用建置完成的套件驗證實際選單、子頁隔離與輸入保留。
const assert=require("node:assert/strict"),fs=require("node:fs");
const {chromium,webkit}=require("playwright");
const folder=process.argv[2];
const catalog=JSON.parse(fs.readFileSync(folder+"/catalog.json","utf8"));
const pkg=id=>JSON.parse(catalog.find(a=>a.id===id).package);
const groups=[
 ["office.calculators",["office.workdays","office.timesheet","office.weighted-average","office.break-even","office.restock","office.print-plan"],"office.weighted-average","#target","72"],
 ["utilities.system-calc",["utilities.subnet","development.permissions","utilities.disk-allocation","utilities.raid-capacity"],"utilities.raid-capacity","#size","8"],
 ["development.image-calc",["utilities.image-size","development.frame-memory","development.color-contrast"],"development.frame-memory","#width","1440"]
];
(async()=>{
 for(const engine of [chromium,webkit]){
  const browser=await engine.launch(engine===webkit&&process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
  try{
   for(const locale of ["zh-TW","en","ja","ko"]){
    for(const [id,children,first,key,value] of groups){
     const {view,name}=pkg(id);
     const page=await browser.newPage({locale,viewport:{width:900,height:710}});
     page.setDefaultTimeout(3500);
     const errors=[];
     page.on("pageerror",e=>errors.push(e.message));
     await page.route("**/*",r=>r.fulfill(r.request().url().endsWith("/app.js")?
      {body:view.script,contentType:"text/javascript; charset=utf-8"}:
      {body:view.html.replace('id="tool"','id="tool" data-initial="'+first+'"'),contentType:"text/html; charset=utf-8"}));
     await page.goto("https://app.test/");
     const active=page.locator("#pages > article:not([hidden])"),menu=page.locator("#tool");
     assert.deepEqual(await menu.locator("option").evaluateAll(opts=>opts.map(o=>o.value)),children);
     assert.equal(await page.locator("#pages > article").count(),1);
     assert.equal(await menu.inputValue(),first);
     if(first==="office.weighted-average"){
      await active.locator("#example").click();
      assert.equal(await active.locator("#average").innerText(),"81.60");
      assert.equal(await active.locator(".metric").count(),3);
     }
     if(first==="utilities.raid-capacity"){
      assert.equal(await active.locator(".track").count(),5);
      if(locale==="zh-TW")assert.equal(await active.locator("#unit").evaluate(e=>e.closest("label").querySelector("span").innerText),"單位");
     }
     if(id==="office.calculators"){
      await menu.selectOption("office.print-plan");
      await active.locator("#demo").click();
      assert(await active.locator("#sheet i").count()>0);
      assert.equal(await active.locator("#sheet").evaluate(el=>getComputedStyle(el).display),"grid");
      const details=active.locator(".scroll");
      assert.equal(await details.getAttribute("tabindex"),"0");
      assert(await details.getAttribute("aria-label"));
      await details.focus();
      assert(await details.evaluate(el=>el.matches(":focus")));
      await menu.selectOption("office.timesheet");
      const cards=active.locator("section#summary > div");
      assert.equal(await cards.count(),3);
      assert(await cards.evaluateAll(items=>items.every(el=>getComputedStyle(el).borderRadius==="10px"&&el.offsetTop===items[0].offsetTop)));
      await menu.selectOption(first);
     }
     await active.locator(key).fill(value);
     await page.setViewportSize({width:360,height:450});
     await page.evaluate(()=>window.scrollTo(0,80));
     const y=await page.evaluate(()=>scrollY);
     assert(y>0,id);
     for(const child of children.filter(c=>c!==first).concat(first)){
      await menu.selectOption(child);
      assert.equal(await page.title(),name[locale]+" · "+pkg(child).name[locale]);
      assert.equal(await active.count(),1);
      assert(await active.locator("main > header h1").innerText(),child);
      assert(await menu.isVisible());
      assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),engine.name()+" "+locale+" "+child+" 窄視窗溢出");
      if(child==="utilities.subnet"){
       await active.locator("#cidr").fill("192.168.3.8/24");
       assert.match(await active.locator("#results").innerText(),/192\.168\.3\.0/);
      }
      if(child==="development.permissions"){
       await active.locator("#octal").fill("0755");
       assert.equal(await active.locator("#symbolic").inputValue(),"rwxr-xr-x");
      }
      if(["office.restock","office.print-plan","utilities.disk-allocation"].includes(child))await active.locator("#demo").click();
      if(child==="utilities.disk-allocation"){
       const comparison=active.locator("#comparison");
       assert(await comparison.isHidden());
       await active.locator("#compare").selectOption({index:1});
       assert(await comparison.isVisible());
       assert(await active.locator("#delta").innerText());
       await active.locator("#compare").selectOption({index:0});
       assert(await comparison.isHidden());
      }
      assert(await active.locator("main [hidden]").evaluateAll(els=>els.every(el=>el.getClientRects().length===0)),child);
     }
     assert.equal(await page.evaluate(()=>scrollY),y);
     assert.equal(await active.locator(key).inputValue(),value);
     assert.equal(await page.locator("#pages > article").count(),children.length);
     await page.setViewportSize({width:900,height:710});
     await page.evaluate(()=>window.scrollTo(0,0));
     if(locale==="zh-TW"&&engine===webkit)await page.screenshot({path:folder+"/"+id+".png"});
     assert.deepEqual(errors,[]);
     await page.close();
    }
    console.log(engine.name(),locale,"三組 13 頁切換、窄視窗、子頁直達、輸入及捲動位置通過");
   }
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
