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
const repeatRequest={group_by:"day",split_at_midnight:true,repeat_last_week:true,
  shifts:[morning,{...night,break_before_midnight:10},{...morning,date:"2024-12-25"}]};
const repeated=JSON.parse(run(["--timesheet","-"],JSON.stringify(repeatRequest)));
assert.deepEqual(repeated.shifts.map(s=>s.date),["2024-12-25","2024-12-31","2025-01-01","2025-01-07","2025-01-08"]);
assert.equal(repeated.work_minutes,2025);
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify({request:JSON.stringify(repeatRequest)})])),repeated);
for(const shifts of [[night,{...morning,date:"2024-12-25",start:"05:00"}],[{...morning,date:"9999-12-25"}]]){
  assert.notEqual(spawnSync(bin,["--timesheet","-"],{input:JSON.stringify({...repeatRequest,shifts})}).status,0);
}
const table="\uFEFFdate\tstart\tend\tbreak_minutes\r\n2025-01-01\t06:00\t12:15\r\n2024-12-31\t22:00\t06:00\t30\r\n";
assert.deepEqual(JSON.parse(run(["--timesheet","-"],table)),result);
for(const bad of [table+table,table.replace("30","-2"),table.replace("06:00","05:59"),table.replace("12:15","25:00"),"2024-02-30\t09:00\t12:00"]){
  assert.notEqual(spawnSync(bin,["--timesheet","-"],{input:bad}).status,0);
}
const digest=require("node:crypto").createHash("sha256").update(JSON.stringify(view)).digest("hex");
const routes=require("node:fs").readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(row=>row.startsWith("office.timesheet\t"));
assert(routes.length && routes.every(row=>row.endsWith("\t"+digest)));
const targeted=JSON.stringify({group_by:"day",target_minutes:420,shifts:table});
const daily=JSON.parse(run(["--timesheet",targeted]));
assert.deepEqual(daily.groups.map(g=>[g.planned_minutes,g.balance_minutes]),[[420,30],[420,-45]]);
assert.equal(daily.planned_minutes,840);
assert.equal(daily.balance_minutes,-15);
assert.equal(daily.excess_minutes,undefined);
const breakdown={...JSON.parse(targeted),target_breakdown:true};
const breakdownResult=change=>JSON.parse(run(["--timesheet",JSON.stringify({...breakdown,...change})]));
const detail=breakdownResult({});
assert.deepEqual(detail.groups.map(g=>[g.excess_minutes,g.shortfall_minutes]),[[30,0],[0,45]]);
assert.deepEqual([detail.excess_minutes,detail.shortfall_minutes,detail.balance_minutes],[30,45,-15]);
const even=breakdownResult({shifts:[night,{...morning,end:"12:30"}]});
assert.deepEqual([even.excess_minutes,even.shortfall_minutes,even.balance_minutes],[30,30,0]);
for(const change of [{split_at_midnight:true},{group_by:"month"},{group_by:"week"},
 {group_by:"cycle",cycle_start:"2025-01-01",cycle_days:14}]){
 const value=breakdownResult(change);
 assert.equal(value.excess_minutes-value.shortfall_minutes,value.balance_minutes);
 assert.equal(value.groups.reduce((n,g)=>n+Math.max(0,g.balance_minutes),0),value.excess_minutes);
}
for(const change of [{target_minutes:null},{group_by:"gaps"},{group_by:"streaks"},{target_breakdown:"yes"}])
 assert.notEqual(spawnSync(bin,["--timesheet",JSON.stringify({...breakdown,...change})]).status,0);
const weekly=JSON.parse(run(["--timesheet",JSON.stringify({group_by:"week",target_minutes:825,shifts:table})]));
assert.equal(weekly.balance_minutes,0);
for(const target_minutes of [0,1441,-1,1.5,"8:00"]){
  assert.notEqual(spawnSync(bin,["--timesheet",JSON.stringify({group_by:"day",target_minutes,shifts:[night]})]).status,0);
}
const grouped={};
for(const group_by of ["day","week","month","quarter","year"]){
  const request=JSON.stringify({group_by,shifts:[morning,night]});
  const result=JSON.parse(run(["--timesheet",request]));
  grouped[group_by]=result.groups;
  assert.deepEqual(JSON.parse(run(["--timesheet",JSON.stringify({group_by,shifts:table})])),result);
  assert.deepEqual(result.groups.map(g=>[g.period_start,g.shift_count,g.break_minutes,g.duration]),
    group_by==="week"?[["2024-12-30",2,30,"13:45"]]:
    [[({day:"2024-12-31",month:"2024-12-01",quarter:"2024-10-01",year:"2024-01-01"})[group_by],1,30,"7:30"],["2025-01-01",1,0,"6:15"]]);
  assert.equal(result.groups.reduce((n,g)=>n+g.work_minutes,0),result.work_minutes);
  assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify({request})])),result);
}
for(const group_by of ["decade",null])
  assert.notEqual(spawnSync(bin,["--timesheet",JSON.stringify({group_by,shifts:[night]})]).status,0);
