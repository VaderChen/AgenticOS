"use strict";
const assert=require("node:assert/strict");
const {execFileSync,spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright-core");
const bin=process.argv[2], name="timesheet_total";
const run=(args,input)=>execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:16777216});
const {view}=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="office.timesheet").package);
assert.match(run(["--find-tools","app:office.timesheet","--limit","1"]),/timesheet_total/);
const night={date:"2024-12-31",start:"22:00",end:"06:00",break_minutes:30};
const morning={date:"2025-01-01",start:"06:00",end:"12:15"};
const request=JSON.stringify([morning,night]);
const result=JSON.parse(run(["--timesheet","-"],request));
assert.equal(result.duration,"13:45");
assert.equal(result.work_minutes,825);
assert.equal(result.shifts[0].end_date,morning.date);
assert.equal(result.gross_minutes,855);
assert.equal(result.break_minutes,30);
assert.equal(JSON.parse(run(["--timesheet",JSON.stringify([{...night,date:"2024-02-29"}])])).shifts[0].end_date,"2024-03-01");
for(const bad of [[],[night,night],[night,{...morning,start:"05:59"}],...[{date:"2023-02-29"},{end:"22:00"},{break_minutes:480},{break_minutes:-1},{start:"24:00"},{date:"9999-12-31"}].map(change=>[{...night,...change}])]){
  assert.notEqual(spawnSync(bin,["--timesheet",JSON.stringify(bad)]).status,0);
}
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify({request})])),result);
const table="\uFEFFdate\tstart\tend\tbreak_minutes\r\n2025-01-01\t06:00\t12:15\r\n2024-12-31\t22:00\t06:00\t30\r\n";
assert.deepEqual(JSON.parse(run(["--timesheet","-"],table)),result);
for(const bad of [table+table,table.replace("30","-2"),table.replace("06:00","05:59"),table.replace("12:15","25:00"),"2024-02-30\t09:00\t12:00"]){
  assert.notEqual(spawnSync(bin,["--timesheet","-"],{input:bad}).status,0);
}
const grouped={};
for(const group_by of ["day","week","month"]){
  const request=JSON.stringify({group_by,shifts:[morning,night]});
  const result=JSON.parse(run(["--timesheet",request]));
  grouped[group_by]=result.groups;
  assert.deepEqual(JSON.parse(run(["--timesheet",JSON.stringify({group_by,shifts:table})])),result);
  assert.deepEqual(result.groups.map(g=>[g.period_start,g.shift_count,g.break_minutes,g.duration]),
    group_by==="week"?[["2024-12-30",2,30,"13:45"]]:
    [[group_by==="day"?"2024-12-31":"2024-12-01",1,30,"7:30"],["2025-01-01",1,0,"6:15"]]);
  assert.equal(result.groups.reduce((n,g)=>n+g.work_minutes,0),result.work_minutes);
  assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify({request})])),result);
}
for(const group_by of ["year",null])
  assert.notEqual(spawnSync(bin,["--timesheet",JSON.stringify({group_by,shifts:[night]})]).status,0);
const boundary=JSON.parse(run(["--timesheet",JSON.stringify({group_by:"week",shifts:[
  {...night,date:"2024-12-29"},{...morning,date:"2024-12-30"}]})]));
