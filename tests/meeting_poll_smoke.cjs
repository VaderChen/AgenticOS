"use strict";
const assert=require("node:assert/strict"),{execFileSync,spawnSync}=require("node:child_process");
const bin=process.argv[2],name="meeting_poll";
const run=(args,input)=>execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32*1024*1024});
const poll=req=>JSON.parse(run(["--meeting-poll","-"],JSON.stringify(req)));
const req={slots:["A","B","C","D"],people:[{name:"甲",votes:"YY?N",required:true},{name:"乙",votes:"YY-Y"}]};
const answer=poll(req);
assert.deepEqual(answer.recommended,[0,1]);
assert.deepEqual(answer.items.map(i=>i.status),["ready","ready","waiting","unavailable"]);
const full={slots:Array.from({length:12},(_,i)=>String(i)),minimum:64,
 people:Array.from({length:64},(_,i)=>({name:String(i),votes:"y".repeat(12)}))};
assert.equal(poll(full).recommended.length,12);
for(const invalid of [
 {...full,slots:[...full.slots,"extra"]},
 {...full,people:[...full.people,{name:"extra",votes:"Y".repeat(12)}]},
 {...req,minimum:0},{...req,minimum:3},{...req,slots:["A"," A ","B","D"]},
 {...req,people:[req.people[0],req.people[0]]},
 {...req,people:[{name:"甲".repeat(27),votes:"YYYY"}]},
 {...req,people:[{name:"甲",votes:"YYYY",required:"false"}]}
]){
 const out=spawnSync(bin,["--meeting-poll","-"],{input:JSON.stringify(invalid)});
 assert.ok(out.status>0);
}
for(const q of ["時段投票","Meeting Poll","日程投票","일정 투표","app:office.meeting-poll"]){
 const result=JSON.parse(run(["--find-tools",q,"--json","--limit","1"]));
 assert.equal(result.matches[0]?.tool.name,name,q);
}
const args={request:JSON.stringify(req)};
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(args)])),answer);
for(const mode of [["--allow",name],["--allow",name,"--defer-tools"],["--desktop-agent"]]){
 const params={name,arguments:args};
 const messages=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},{method:"tools/call",id:2,params:mode.includes("--defer-tools")?{name:"agenticos.call",arguments:params}:params}];
 const reply=run(["--mcp",...mode],messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
 assert.deepEqual(JSON.parse(reply.trim().split("\n").pop()).result.structuredContent,answer);
}
console.log("投票排名、工具探索及 MCP 通過");
if(process.env.CLI_ONLY)process.exit(0);
const {chromium,webkit}=require("playwright");
const {view}=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="office.meeting-poll").package);
const hash=require("node:crypto").createHash("sha256").update(JSON.stringify(view)).digest("hex");
assert(require("node:fs").readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n")
 .some(line=>line.startsWith("office.meeting-poll\t")&&line.endsWith("\t"+hash)));
const schedule=JSON.parse(run(["--meeting-windows","-"],JSON.stringify({
 at:"2026-11-01T00:00Z",minutes:30,days:1,
 people:[{name:"Sam",zone:"America/New_York",weekdays:"7",hours:"01:15-01:45"}]
})));
const template={slots:schedule.slots,people:schedule.people.map(p=>({name:p.name,votes:"-".repeat(schedule.slots.length)}))};
(async()=>{for(const engine of [chromium,webkit]){
 const executablePath=engine===webkit?process.env.WEBKIT_PATH:process.env.CHROMIUM_PATH;
 const browser=await engine.launch({executablePath});
 try{for(const locale of ["zh-TW","en","ja","ko"]){
  const page=await browser.newPage({locale,viewport:{width:940,height:660}});
  const errors=[];page.on("pageerror",e=>errors.push(e.message));
  page.on("request",r=>errors.push(r.url()));page.setDefaultTimeout(3000);
  await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
  await page.evaluate(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage(text){window.report=text;return "OK"}}}}}));
  await page.addScriptTag({content:require("node:fs").readFileSync("src/session/copy-only.js","utf8")+view.script});
  await page.click("#sample");
  async function check(){
   await page.click("#json");
   const data=JSON.parse((await page.evaluate(()=>window.report)).slice(5));
   const result=poll(data);
   const actual=await page.locator("#result tbody tr").evaluateAll(rows=>rows.map(row=>[
    ...Array.from(row.cells,c=>c.textContent).slice(0,5),row.lastChild.className,row.classList.contains("best")]));
   assert.deepEqual(actual,result.items.map(i=>[i.slot,...[i.yes,i.maybe,i.no,i.pending].map(String),i.status,result.recommended.includes(i.index)]));
  }
  if(process.env.SHOT&&locale==="zh-TW")await page.screenshot({path:process.env.SHOT});
  await check();
  await page.locator(".vote").first().click();
  await page.locator("input[type=checkbox]").nth(1).check();
  await page.locator("th input").first().fill("=1+2");
  await check();
  await page.click("#copy");
  assert.ok((await page.evaluate(()=>window.report)).includes("'=1+2"));
  await page.click("#slot");
  assert.ok(await page.isDisabled("#json"));
  await page.locator("th input").last().fill("=1+2");
  assert.ok(await page.isDisabled("#json"));
  await page.locator("th input").last().fill("D");
  await page.click("#person");
  await page.locator("tbody input[type=text]").last().fill("Z");
  await check();
  await page.locator("thead .remove").first().click();
  await page.locator("tbody .remove").last().click();
  await check();
  await page.click("#reset");
  assert.ok(await page.isDisabled("#copy"));
  await page.click("#importTitle");
  await page.fill("#importData",JSON.stringify(template));
  await page.click("#importApply");
  assert.equal(await page.locator(".vote").count(),2);
  assert.equal(await page.locator("th input").nth(1).inputValue(),schedule.slots[1]);
  await check();
  await page.click("#importTitle");
  for(const invalid of ["{",JSON.stringify({...template,slots:["A"," A "]}),
    JSON.stringify({...template,people:[{name:"Sam",votes:"Y"}]}),JSON.stringify({...template,minimum:0})]){
    await page.fill("#importData",invalid);
    await page.click("#importApply");
    assert(await page.innerText("#importError"));
    assert.equal(await page.locator("th input").first().inputValue(),schedule.slots[0]);
  }
  await page.fill("#importData",JSON.stringify(req));
  await page.click("#importApply");
  await check();
  assert.deepEqual(errors,[]);
  await page.close();
 }}finally{await browser.close()}
 console.log(engine.name()+" 四語時段投票與 CLI 排名一致");
}})().catch(e=>{console.error(e);process.exitCode=1});
