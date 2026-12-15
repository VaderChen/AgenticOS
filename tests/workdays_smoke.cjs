"use strict";
const assert=require("node:assert/strict");
const {execFileSync,spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright-core");
const bin=process.argv[2],name="workday_calc";
const run=(args,input)=>execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:16777216});
const app=JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="office.workdays");
const {view}=JSON.parse(app.package);
assert.match(run(["--find-tools","app:office.workdays","--limit","1"]),/workday_calc/);
const calc=obj=>JSON.parse(run(["--workdays","-"],JSON.stringify(obj)));
const span={start:"2024-02-26",end:"2024-03-03",holidays:["2024-02-29","2024-02-29","2024-03-03"],workdays:["2024-03-02"]};
const request=JSON.stringify(span),result=calc(span);
assert.equal(result.working_days,5);
assert.equal(result.calendar_days,7);
assert.equal(result.days_off,2);
assert.equal(result.end_is_workday,false);
assert.equal(calc({start:"2024-12-30",offset:2,holidays:["2025-01-01"]}).end,"2025-01-02");
assert.equal(calc({start:"2024-03-04",offset:-2}).end,"2024-02-29");
assert.equal(calc({start:"2024-03-02",offset:0}).end,"2024-03-02");
assert.equal(calc({start:"2024-03-02",offset:1,weekend:[5,6]}).end,"2024-03-03");
assert.equal(calc({start:"0001-01-01",end:"9999-12-31",weekend:[]}).working_days,3652059);
assert.equal(calc({start:"9999-12-31",end:"9999-12-31"}).working_days,1);
for(const bad of [{start:"2023-02-29"},{start:"2024-12-31"},{offset:1},{weekend:[0]},{weekend:[1,2,3,4,5,6,7]},{workdays:span.holidays},{start:"0001-01-01",end:undefined,offset:-1},{start:"9999-12-31",end:undefined,offset:1},{end:undefined,offset:10001}]){
  assert.notEqual(spawnSync(bin,["--workdays",JSON.stringify({...span,...bad})]).status,0);
}
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify({request})])),result);
for(const deferred of [false,true]){
  const params={name,arguments:{request}};
  const messages=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},
    {id:2,method:"tools/call",params:deferred?{name:"agenticos.call",arguments:params}:params}];
  const replies=run(["--mcp","--allow",name,...(deferred?["--defer-tools"]:[])],
    messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n").trim().split("\n").map(JSON.parse);
  assert.deepEqual(replies.at(-1).result.structuredContent,result);
}
console.log("工作日、補班、跨年、閏日、日期邊界、CLI、本機工具與 MCP 通過");
(async()=>{
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
    try{
      for(const locale of ["zh-TW","en","ja","ko"]){
        const page=await browser.newPage({locale,timezoneId:engine===webkit?"Asia/Taipei":"America/New_York",viewport:{width:locale==="zh-TW"?820:340,height:630}});
        page.setDefaultTimeout(3500);
        const errors=[];
        page.on("pageerror",e=>errors.push(e.message));
        await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
        await page.addScriptTag({content:view.script});
        assert.equal(await page.getAttribute("html","lang"),locale.split("-")[0]);
        await page.fill("#start",span.start);
        await page.fill("#end",span.end);
        const total=async n=>assert.equal(await page.textContent("#total"),String(n));
        await total(5);
        await page.click('[data-date="2024-02-29"]');
        await total(4);
        assert.equal(await page.inputValue("#holidays"),"2024-02-29");
        await page.click("#next");
        await page.click('[data-date="2024-03-02"]');
        await total(5);
        assert.equal(await page.inputValue("#workdays"),"2024-03-02");
        await page.fill("#workdays","2024-02-29");
        await total("—");
        await page.fill("#workdays","");
        await page.fill("#holidays","");
        await page.selectOption("#mode","offset");
        await page.fill("#start","2024-03-04");
        await page.fill("#delta","-2");
        assert.match(await page.textContent("#jump"),/2024-02-29/);
        await page.click("#jump");
        assert.equal(await page.locator("#grid button").count(),29);
        await page.click("#week button:last-child");
        assert.match(await page.textContent("#jump"),/2024-03-01/);
        await page.fill("#start","2024-03-08");
        await page.fill("#delta","2");
        assert.match(await page.textContent("#jump"),/2024-03-11/);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        assert.deepEqual(errors,[]);
        await page.close();
      }
      console.log(engine.name(),"四語、窄視窗、月曆切換與日期推算通過");
    }finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