assert.deepEqual(boundary.groups.map(g=>g.period_start),["2024-12-23","2024-12-30"]);
for(const request of [table,JSON.stringify({group_by:"week",shifts:table}),JSON.stringify([morning,night]),JSON.stringify({group_by:"week",shifts:[night,morning]})])
for(const deferred of [false,true]){
  const result=JSON.parse(run(["--timesheet",request]));
  const params={name,arguments:{request}};
  const messages=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},
    {id:2,method:"tools/call",params:deferred?{name:"agenticos.call",arguments:params}:params}];
  const replies=run(["--mcp","--allow",name,...(deferred?["--defer-tools"]:[])],
    messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n").trim().split("\n").map(JSON.parse);
  assert.deepEqual(replies.at(-1).result.structuredContent,result);
}
console.log("班次排序、跨年、閏日、重疊、休息分鐘、CLI、本機工具與兩種 MCP 模式通過");
(async()=>{
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
    try{
      for(const locale of ["zh-TW","en","ja","ko"]){
        const page=await browser.newPage({locale,viewport:{width:locale==="zh-TW"?780:340,height:580}});
        const errors=[];
        page.on("pageerror",e=>errors.push(e.message));
        await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
        await page.addScriptTag({content:view.script});
        assert.equal(await page.getAttribute("html","lang"),locale.split("-")[0]);
        const fill=async(row,shift)=>{
          const cells=page.locator(".row").nth(row).locator("input");
          for(const [i,x] of [shift.date,shift.start,shift.end,String(shift.break_minutes||0)].entries())await cells.nth(i).fill(x);
        };
        await fill(0,night);
        await page.click("#next");
        assert.equal(await page.locator(".row").last().locator("input").first().inputValue(),morning.date);
        assert.equal(await page.textContent("#net"),"15:00");
        await fill(1,{...morning,start:"05:59"});
        assert(await page.isDisabled("#copy"));
        assert.equal(await page.locator(".invalid").count(),2);
        await fill(1,morning);
        assert.equal(await page.textContent("#net"),result.duration);
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.evaluate(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:text=>{window.report=text;return "OK";}}}}}));
        await page.click("#copy");
        const lines=(await page.evaluate(()=>window.report)).split("\n");
        assert.equal(lines[0],"clip");
        assert.equal(lines[2],"2024-12-31\t22:00\t2025-01-01\t06:00\t30\t7:30");
        assert.equal(lines.at(-1).split("\t").at(-1),result.duration);
        for(const period of ["day","week","month"]){
          await page.selectOption("#period",period);
          const expected=grouped[period].map(g=>[g.period_start,String(g.shift_count),String(g.break_minutes),g.duration]);
          assert.deepEqual(await page.locator("tbody tr").evaluateAll(rows=>rows.map(r=>Array.from(r.cells,c=>c.textContent))),expected);
          assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
          await page.click("#copy");
          const exported=(await page.evaluate(()=>window.report)).split("\n");
          assert.deepEqual(exported.slice(2,-1),expected.map(a=>a.join("\t")));
          assert.deepEqual(exported.at(-1).split("\t").slice(1),["2","30","13:45"]);
        }
        await fill(1,{...morning,start:"05:59"});
        assert(await page.isHidden("#groups") && await page.isDisabled("#copy"));
        await fill(1,morning);
        await page.selectOption("#period","shifts");
        assert(await page.isHidden("#groups"));
        await page.locator(".remove").first().click();
        assert.equal(await page.textContent("#net"),"6:15");
        const detail=lines.slice(1).join("\n");
        assert.deepEqual(JSON.parse(run(["--timesheet","-"],detail)),result);
        await page.click("#paste");
        await page.fill("#data",detail);
        await page.click("#merge");
        assert(await page.isVisible("#pasteBox"));
        assert(await page.textContent("#pasteBox [role=alert]"));
        assert.equal(await page.textContent("#net"),"6:15");
        await page.fill("#data",detail.replace("2025-01-01","2025-01-02"));
        await page.click("#replace");
        assert(await page.isVisible("#pasteBox"));
        assert.equal(await page.locator(".row").count(),1);
        await page.fill("#data",table);
        await page.click("#replace");
        assert(await page.isHidden("#pasteBox"));
        assert.equal(await page.textContent("#net"),"13:45");
        await page.click("#paste");
        await page.fill("#data","2025-01-01\t12:15\t13:00");
        await page.click("#merge");
        assert.equal(await page.textContent("#net"),"14:30");
        await page.click("#paste");
        await page.fill("#data",detail);
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.click("#replace");
        assert.equal(await page.textContent("#net"),"13:45");
        assert.deepEqual(errors,[]);
        await page.close();
      }
      console.log(engine.name(),"四語介面、窄視窗、複製隔日、重疊提示和表格輸出通過");
    }finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
