"use strict";
const assert=require("node:assert/strict");
const {execFileSync,spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright-core");
const run=(args,input)=>execFileSync(process.argv[2],args,{input,encoding:"utf8",maxBuffer:16777216});
const {view}=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="utilities.subnet").package);
assert.match(run(["--find-tools","app:utilities.subnet","--limit","1"]),/subnet_calc/);
const cases=[
  ["192.168.5.20/22","192.168.7.255"],["192.168.5.20/22","192.168.8.0"],
  ["0.0.0.0/0","255.255.255.255"],["10.1.1.2/31","10.1.1.3"],["255.255.255.255/32","0.0.0.0"],
  ["::/0","ffff::"],["2001:0Db8::1/64","2001:db8::"],["::ffff:10.1.2.3/120","::ffff:10.1.3.2"],
  ["2001:db8:0:0:2:0:0:1/127","2001:db8::2:0:0:2"],["::1/128","::1"],
  ["10.0.0.5/24","10.0.0.200/25"],["10.0.1.3/24","10.0.2.0/24"],
  ["10.1.2.3/24","10.1.2.88/26"],["::/0","::1/128"],
  ["::/1","8000::/1"],["::1/128","::/0"],["::1/128","::1/128"],
  ["192.168.0.1/25","192.168.0.128/25"],["2001:db8::1/64","2001:db8:0:4::/64"]
];
const results=cases.map(pair=>JSON.parse(run(["--subnet",...pair])));
assert.equal(results[5].addresses,(1n<<128n).toString());
assert.equal(results[0].contains,true);
assert.equal(results[1].contains,false);
const bad=[":::/12","1::2::3/64","1:2:3:4:5:6:7:8::/128","::/129","01.2.3.4/12","127.0.0.1/","127.0.0.1/33"];
for(const input of bad)assert.notEqual(spawnSync(process.argv[2],["--subnet",input]).status,0);
const name="subnet_calc";
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify({query:cases[0].join(" ")})])),results[0]);
for(const deferred of [false,true]){
  const messages=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"}];
  cases.forEach((pair,i)=>{
    const params={name,arguments:{query:pair.join(" ")}};
    messages.push({id:i+2,method:"tools/call",params:deferred?{name:"agenticos.call",arguments:params}:params});
  });
  const replies=run(["--mcp","--allow",name,...(deferred?["--defer-tools"]:[])],
    messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n").trim().split("\n").map(JSON.parse);
  results.forEach((v,i)=>assert.deepEqual(replies.find(r=>r.id===i+2).result.structuredContent,v));
}
(async()=>{
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
    try{
      for(const locale of ["zh-TW","en","ja","ko"]){
        const page=await browser.newPage({locale,viewport:{width:locale==="zh-TW"?720:340,height:640}});
        const errors=[];
        page.on("pageerror",e=>errors.push(e.message));
        await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
        await page.addScriptTag({content:view.script});
        assert.deepEqual(errors,[]);
        assert.equal(await page.getAttribute("html","lang"),locale.split("-")[0]);
        for(const [i,[network,check]] of cases.entries()){
          await page.fill("#cidr",network);
          await page.fill("#check",check);
          const fields=await page.evaluate(()=>Object.fromEntries([...document.querySelectorAll("dd")].map(e=>[e.id,e.textContent])));
          const {family,cidr,children,contains,comparison,...rest}=results[i];
          assert.equal(await page.isVisible("#difference"),!!comparison);
          if(comparison){
            if(!await page.locator("#difference").evaluate(d=>d.open))await page.click("summary");
            if(comparison.remaining.length)
              assert.deepEqual((await page.textContent("pre")).split("\n"),comparison.remaining);
            else assert.match(await page.textContent("summary"),/ 0 CIDR$/);
            if(network==="10.1.2.3/24"&&locale==="zh-TW"&&engine===chromium&&process.env.SHOT)
              await page.screenshot({path:process.env.SHOT,fullPage:true});
            rest.other=comparison.cidr;
            rest.overlap=comparison.overlap??({"zh-TW":"無",en:"None",ja:"なし",ko:"없음"}[locale]);
            rest.cover=comparison.cover;
            if(locale==="zh-TW"){
              const relation={equal:"兩個網段相同",contains:"第一個網段包含第二個",within:"第二個網段包含第一個",disjoint:"兩個網段沒有重疊"};
              assert.equal(await page.textContent("output"),relation[comparison.relation]+" · "+(comparison.exact?"可精確合併":"合併會涵蓋額外位址"));
            }
          }
          assert.deepEqual(fields,{range:cidr,...rest});
          assert.deepEqual(await page.locator(".child").allTextContents(),children);
          if(!comparison&&locale==="zh-TW")assert.equal(await page.textContent("output"),contains?"屬於此網段":"不屬於此網段");
          assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        }
        for(const value of ["::/129","192.0.2.0/24","::/64/1","::/"]){
          await page.fill("#check",value);
          assert.equal(await page.getAttribute("#check","aria-invalid"),"true");
          assert(await page.isHidden("#difference"));
          assert.equal(await page.locator("#cover").count(),0);
        }
        await page.click("#v6");
        await page.locator(".child").last().click();
        assert.equal(await page.inputValue("#cidr"),"2001:db8:0:0:8000::/65");
        await page.locator("nav button").first().click();
        assert.equal(await page.inputValue("#cidr"),"2001:db8::/64");
        await page.fill("#check","10.0.0.1");
        assert.equal(await page.getAttribute("#check","aria-invalid"),"true");
        for(const input of bad){
          await page.fill("#cidr",input);
          assert(await page.isHidden("#results"),input);
        }
        assert.deepEqual(errors,[]);
        await page.close();
      }
      console.log(engine.name(),"四語、網段交集與合併、網段範圍、子網切分及錯誤處理通過");
    }finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
