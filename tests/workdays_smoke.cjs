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
assert.equal(calc(span).by_weekday,undefined);
span.by_weekday=true;
span.month_page=1;
const request=JSON.stringify(span),result=calc(span);
assert.deepEqual(result.by_weekday.map(r=>r.working_days),[1,1,1,0,1,1,0]);
assert.deepEqual(calc({start:"2024-03-04",offset:-2,by_weekday:true}).by_weekday.map(r=>r.calendar_days),[0,0,0,1,1,1,1]);
assert.ok(calc({start:span.start,offset:0,by_weekday:true}).by_weekday.every(r=>!r.calendar_days&&!r.working_days));
const breakdown=r=>r.monthly.rows.map(x=>[x.month,x.working_days,x.days_off,x.calendar_days]);
assert.deepEqual(breakdown(result),[["2024-02",3,1,4],["2024-03",2,1,3]]);
const back=calc({start:"2024-03-04",offset:-2,month_page:1});
assert.deepEqual(breakdown(back),[["2024-02",1,0,1],["2024-03",1,2,3]]);
assert.equal(back.monthly.rows[1].end,"2024-03-03");
assert.deepEqual(calc({start:"2024-03-04",offset:0,month_page:1}).monthly.rows,[]);
assert.deepEqual(breakdown(calc({start:"2024-12-31",offset:1,month_page:1})),[["2025-01",1,0,1]]);
const long={start:"0001-01-01",end:"9999-12-31",weekend:[],month_page:9999};
assert.equal(calc({...long,by_weekday:true}).by_weekday.reduce((n,r)=>n+r.working_days,0),3652059);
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
assert.deepEqual(shifts.longest_work,{start:"2024-02-29",end:"2024-03-02",days:3});
assert.deepEqual(shifts.longest_rest,{start:"2024-02-27",end:"2024-02-28",days:2});
assert.deepEqual(back.longest_rest,{start:"2024-03-02",end:"2024-03-03",days:2});
assert.deepEqual(calc(long).longest_work,{start:long.start,end:long.end,days:3652059});
assert.equal(calc(long).longest_rest,null);
for(const key of ["longest_work","longest_rest"])assert.equal(calc({start:span.start,offset:0})[key],null);
// 逐日核對跨週期跳算、起點早於錨點、同長取最早及例外日銜接。
const leaveQuery={...span,leave_budget:2};
const blocked={...leaveQuery,leave_exclude:["2024-03-02","2024-03-02","2024-03-06"]};
const suggestion=calc(blocked);
assert.deepEqual(suggestion.leave_plan,{start:"2024-02-27",end:"2024-02-29",days:3,leave_days:2,leave_dates:["2024-02-27","2024-02-28"]});
assert.deepEqual(suggestion,{...calc(leaveQuery),leave_plan:suggestion.leave_plan});
assert.equal(calc({...blocked,leave_include:["2024-03-01","2024-03-03"]}).leave_plan,null);
assert.equal(calc({start:"2024-03-04",offset:-2,leave_budget:0,leave_exclude:["2024-03-02"]}).leave_plan.days,1);
assert.equal(calc({...long,leave_budget:1,leave_exclude:[long.start]}).leave_plan.start,"0001-01-02");
for(const bad of [{...span,leave_exclude:["2024-02-27"]},{...leaveQuery,leave_exclude:["2024-02-30"]}]){
  assert.notEqual(spawnSync(bin,["--workdays",JSON.stringify(bad)]).status,0);
}
const fixed={...leaveQuery,leave_include:["2024-02-26","2024-02-27"]};
assert.deepEqual(calc(fixed).leave_plan,{days:2,start:"2024-02-26",end:"2024-02-27",leave_days:2,leave_dates:fixed.leave_include});
assert.equal(calc({...fixed,leave_budget:1}).leave_plan,null);
assert.equal(calc({...long,leave_budget:1,leave_include:["5000-01-01"]}).leave_plan.start,"5000-01-01");
assert.equal(calc({start:"2024-03-04",offset:-2,leave_budget:0,leave_include:["2024-03-03"]}).leave_plan.days,2);
for(const leave_include of [[],["2024-02-30"],["2024-02-25"],["2024-03-04"],[...fixed.leave_include].reverse(),[...fixed.leave_include,span.end]]){
  assert.notEqual(spawnSync(bin,["--workdays",JSON.stringify({...fixed,leave_include})]).status,0);
}
assert.notEqual(spawnSync(bin,["--workdays",JSON.stringify({...fixed,leave_budget:undefined})]).status,0);
assert.deepEqual(calc(leaveQuery).leave_plan,{days:4,start:"2024-02-29",end:"2024-03-03",leave_days:2,leave_dates:["2024-03-01","2024-03-02"]});
assert.equal(calc({start:span.start,offset:0,leave_budget:5}).leave_plan,null);
assert.equal(calc({...long,leave_budget:0}).leave_plan,null);
assert.equal(calc({...long,leave_budget:31}).leave_plan.end,"0001-01-31");
assert.equal(calc({start:"2024-03-04",offset:-2,leave_budget:1}).leave_plan.start,"2024-03-01");
for(const leave_budget of [-1,32,1.5])assert.notEqual(spawnSync(bin,["--workdays",JSON.stringify({...span,leave_budget})]).status,0);
for(const pattern of ["10","01","111","1011","00110","1"+"0".repeat(30),"1110001001011"]){
  const date=i=>new Date(Date.UTC(2024,0,i+1)).toISOString().slice(0,10);
  const off=[0,15,160,161,365],on=[12,13,151,152,153,364];
  const r=calc({start:date(0),end:date(365),by_weekday:true,cycle:{anchor:date(130),pattern},
    holidays:off.map(date),workdays:on.map(date)});
  const weekdays=Array.from({length:7},(_,i)=>({weekday:i+1,scheduled_days:0,working_days:0,calendar_days:0,days_off:0}));
  const schedule=[];
  const best={longest_work:null,longest_rest:null};
  let last,days=0;
  for(let i=0;i<=365;i++){
    const regular=pattern[((i-130)%pattern.length+pattern.length)%pattern.length]==="1";
    const key=on.includes(i)||(regular&&!off.includes(i))?"longest_work":"longest_rest";
    const row=weekdays[i%7];
    row.calendar_days++;
    row.scheduled_days+=Number(regular);
    row[key==="longest_work"?"working_days":"days_off"]++;
    schedule.push(key==="longest_work");
    days=last===key?days+1:1;
    last=key;
    if(days>(best[key]?.days||0))best[key]={days,start:date(i-days+1),end:date(i)};
  }
  assert.deepEqual(r.by_weekday,weekdays,pattern);
  for(const key in best)assert.deepEqual(r[key],best[key],pattern);
  // 獨立窮舉每個可能起點，驗證長區段略過週期後仍得到相同建議。
  for(const leave_budget of [0,1,3,31])for(const required of [[],[91],[151,153],[160,161],[365]])for(const avoid of [[],[0,4,90,151,152,200,365]]){
    let plan=null;
    for(let i=0;i<schedule.length;i++){
      const dates=[];
      for(let j=i;j<schedule.length;j++){
        if(avoid.includes(j))break;
        if(schedule[j])dates.push(date(j));
        if(dates.length>leave_budget)break;
        if(required.length&&(i>required[0]||j<required.at(-1)))continue;
        if(!plan||j-i+1>plan.days||(j-i+1===plan.days&&dates.length<plan.leave_days))
          plan={start:date(i),end:date(j),days:j-i+1,leave_days:dates.length,leave_dates:[...dates]};
      }
    }
    const observed=calc({start:date(0),end:date(365),cycle:{anchor:date(130),pattern},holidays:off.map(date),workdays:on.map(date),leave_budget,leave_exclude:avoid.map(date),leave_include:required.length?required.map(date):undefined});
    assert.deepEqual(observed.leave_plan,plan,pattern);
  }
}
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
const weekQuery={start:"2020-12-30",end:"2021-01-05",week_page:1,holidays:["2021-01-01"],workdays:["2021-01-02"]};
const weekly=calc(weekQuery);
assert.deepEqual(weekly.weekly.rows,[
  {week:"2020-W53",start:"2020-12-30",end:"2021-01-03",working_days:3,days_off:2,calendar_days:5},
  {week:"2021-W01",start:"2021-01-04",end:"2021-01-05",working_days:2,days_off:0,calendar_days:2}
]);
assert.deepEqual(calc({start:"2021-01-05",offset:-2,week_page:1}).weekly.rows.map(r=>r.calendar_days),[3,1]);
assert.deepEqual(calc({start:"2021-01-05",offset:0,week_page:1}).weekly.rows,[]);
const allWeeks={start:long.start,end:long.end,week_page:1};
const firstWeek=calc(allWeeks).weekly;
assert.equal(firstWeek.rows[0].week,"0001-W01");
assert.equal(firstWeek.total_weeks,Math.ceil(3652059/7));
assert.equal(calc({...allWeeks,week_page:firstWeek.pages}).weekly.rows.at(-1).end,long.end);
for(const bad of [{week_page:0},{week_page:2},{month_page:1}]){
  assert.notEqual(spawnSync(bin,["--workdays",JSON.stringify({...weekQuery,...bad})]).status,0);
}
const ordinalQuery={...weekQuery,nth_workday:-1};
const dates=rows=>rows.map(r=>r.workday_date);
assert.deepEqual(dates(calc(ordinalQuery).weekly.rows),["2021-01-02","2021-01-05"]);
assert.deepEqual(dates(calc({...weekQuery,nth_workday:3}).weekly.rows),["2021-01-02",null]);
assert.deepEqual(dates(calc({...rotating,nth_workday:-1}).monthly.rows),["2024-02-29","2024-03-02"]);
assert.deepEqual(dates(calc({...rotating,nth_workday:1}).monthly.rows),["2024-02-26","2024-03-01"]);
assert.deepEqual(dates(calc({start:"2024-03-04",offset:-2,month_page:1,nth_workday:-1}).monthly.rows),["2024-02-29","2024-03-01"]);
assert.deepEqual(dates(calc({start:"2024-03-02",end:"2024-03-03",month_page:1,nth_workday:1}).monthly.rows),[null]);
assert.equal(calc({...long,nth_workday:31}).monthly.rows.at(-1).workday_date,long.end);
for(const bad of [{nth_workday:0},{nth_workday:-8},{nth_workday:-2147483648},{nth_workday:1,week_page:undefined},{nth_workday:32,week_page:undefined,month_page:1}]){
  assert.notEqual(spawnSync(bin,["--workdays",JSON.stringify({...weekQuery,...bad})]).status,0);
}
const cross={start:"2023-12-29",end:"2024-04-02",holidays:["2024-03-29"],workdays:["2024-03-30"],nth_workday:-1};
const quarterRequest={...cross,quarter_page:1},yearRequest={...cross,year_page:1};
const quarters=calc(quarterRequest),years=calc(yearRequest);
assert.deepEqual(quarters.quarterly.rows.map(r=>[r.quarter,r.working_days,r.days_off,r.workday_date]),
  [["2023-Q4",1,2,"2023-12-29"],["2024-Q1",65,26,"2024-03-30"],["2024-Q2",2,0,"2024-04-02"]]);