const boundary=JSON.parse(run(["--timesheet",JSON.stringify({group_by:"week",shifts:[
  {...night,date:"2024-12-29"},{...morning,date:"2024-12-30"}]})]));
assert.deepEqual(boundary.groups.map(g=>g.period_start),["2024-12-23","2024-12-30"]);
const custom={group_by:"cycle",cycle_start:"2025-01-01",cycle_days:14,target_minutes:420,shifts:table};
const byWeek={group_by:"week",week_start:3,shifts:table};
const cycleReport=q=>JSON.parse(run(["--timesheet",JSON.stringify(q)]));
assert.deepEqual(cycleReport(custom).groups.map(g=>[g.period_start,g.balance_minutes]),[["2024-12-18",30],["2025-01-01",-45]]);
assert.deepEqual(cycleReport(byWeek).groups.map(g=>g.period_start),["2024-12-25","2025-01-01"]);
assert.deepEqual(cycleReport({...byWeek,week_start:7}).groups.map(g=>g.period_start),["2024-12-29"]);
const leap=cycleReport({...custom,cycle_start:"2024-02-29",shifts:["2024-02-14","2024-02-15","2024-02-29","2024-03-13","2024-03-14"].map(date=>({...morning,date}))});
assert.deepEqual(leap.groups.map(g=>[g.period_start,g.shift_count]),[["2024-02-01",1],["2024-02-15",1],["2024-02-29",2],["2024-03-14",1]]);
for(const invalid of [{...byWeek,week_start:0},{...byWeek,week_start:8},{...byWeek,group_by:"month"},
  ...[{cycle_days:0},{cycle_days:32},{cycle_days:1.5},{cycle_start:"2025-02-29"},{cycle_start:undefined},
    {target_minutes:20161},{week_start:1},{group_by:"week"},{shifts:[{...morning,date:"0001-01-01"}],cycle_start:"0001-01-02"}].map(c=>({...custom,...c}))])
  assert.notEqual(spawnSync(bin,["--timesheet",JSON.stringify(invalid)]).status,0);
const streakRequest={group_by:"streaks",shifts:[{...morning,date:"2025-01-03"},night,morning]};
const streak=cycleReport(streakRequest);
assert.equal(streak.attendance_days,3);
assert.equal(streak.longest_streak_days,2);
assert.deepEqual(streak.streaks.map(r=>[r.start_date,r.end_date,r.days,r.days_off_before,r.shift_count,r.break_minutes,r.duration]),
  [["2024-12-31","2025-01-01",2,null,2,30,"13:45"],["2025-01-03","2025-01-03",1,1,1,0,"6:15"]]);
const across={group_by:"streaks",split_at_midnight:true,shifts:[night,{...morning,date:"2025-01-02"}]};
assert.equal(cycleReport(across).longest_streak_days,3);
assert.equal(cycleReport(across).streaks[0].shift_count,2);
assert.equal(cycleReport({...across,shifts:[{...night,end:"00:00"}]}).attendance_days,1);
assert.equal(cycleReport({...across,shifts:[{...night,date:"2024-02-28"},{...morning,date:"2024-03-01"}]}).longest_streak_days,3);
assert.equal(cycleReport({...across,shifts:[{...morning,date:"9999-12-31"}]}).attendance_days,1);
assert.notEqual(spawnSync(bin,["--timesheet",JSON.stringify({...across,target_minutes:60})]).status,0);
const gapRequest={group_by:"gaps",target_minutes:480,shifts:[morning,night,{...morning,date:"2025-01-03"}]};
const splitRequest={...custom,split_at_midnight:true};
const splitResult=cycleReport(splitRequest);
assert.deepEqual(splitResult.groups.map(g=>[g.period_start,g.shift_count,g.gross_minutes,g.break_minutes,g.work_minutes,g.balance_minutes]),
  [["2024-12-18",1,120,8,112,-308],["2025-01-01",2,735,22,713,293]]);
