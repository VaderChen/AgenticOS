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
assert.equal(calc(span).monthly,undefined);
span.month_page=1;
const request=JSON.stringify(span),result=calc(span);
const breakdown=r=>r.monthly.rows.map(x=>[x.month,x.working_days,x.days_off,x.calendar_days]);
assert.deepEqual(breakdown(result),[["2024-02",3,1,4],["2024-03",2,1,3]]);
const back=calc({start:"2024-03-04",offset:-2,month_page:1});
assert.deepEqual(breakdown(back),[["2024-02",1,0,1],["2024-03",1,2,3]]);
assert.equal(back.monthly.rows[1].end,"2024-03-03");
assert.deepEqual(calc({start:"2024-03-04",offset:0,month_page:1}).monthly.rows,[]);
assert.deepEqual(breakdown(calc({start:"2024-12-31",offset:1,month_page:1})),[["2025-01",1,0,1]]);
const long={start:"0001-01-01",end:"9999-12-31",weekend:[],month_page:9999};
assert.equal(calc(long).monthly.rows.at(-1).end,long.end);
assert.equal(calc({...long,month_page:1}).monthly.rows[0].month,"0001-01");
for(const month_page of [0,-1,1.5,2])assert.notEqual(spawnSync(bin,["--workdays",JSON.stringify({...span,month_page})]).status,0);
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
const cycle={anchor:"2024-03-01",pattern:"1100"};
const rotating={start:span.start,end:span.end,cycle,month_page:1,holidays:["2024-02-27"],workdays:["2024-02-29"]};
const shifts=calc(rotating);
assert.deepEqual(breakdown(shifts),[["2024-02",2,2,4],["2024-03",2,1,3]]);
assert.equal(shifts.working_days,4);
assert.equal(shifts.end_is_workday,false);
assert.equal(calc({start:cycle.anchor,offset:-2,cycle}).end,"2024-02-26");
assert.equal(calc({start:cycle.anchor,offset:2,cycle}).end,"2024-03-05");
assert.equal(calc({start:"0001-01-01",end:"9999-12-31",cycle:{anchor:"0001-01-01",pattern:"10"}}).working_days,1826030);
assert.equal(calc({start:"2024-03-02",offset:1,cycle:{anchor:cycle.anchor,pattern:"1"+"0".repeat(30)}}).end,"2024-04-01");
for(const bad of [{weekend:[]},{cycle:{...cycle,anchor:"2023-02-29"}},
    ...["","0","1","00","01a","1".repeat(32)].map(pattern=>({cycle:{...cycle,pattern}}))]){
  assert.notEqual(spawnSync(bin,["--workdays",JSON.stringify({...rotating,...bad})]).status,0);
}
assert.match(run(["--find-tools","做二休二","--limit","1"]),/workday_calc/);
for(const [request,result] of [[JSON.stringify(rotating),shifts],[JSON.stringify(span),calc(span)]]){
for(const deferred of [false,true]){
  const params={name,arguments:{request}};
  const messages=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},
    {id:2,method:"tools/call",params:deferred?{name:"agenticos.call",arguments:params}:params}];
  const replies=run(["--mcp","--allow",name,...(deferred?["--defer-tools"]:[])],
    messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n").trim().split("\n").map(JSON.parse);
  assert.deepEqual(replies.at(-1).result.structuredContent,result);
}
}
console.log("輪班週期、工作日、補班、跨年、閏日、日期邊界、CLI、本機工具與 MCP 通過");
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
        await page.click("#monthly summary");
        const monthly=async()=>page.locator("#months tr").evaluateAll(rows=>rows.map(r=>[r.cells[0].textContent,...Array.from(r.cells).slice(1).map(c=>Number(c.textContent))]));
        await page.waitForSelector("#months button");
        assert.deepEqual(await monthly(),breakdown(result));
        await page.click("#months button");
        assert.equal(await page.locator("#grid button").count(),29);
        await page.fill("#end","2025-02-28");
        await page.click("#later");
        assert.deepEqual(await monthly(),[["2025-02",20,8,28]]);
        await page.click("#earlier");
        assert.equal((await monthly()).length,12);
        await page.fill("#end",span.end);
        await page.fill("#workdays","2024-02-29");
        assert.equal(await page.isVisible("#breakdown"),false);
        await total("—");
        await page.fill("#workdays","");
        await page.fill("#holidays","");
        await page.selectOption("#mode","offset");
        await page.fill("#start","2024-03-04");
        await page.fill("#delta","-2");
        assert.match(await page.textContent("#jump"),/2024-02-29/);
        assert.deepEqual(await monthly(),breakdown(back));
        await page.fill("#delta","0");
        assert.equal(await page.isVisible("#breakdown"),false);
        await page.fill("#delta","-2");
        await page.click("#jump");
        assert.equal(await page.locator("#grid button").count(),29);
        await page.click("#week button:last-child");
        assert.match(await page.textContent("#jump"),/2024-03-01/);
        await page.fill("#start","2024-03-08");
        await page.fill("#delta","2");
        assert.match(await page.textContent("#jump"),/2024-03-11/);
        await page.selectOption("#mode","range");
        await page.fill("#start",span.start);
        await page.fill("#end",span.end);
        await page.selectOption("#schedule","cycle");
        assert.equal(await page.inputValue("#anchor"),span.start);
        await page.fill("#anchor",cycle.anchor);
        await total(4);
        await page.click('[data-date="2024-02-27"]');
        await total(3);
        await page.click('[data-date="2024-02-29"]');
        await total(4);
        assert.deepEqual(await monthly(),breakdown(shifts));
        await page.fill("#holidays","");
        await page.fill("#workdays","");
        await page.selectOption("#mode","offset");
        await page.fill("#start",cycle.anchor);
        await page.fill("#delta","-2");
        assert.match(await page.textContent("#jump"),/2024-02-26/);
        await page.fill("#start","2024-03-02");
        assert.equal(await page.inputValue("#anchor"),cycle.anchor);
        await page.selectOption("#preset","10");
        await page.fill("#delta","1");
        assert.match(await page.textContent("#jump"),/2024-03-03/);
        await page.selectOption("#period","31");
        assert.equal(await page.locator("#pattern button").count(),31);
        assert.match(await page.textContent("#jump"),/2024-04-01/);
        await page.click("#pattern button:nth-child(3)");
        assert.match(await page.textContent("#jump"),/2024-03-03/);
        assert.equal(await page.inputValue("#preset"),"");
        await page.selectOption("#schedule","week");
        assert.equal(await page.getAttribute("#week button:last-child","aria-pressed"),"false");
        await page.selectOption("#schedule","cycle");
        assert.equal(await page.getAttribute("#pattern button:nth-child(3)","aria-pressed"),"true");
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        assert.deepEqual(errors,[]);
        await page.close();
      }
      console.log(engine.name(),"四語、窄視窗、月曆切換與日期推算通過");
    }finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