assert.deepEqual(years.yearly.rows.map(r=>[r.year,r.working_days,r.calendar_days]),[["2023",1,3],["2024",67,93]]);
assert.equal(calc({start:"2024-01-01",end:"2024-12-31",weekend:[],year_page:1,nth_workday:366}).yearly.rows[0].workday_date,"2024-12-31");
assert.deepEqual(dates(calc({start:"2024-04-02",offset:-2,quarter_page:1,nth_workday:-1}).quarterly.rows),["2024-03-29","2024-04-01"]);
for(const [period,section,total] of [["quarter","quarterly",39996],["year","yearly",9999]]){
  const args={start:long.start,end:long.end,[period+"_page"]:1};
  const first=calc(args)[section];
  assert.equal(first["total_"+period+"s"],total);
  assert.equal(first.rows[0].start,long.start);
  assert.equal(calc({...args,[period+"_page"]:first.pages})[section].rows.at(-1).end,long.end);
  assert.deepEqual(calc({start:cross.start,offset:0,[period+"_page"]:1})[section].rows,[]);
  const request={...cross,cycle,[period+"_page"]:1};
  const response=calc(request);
  assert.equal(response[section].rows.reduce((n,row)=>n+row.working_days,0),response.working_days);
  assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify({request:JSON.stringify(request)})])),response);
}
for(const bad of [{quarter_page:1,year_page:1},{year_page:1,month_page:1},{quarter_page:1,nth_workday:93},{year_page:1,nth_workday:-367},{quarter_page:0},{year_page:2}]){
  assert.notEqual(spawnSync(bin,["--workdays",JSON.stringify({...cross,...bad})]).status,0);
}
for(const q of ["每季工作日","annual workdays","四半期の営業日","분기별 영업일"])
  assert.equal(JSON.parse(run(["--find-tools",q,"--limit","1","--json"])).matches[0].tool.name,name);