assert.equal(splitResult.shifts.length,2);
assert.equal(splitResult.balance_minutes,-15);
assert.equal(splitResult.split_at_midnight,true);
assert.deepEqual(cycleReport({...custom,split_at_midnight:false}),cycleReport(custom));
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify({request:JSON.stringify(splitRequest)})])),splitResult);
const quarters={group_by:"quarter",split_at_midnight:true,shifts:
  ["2024-03-31","2024-06-30","2024-09-30","2024-12-31"].map(date=>({...night,date}))};
assert.deepEqual(cycleReport(quarters).groups.map(g=>[g.period_start,g.work_minutes]),[
  ["2024-01-01",112],["2024-04-01",450],["2024-07-01",450],["2024-10-01",450],["2025-01-01",338]]);
const annual={...quarters,group_by:"year",target_minutes:1920*60,target_breakdown:true};
assert.deepEqual(cycleReport(annual).groups.map(g=>[g.period_start,g.work_minutes,g.shortfall_minutes]),
  [["2024-01-01",1462,113738],["2025-01-01",338,114862]]);
for(const [group_by,max] of [["quarter",92*1440],["year",366*1440]]){
  const report={...quarters,group_by,target_minutes:max};
  assert.equal(cycleReport(report).target_minutes,max);
  assert.notEqual(spawnSync(bin,["--timesheet",JSON.stringify({...report,target_minutes:max+1})]).status,0);
}
const fullYear={group_by:"year",shifts:Array.from({length:366},(_,day)=>({
  date:new Date(Date.UTC(2024,0,day+1)).toISOString().slice(0,10),start:"09:00",end:"18:00",break_minutes:60
}))};
const fullCSV=run(["--timesheet","--csv","zh","-"],JSON.stringify(fullYear.shifts));
assert.deepEqual(JSON.parse(run(["--timesheet","-"],fullCSV)),JSON.parse(run(["--timesheet","-"],JSON.stringify(fullYear.shifts))));
const fullTable=run(["--timesheet","--tsv","zh","-"],JSON.stringify(fullYear.shifts));
const fullReport=JSON.parse(run(["--timesheet","-"],JSON.stringify(fullYear)));
assert.equal(fullReport.duration,"2928:00");
assert.equal(fullReport.groups[0].shift_count,366);
assert.deepEqual(cycleReport({...fullYear,shifts:fullTable}),fullReport);
assert.notEqual(spawnSync(bin,["--timesheet","-"],{input:JSON.stringify([...fullYear.shifts,morning])}).status,0);
const splitGroups={};
for(const group_by of ["day","week","month","quarter","year"]){
  const result=cycleReport({group_by,shifts:table,split_at_midnight:true});
  splitGroups[group_by]=result.groups;
  assert.deepEqual(result.groups.map(g=>[g.shift_count,g.break_minutes,g.duration]),
    group_by==="week"?[[2,30,"13:45"]]:[[1,8,"1:52"],[2,22,"11:53"]]);
}
assert.deepEqual(cycleReport({...byWeek,split_at_midnight:true}).groups.map(g=>g.work_minutes),[112,713]);
for(const [start,end,break_minutes,expected] of [
  ["22:00","00:00",5,[[115,5]]],["23:59","00:01",1,[[0,1],[1,0]]],
  ["23:59","00:02",1,[[1,0],[1,1]]],["23:30","01:00",0,[[30,0],[60,0]]]
]){
  const report=cycleReport({group_by:"day",shifts:[{date:"2024-02-29",start,end,break_minutes}],split_at_midnight:true});
  assert.deepEqual(report.groups.map(g=>[g.work_minutes,g.break_minutes]),expected);
  if(expected.length>1)assert.equal(report.groups[1].period_start,"2024-03-01");
}
for(const invalid of [{...gapRequest,split_at_midnight:true},{...custom,split_at_midnight:"true"}]){
  assert.notEqual(spawnSync(bin,["--timesheet",JSON.stringify(invalid)]).status,0);
}
const gaps=cycleReport(gapRequest);
assert.deepEqual(gaps.gaps.map(g=>[g.previous_row,g.next_row,g.gap_minutes,g.shortfall_minutes]),[[2,1,0,480],[1,3,2505,0]]);
assert.equal(gaps.shortest_gap_minutes,0);
assert.equal(gaps.below_target_count,1);
assert.equal(gaps.gaps[0].end_date,morning.date);
assert.equal(gaps.groups,undefined);
const only=cycleReport({group_by:"gaps",shifts:[night]});
assert.equal(only.shortest_gap_minutes,null);
assert.deepEqual(only.gaps,[]);
assert.equal(only.below_target_count,undefined);
assert.equal(cycleReport({...gapRequest,shifts:[night,{...morning,start:"14:00",end:"16:00"}]}).below_target_count,0);
const farApart={group_by:"gaps",shifts:["0001-01-01","9999-12-31"].map(date=>({...morning,date}))};
const farMinutes=cycleReport(farApart).shortest_gap_minutes;
assert(farMinutes>4294967295);
const farText=run(["--timesheet","--tsv","en",JSON.stringify(farApart)]);
assert.equal(farText.trim().split("\t").at(-1),Math.floor(farMinutes/60)+":"+String(farMinutes%60).padStart(2,"0"));
for(const change of [{target_minutes:10081},{target_minutes:0},{week_start:1},{cycle_days:7}]){
  assert.notEqual(spawnSync(bin,["--timesheet",JSON.stringify({...gapRequest,...change})]).status,0);
}
const exact={group_by:"week",split_at_midnight:true,shifts:[{...night,date:"2024-12-29",break_before_midnight:0}]};
assert.deepEqual(cycleReport(exact).groups.map(g=>g.work_minutes),[120,330]);
assert.deepEqual(cycleReport({...exact,shifts:"2024-12-29\t22:00\t06:00\t30\t30"}).groups.map(g=>g.work_minutes),[90,360]);
for(const change of [{break_before_midnight:31},{start:"23:55",break_before_midnight:10},{end:"00:10"},{end:"00:00"},{start:"05:00"}]){
  assert.notEqual(spawnSync(bin,["--timesheet",JSON.stringify([{...exact.shifts[0],...change}])]).status,0);
}
const csvInput='\uFEFF"Date","Start, local","End","Break ""minutes"""\r\n"2025-01-01",06:00,12:15,\r\n2024-12-31,"22:00",06:00,30\r\n';
assert.deepEqual(JSON.parse(run(["--timesheet","-"],csvInput)),result);
const csvRequest=JSON.stringify({export_csv:"zh",input:csvInput});
const copiedCSV=run(["--timesheet","--csv","zh","-"],csvInput).slice(0,-1);
assert(copiedCSV.startsWith("日期,")&&!copiedCSV.includes("\t"));
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify({request:csvRequest})])),{...result,csv:copiedCSV});
assert.deepEqual(JSON.parse(run(["--timesheet","-"],copiedCSV)),result);
assert.deepEqual(cycleReport({group_by:"week",shifts:csvInput}),cycleReport({group_by:"week",shifts:table}));
const badCsv=['Date,a,b,c,d,e,f,g\n2024-12-31,22:00,06:00,30','2024-12-31,"22:00,06:00,30','2024-12-31,"22:00"x,06:00,30','2024-12-31,22:00,06:00,-1',csvInput+"2025-01-02\t08:00\t09:00"];
for(const input of badCsv)assert.notEqual(spawnSync(bin,["--timesheet","-"],{input}).status,0);
const exportRequest=JSON.stringify({export_tsv:"zh",input:JSON.parse(targeted)});
const exportedDaily=JSON.parse(run(["--local-tool",name,JSON.stringify({request:exportRequest})]));
assert.deepEqual(exportedDaily,{...daily,tsv:run(["--timesheet","--tsv","zh","-"],targeted).slice(0,-1)});
for(const bad of [["--csv"],["--csv","invalid",table],[JSON.stringify({export_tsv:"en",export_csv:"en",input:table})],["--tsv"],["--tsv","invalid",table],[JSON.stringify({export_tsv:"invalid",input:table})]]){
  assert.notEqual(spawnSync(bin,["--timesheet",...bad]).status,0);
}
for(const request of [JSON.stringify(repeatRequest),csvInput,csvRequest,JSON.stringify(fullYear),JSON.stringify(quarters),JSON.stringify(annual),JSON.stringify(breakdown),JSON.stringify({export_tsv:"zh",input:breakdown}),exportRequest,JSON.stringify(exact),JSON.stringify(streakRequest),JSON.stringify(across),JSON.stringify(splitRequest),JSON.stringify(gapRequest),JSON.stringify({group_by:"gaps",shifts:table}),JSON.stringify(custom),JSON.stringify(byWeek),targeted,table,JSON.stringify({group_by:"week",shifts:table}),JSON.stringify([morning,night]),JSON.stringify({group_by:"week",shifts:[night,morning]})])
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
        const compareExport=async input=>{
          const lang=locale.split("-")[0];
          const text=run(["--timesheet","--tsv",lang,"-"],JSON.stringify(input)).slice(0,-1);
          assert.equal(await page.evaluate(()=>window.report),"clip\n"+text);
        };
        const fill=async(row,shift)=>{
          const cells=page.locator(".row").nth(row).locator("input");
          for(const [i,x] of [shift.date,shift.start,shift.end,String(shift.break_minutes||0)].entries())await cells.nth(i).fill(x);
        };
        await fill(0,night);
        await page.click("#next");
        assert.equal(await page.locator(".row").last().locator("input").first().inputValue(),morning.date);
        assert.equal(await page.textContent("#net"),"15:00");
        await page.click("#weekCopy");
        assert.equal(await page.textContent("#net"),"30:00");
        assert.equal(await page.locator(".row").last().locator("input").first().inputValue(),"2025-01-08");
        await page.locator(".remove").last().click();
        await page.locator(".remove").last().click();
        await fill(1,{...morning,date:"2024-12-25",start:"05:59"});
        await page.click("#weekCopy");
        assert.equal(await page.locator(".row").count(),2);
        assert.equal(await page.getAttribute("#status","class"),"error");
        await fill(1,{...morning,start:"05:59"});
        assert(await page.isDisabled("#copy"));
        assert.equal(await page.locator(".invalid").count(),2);
        await fill(1,morning);
        assert.equal(await page.textContent("#net"),result.duration);
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.evaluate(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:text=>{window.report=text;return "OK";}}}}}));
        await page.click("#copy");
        await compareExport([morning,night]);
        const lines=(await page.evaluate(()=>window.report)).split("\n");
        assert.equal(lines[0],"clip");
        assert.equal(lines[2],"2024-12-31\t22:00\t2025-01-01\t06:00\t30\t7:30");
        assert.equal(lines.at(-1).split("\t").at(-1),result.duration);
        assert(await page.isHidden("#nightMode"));
        await page.selectOption("#period","streaks");
        assert(await page.isHidden("#target"));
        assert(await page.isVisible("#nightMode"));
        await fill(1,{...morning,date:"2025-01-02"});
        assert.equal(await page.locator("#groups tbody tr").count(),2);
        assert.equal(await page.locator("#groups tbody tr").last().locator("td").nth(4).textContent(),"1");
        await page.selectOption("#nightMode","split");
        assert.equal(await page.locator("#groups tbody tr").count(),1);
        await page.click("#copy");
        await compareExport({group_by:"streaks",split_at_midnight:true,shifts:[night,{...morning,date:"2025-01-02"}]});
        assert.equal((await page.evaluate(()=>window.report)).split("\n")[2],"2024-12-31\t2025-01-02\t3\t2\t—\t30\t13:45");
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        if(locale==="zh-TW" && process.env.STREAK_SCREEN && engine===chromium)
          await page.screenshot({path:process.env.STREAK_SCREEN,fullPage:true});
        await page.selectOption("#nightMode","start");
        await fill(1,morning);
        await page.selectOption("#period","gaps");
        assert(await page.isHidden("#nightMode"));
        assert.equal(await page.locator("#groups tbody tr").count(),1);
        await page.fill("#target","8:00");
        assert.equal(await page.locator("#groups .shortfall td").last().textContent(),"8:00");
        assert.match(await page.textContent("#balance"),/1 \/ 1$/);
        await page.click("#copy");
        await compareExport({group_by:"gaps",target_minutes:480,shifts:[night,morning]});
        assert.equal((await page.evaluate(()=>window.report)).split("\n")[2],"2025-01-01 06:00\t2025-01-01 06:00\t0:00\t8:00\t8:00");
        await fill(1,{...morning,date:"2025-01-02"});
        assert.equal(await page.locator("#groups .shortfall").count(),0);
        assert.equal(await page.locator("#groups tbody td").nth(2).textContent(),"24:00");
        await page.fill("#target","168:01");
        assert(await page.isDisabled("#copy"));
        await page.fill("#target","8:00");
        await fill(1,morning);
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        for(const period of ["day","week","month","quarter","year"]){
          await page.selectOption("#period",period);
          const expected=grouped[period].map(g=>[g.period_start,String(g.shift_count),String(g.break_minutes),g.duration]);
          assert.deepEqual(await page.locator("tbody tr").evaluateAll(rows=>rows.map(r=>Array.from(r.cells,c=>c.textContent))),expected);
          assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
          await page.click("#copy");
          await compareExport({group_by:period,shifts:[night,morning]});
          const exported=(await page.evaluate(()=>window.report)).split("\n");
          assert.deepEqual(exported.slice(2,-1),expected.map(a=>a.join("\t")));
          assert.deepEqual(exported.at(-1).split("\t").slice(1),["2","30","13:45"]);
          assert.equal(await page.inputValue("#nightMode"),"start");
          await page.selectOption("#nightMode","split");
          const split=splitGroups[period].map(g=>[g.period_start,String(g.shift_count),String(g.break_minutes),g.duration]);
          assert.deepEqual(await page.locator("tbody tr").evaluateAll(rows=>rows.map(r=>Array.from(r.cells,c=>c.textContent))),split);
          assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
          await page.click("#copy");
          await compareExport({group_by:period,split_at_midnight:true,shifts:[night,morning]});
          const copy=(await page.evaluate(()=>window.report)).split("\n");
          assert.deepEqual(copy.slice(2,-1),split.map(a=>a.join("\t")));
          assert.deepEqual(copy.at(-1).split("\t").slice(1),["2","30","13:45"]);
          if(period==="quarter"||period==="year"){
            const hours=period==="quarter"?2208:8784;
            await page.fill("#target",hours+":01");
            assert(await page.isDisabled("#copy"));
            await page.fill("#target",hours+":00");
            await page.click("#copy");
            await compareExport({group_by:period,split_at_midnight:true,shifts:[night,morning],target_minutes:hours*60});
          }
          await page.selectOption("#nightMode","start");
        }
        await page.selectOption("#period","day");
        await page.fill("#target","7:00");
        assert.deepEqual(await page.locator("tbody tr td:last-child").allTextContents(),["+0:30","-0:45"]);
        assert.equal(await page.locator("tbody progress").count(),2);
        assert.match(await page.textContent("#balance"),/-0:15$/);
        await page.check("#breakdown");
        assert.match(await page.innerText("#breakdownBox output"),/0:30 .*0:45$/);
        if(process.env.BALANCE_SCREEN&&engine===chromium&&locale==="zh-TW")
          await page.screenshot({path:process.env.BALANCE_SCREEN,fullPage:true});
        await page.click("#copy");
        await compareExport(breakdown);
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.selectOption("#period","gaps");
        assert(await page.isHidden("#breakdownBox"));
        await page.selectOption("#period","day");
        assert(await page.isChecked("#breakdown"));
        await page.uncheck("#breakdown");
        await page.click("#copy");
        assert.deepEqual((await page.evaluate(()=>window.report)).split("\n").at(-1).split("\t").slice(-2),["14:00","-0:15"]);
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.selectOption("#period","week");
        assert.equal(await page.inputValue("#target"),"");
        await page.fill("#target","13:45");
        assert.equal(await page.textContent("tbody td:last-child"),"0:00");
        await page.selectOption("#weekStart","3");
        const starts=()=>page.locator("tbody tr td:first-child").allTextContents();
        assert.deepEqual(await starts(),["2024-12-25","2025-01-01"]);
        await page.selectOption("#period","cycle");
        assert.equal(await page.inputValue("#cycleDays"),"14");
        assert.equal(await page.inputValue("#cycleStart"),night.date);
        await page.fill("#cycleStart","2025-01-01");
        await page.fill("#target","7:00");
        assert.deepEqual(await starts(),["2024-12-18","2025-01-01"]);
        assert.match(await page.textContent("#balance"),/-0:15$/);
        await page.check("#breakdown");
        assert.match(await page.innerText("#breakdownBox output"),/0:30 .*0:45$/);
        await page.click("#copy");
        await compareExport({...breakdown,group_by:"cycle",cycle_days:14,cycle_start:"2025-01-01"});
        await page.uncheck("#breakdown");
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.click("#copy");
        await compareExport({group_by:"cycle",cycle_days:14,cycle_start:"2025-01-01",target_minutes:420,shifts:[night,morning]});
        const cycleLines=(await page.evaluate(()=>window.report)).split("\n");
        assert.equal(cycleLines[2],"2024-12-18\t1\t30\t7:30\t7:00\t+0:30");
        for(const bad of ["","32","0","1.5"]){
          await page.fill("#cycleDays",bad);
          assert(await page.isDisabled("#copy") && await page.isHidden("#groups"));
        }
        await page.fill("#cycleDays","7");
        assert.deepEqual(await starts(),["2024-12-25","2025-01-01"]);
        await page.fill("#cycleStart","");
        assert(await page.isDisabled("#copy"));
        await page.fill("#cycleStart","2025-01-01");
        await page.selectOption("#period","week");
        assert.equal(await page.inputValue("#weekStart"),"3");
        assert.equal(await page.inputValue("#target"),"13:45");
        await page.selectOption("#period","day");
        assert.equal(await page.inputValue("#target"),"7:00");
        for(const invalid of ["0:00","24:01","7:60"]){
          await page.fill("#target",invalid);
          assert(await page.isDisabled("#copy") && await page.isHidden("#groups"));
        }
        await page.fill("#target","");
        assert.equal(await page.locator("tbody progress").count(),0);
        assert(await page.isEnabled("#copy"));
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
        for(const input of badCsv){
          await page.fill("#data",input);
          await page.click("#replace");
          assert(await page.textContent("#pasteBox [role=alert]"));
          assert.equal(await page.textContent("#net"),"6:15");
        }
        await page.fill("#data",csvInput);
        await page.click("#replace");
        assert.equal(await page.textContent("#net"),"13:45");
        await page.click("#paste");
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
        const early=page.locator(".earlyBreak input").first();
        await early.fill("31");
        assert(await page.isDisabled("#copy"));
        await early.fill("0");
        await page.click("#copy");
        await compareExport([{...night,break_before_midnight:0},morning]);
        const saved=(await page.evaluate(()=>window.report)).split("\n").slice(1).join("\n");
        assert.equal(JSON.parse(run(["--timesheet","-"],saved)).shifts[0].break_before_midnight,0);
        await page.selectOption("#format","CSV");
        await page.click("#copy");
        const csvText=run(["--timesheet","--csv",locale.split("-")[0],"-"],saved).trimEnd();
        assert.equal(await page.evaluate(()=>window.report),"clip\n"+csvText);
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        if(process.env.SHOT&&engine===chromium&&locale==="zh-TW")await page.screenshot({path:process.env.SHOT});
        await page.selectOption("#format","TSV");
        await page.click("#paste");
        await page.fill("#data",csvText);
        await page.click("#replace");
        assert.equal(await early.inputValue(),"0");
        await page.selectOption("#period","day");
        await page.selectOption("#nightMode","split");
        assert.deepEqual(await page.locator("tbody tr").evaluateAll(rs=>rs.map(r=>r.cells[2].textContent)),["0","30"]);
        await early.fill("");
        assert.deepEqual(await page.locator("tbody tr").evaluateAll(rs=>rs.map(r=>r.cells[2].textContent)),["8","22"]);
        if(locale==="zh-TW"){
          await page.selectOption("#period","year");
          await page.fill("#target","");
          await page.click("#paste");
          await page.fill("#data",engine===webkit?fullCSV:fullTable);
          await page.click("#replace");
          assert.equal(await page.locator(".row").count(),366);
          assert.equal(await page.textContent("#net"),"2928:00");
          assert(await page.isDisabled("#add") && await page.isDisabled("#next"));
          await page.click("#copy");
          await compareExport(fullYear);
          await page.click("#paste");
          await page.fill("#data","2025-01-01\t09:00\t10:00");
          await page.click("#merge");
          assert.equal(await page.locator(".row").count(),366);
          assert.match(await page.textContent("#pasteBox [role=alert]"),/366/);
        }
        assert.deepEqual(errors,[]);
        await page.close();
      }
      console.log(engine.name(),"四語介面、窄視窗、複製隔日、重疊提示和表格輸出通過");
    }finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