for(const [request,result] of [[JSON.stringify(quarterRequest),quarters],[JSON.stringify(yearRequest),years],[JSON.stringify(blocked),suggestion],[JSON.stringify(fixed),calc(fixed)],[JSON.stringify(leaveQuery),calc(leaveQuery)],[JSON.stringify(ordinalQuery),calc(ordinalQuery)],[JSON.stringify(weekQuery),weekly],[JSON.stringify(rotating),shifts],[JSON.stringify(span),calc(span)]]){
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
        await page.click("#weekday-report summary");
        const report=page.locator("#weekday-report tbody tr");
        await report.first().waitFor();
        assert.deepEqual(await report.evaluateAll(rows=>rows.map(row=>Array.from(row.cells).slice(1).map(cell=>Number(cell.textContent)))),
          result.by_weekday.map(r=>[r.scheduled_days,r.working_days,r.days_off]));
        assert.equal(await page.locator("#weekday-report .changed").count(),2);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.click("#weekday-report summary");
        await page.click("#planner summary");
        await page.selectOption("#leave-budget","2");
        assert.deepEqual(await page.locator("#leave-dates button").allTextContents(),["2024-03-01","2024-03-02"]);
        await page.fill("#leave-exclude","2024-03-02，2024-03-02");
        assert.deepEqual(await page.locator("#leave-dates button").allTextContents(),suggestion.leave_plan.leave_dates);
        await total(5);
        await page.fill("#leave-exclude","2024-02-30");
        assert.equal(await page.locator("#leave-result button").count(),0);
        await page.check("#leave-required");
        await page.fill("#leave-exclude","2024-02-26");
        await page.fill("#leave-first","2024-02-26");
        assert.equal(await page.locator("#leave-result button").count(),0);
        await page.fill("#leave-exclude","");
        await page.fill("#leave-first","2024-02-26");
        assert.deepEqual(await page.locator("#leave-dates button").allTextContents(),fixed.leave_include);
        await page.fill("#leave-last","2024-02-27");
        assert.deepEqual(await page.locator("#leave-dates button").allTextContents(),fixed.leave_include);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.fill("#leave-last","2024-02-28");
        assert.equal(await page.locator("#leave-result button").count(),0);
        await page.fill("#leave-first","2024-03-01");
        assert.equal(await page.locator("#leave-result button").count(),0);
        await page.uncheck("#leave-required");
        assert.deepEqual(await page.locator("#leave-dates button").allTextContents(),["2024-03-01","2024-03-02"]);
        await page.click("#leave-dates button:last-child");
        assert.equal(await page.evaluate(()=>document.activeElement.dataset.date),"2024-03-02");
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.selectOption("#leave-budget","0");
        assert.equal(await page.locator("#leave-dates button").count(),0);
        await page.click("#planner summary");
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
        const streaks=page.locator("#streaks button");
        for(const [i,r] of [shifts.longest_work,shifts.longest_rest].entries()){
          assert((await streaks.nth(i).textContent()).endsWith(r.start+" – "+r.end));
          await streaks.nth(i).click();
          assert.equal(await page.evaluate(()=>document.activeElement.dataset.date),r.start);
        }
        const due=()=>page.locator("#months .due").allTextContents();
        await page.selectOption("#direction","-1");
        assert.deepEqual(await due(),["2024-02-29","2024-03-02"]);
        await page.click("#months tr:last-child .due");
        assert.equal(await page.evaluate(()=>document.activeElement.dataset.date),"2024-03-02");
        await page.selectOption("#direction","1");
        assert.deepEqual(await due(),["2024-02-26","2024-03-01"]);
        await page.selectOption("#rank","31");
        assert.deepEqual(await due(),["—","—"]);
        await page.selectOption("#direction","0");
        await page.selectOption("#grouping","week");
        assert.deepEqual(await monthly(),[["2024-W09",4,3,7]]);
        await page.fill("#end","2024-05-20");
        await page.click("#later");
        assert.equal((await monthly())[0][0],"2024-W21");
        await page.selectOption("#grouping","month");
        assert.equal((await monthly())[0][0],"2024-02");
        await page.fill("#end",span.end);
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
        await page.selectOption("#mode","range");
        await page.selectOption("#schedule","week");
        await page.click("#week button:last-child");
        await page.fill("#start",weekQuery.start);
        await page.fill("#end",weekQuery.end);
        await page.fill("#holidays",weekQuery.holidays[0]);
        await page.fill("#workdays",weekQuery.workdays[0]);
        await page.selectOption("#grouping","week");
        assert.deepEqual(await monthly(),[["2020-W53",3,2,5],["2021-W01",2,0,2]]);
        await page.click("#months button");
        assert.equal(await page.evaluate(()=>document.activeElement.dataset.date),weekQuery.start);
        await page.selectOption("#direction","-1");
        assert.equal(await page.locator("#rank option").count(),7);
        assert.deepEqual(await due(),["2021-01-02","2021-01-05"]);
        await page.selectOption("#rank","3");
        assert.deepEqual(await due(),["2020-12-30","—"]);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.fill("#start",cross.start);
        await page.fill("#end",cross.end);
        await page.fill("#holidays",cross.holidays[0]);
        await page.fill("#workdays",cross.workdays[0]);
        await page.selectOption("#rank","1");
        for(const [mode,limit,rows] of [["quarter",92,quarters.quarterly.rows],["year",366,years.yearly.rows]]){
          await page.selectOption("#grouping",mode);
          assert.equal(await page.locator("#rank option").count(),limit);
          assert.deepEqual(await due(),dates(rows));
          assert.deepEqual(await page.locator("#months th button:first-child").allTextContents(),rows.map(r=>r[mode]));
          assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
          await page.selectOption("#rank",String(limit));
          assert.deepEqual(await due(),rows.map(()=>"—"));
          await page.selectOption("#rank","1");
          await page.selectOption("#direction","0");
          assert.deepEqual(await monthly(),rows.map(r=>[r[mode],r.working_days,r.days_off,r.calendar_days]));
          await page.selectOption("#direction","-1");
          if(process.argv[3]&&locale==="zh-TW"&&engine===chromium)
            await page.locator("#monthly").screenshot({path:process.argv[3]+"/"+mode+".png"});
        }
        await page.selectOption("#grouping","quarter");
        await page.click("#months tr:nth-child(2) .due");
        assert.equal(await page.evaluate(()=>document.activeElement.dataset.date),"2024-03-30");
        assert.deepEqual(errors,[]);
        await page.close();
      }
      console.log(engine.name(),"四語、窄視窗、月曆切換與日期推算通過");
    }finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
