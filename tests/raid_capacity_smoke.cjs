"use strict";
const assert=require("node:assert/strict");
const {execFileSync,spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const bin=process.argv[2],name="raid_capacity";
const run=(args,input)=>execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32*1024*1024});
const {view}=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="utilities.raid-capacity").package);
const req={size:"4",unit:"TB",drives:5,spares:1};
const quote=change=>JSON.parse(run(["--raid-capacity","-"],JSON.stringify({...req,...change})));
const result=quote({});
assert.deepEqual(result.levels.map(l=>[l.level,l.usable,l.usable_tib]),[
 [0,"16.000","14.552"],[1,"4.000","3.638"],[5,"12.000","10.914"],[6,"8.000","7.276"],[10,"8.000","7.276"]]);
assert.equal(result.raw,"20.000");
assert.equal(result.reserved,"4.000");
assert.equal(quote({unit:"GiB",size:"512"}).levels[0].usable_tib,"2.000");
assert.equal(quote({unit:"GB",size:"1000"}).levels[1].usable_tib,"0.909");
assert.equal(quote({unit:"TiB",size:"999999999.999",spares:0,drives:128}).levels[0].usable_tib,"127999999999.872");
assert.deepEqual(quote({spares:0}).levels.map(l=>l.level),[0,1,5,6]);
assert.deepEqual(quote({spares:3}).levels.map(l=>l.level),[0,1]);
const mixed={...req,additional:[{size:"8",drives:3,spares:1}]};
const report=quote(mixed);
assert.equal(report.raw,"44.000");assert.equal(report.member_size,"4.000");
assert.equal(report.reserved,"12.000");assert.equal(report.unused,"8.000");
assert.equal(report.active_drives,6);
assert.equal(report.levels.find(l=>l.level===5).usable,"20.000");
for(const l of report.levels)assert.equal(+l.usable + +l.redundancy + +report.reserved + +report.unused,+report.raw);
assert.equal(quote({additional:[{size:"2.125",drives:1}]}).unused,"7.500");
assert.equal(quote({additional:[{size:"8",drives:1,spares:1}]}).unused,"0.000");
assert.equal(quote({drives:1,spares:0,additional:[{size:"4",drives:127}]}).active_drives,128);
const grouped={...req,parity_groups:2,additional:[{size:"8",drives:5,spares:1}]};
const paired=quote(grouped);
assert.deepEqual(paired.levels.slice(-2).map(l=>[l.level,l.parity_groups,l.drives_per_group,l.usable,l.redundancy]),
 [[50,2,4,"24.000","8.000"],[60,2,4,"16.000","16.000"]]);
for(const l of paired.levels)assert.equal(+l.usable + +l.redundancy + +paired.reserved + +paired.unused,+paired.raw);
assert.deepEqual(quote({...mixed,parity_groups:2}).levels.map(l=>l.level),[0,1,5,6,10,50]);
assert.equal(quote({drives:128,spares:0,parity_groups:32}).levels.at(-1).data_drives,64);
assert.equal(quote({drives:127,parity_groups:42}).levels.at(-1).data_drives,84);
const goal={...grouped,target:"24.001"},planned=quote(goal);
assert(!("target" in paired));
assert.deepEqual(planned.levels.map(l=>[l.level,l.meets_target,l.shortfall,l.additional_drives]),[
 [0,true,"0.000",0],[1,false,"20.001",null],[5,true,"0.000",0],[6,false,"0.001",1],
 [10,false,"8.001",6],[50,false,"0.001",2],[60,false,"8.001",4]]);
assert.equal(quote({target:"4"}).levels[1].additional_drives,0);
assert.equal(quote({target:"508.001",drives:128}).levels[0].additional_drives,null);
assert.equal(quote({target:"127999999999.872",drives:128,spares:0,size:"999999999.999"}).levels[0].meets_target,true);
for(const bad of [...["0","-1","0.0001","1234567890123","1e2",4].map(target=>({target})),{parity_groups:2},{drives:8,parity_groups:2},...[0,1,255,2.5,"2"].map(parity_groups=>({drives:9,parity_groups})),{additional:[{size:"8",drives:124}]},{additional:[{size:"3",drives:1,spares:1}]},
 {additional:Array(16).fill({size:"8",drives:1})},{additional:[{size:"8",drives:1,spares:2}]},
 {additional:[{size:"8",drives:1,unit:"GB"}]},{size:"0"},{size:"4.0001"},{size:"1e3"},{unit:"MB"},{drives:0},{drives:129},{spares:4},{spares:-1}]){
 assert.notEqual(spawnSync(bin,["--raid-capacity",JSON.stringify({...req,...bad})]).status,0);
}
for(const [input,expected] of [[req,result],[mixed,report],[grouped,paired],[goal,planned]]){
const args={request:JSON.stringify(input)};
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(args)])),expected);
for(const q of ["app:磁碟陣列容量","raid capacity","磁碟陣列容量","混合容量 RAID","mixed drive sizes","RAID 50","raid60","RAID 擴充試算","raid expansion"]){
 assert.equal(JSON.parse(run(["--find-tools",q,"--json","--limit","1"])).matches[0].tool.name,name);
}
for(const mode of [["--allow",name],["--allow",name,"--defer-tools"],["--desktop-agent"]]){
 const params={name,arguments:args};
 const messages=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},{method:"tools/call",id:2,params:mode.includes("--defer-tools")?{name:"agenticos.call",arguments:params}:params}];
 const reply=run(["--mcp",...mode],messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
 assert.deepEqual(JSON.parse(reply.trim().split("\n").pop()).result.structuredContent,expected);
}
}
(async()=>{for(const engine of [chromium,webkit]){
 const b=await engine.launch(engine===webkit&&process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
 try{for(const locale of ["zh-TW","en","ja","ko"]){
  const page=await b.newPage({locale,viewport:{width:840,height:620}});
  page.setDefaultTimeout(3000);
  const errors=[];page.on("pageerror",e=>errors.push(e.message));
  await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
  await page.addScriptTag({content:view.script});
  assert.equal(await page.locator(".track").count(),5);
  assert(await page.evaluate(()=>document.documentElement.scrollHeight<=innerHeight));
  if(process.env.SHOT&&locale==="zh-TW"&&engine===chromium)await page.screenshot({path:process.env.SHOT});
  await page.evaluate(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage(text){window.report=text;return "OK"}}}}}));
  await page.click("#add");
  const extra=page.locator(".group input");
  await extra.nth(1).fill("3");await extra.nth(2).fill("1");
  assert((await page.innerText("#total strong")).includes("44.000"));
  assert((await page.innerText("#allocation")).includes("8.000"));
  const fraction=await page.locator(".track").first().evaluate(el=>el.lastChild.getBoundingClientRect().width/el.getBoundingClientRect().width);
  assert(Math.abs(fraction-8/44)<0.001);
  if(process.env.MIXED_SHOT&&locale==="zh-TW"&&engine===chromium)await page.screenshot({path:process.env.MIXED_SHOT,fullPage:true});
  await page.click("#copy");
  assert.deepEqual((await page.evaluate(()=>window.report)).split("\n").slice(4),
   report.levels.map(l=>[l.level,l.usable,l.usable_tib,l.redundancy,report.reserved,report.unused].join("\t")));
  await page.setViewportSize({width:340,height:650});
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.selectOption("#parity","2");
  assert.equal(await page.locator(".track").count(),6);
  assert.equal(await page.locator(".reason").count(),1);
  await extra.nth(1).fill("5");
  assert.equal(await page.locator(".track").count(),7);
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.click("#copy");
  const groupedLines=(await page.evaluate(()=>window.report)).split("\n");
  assert.deepEqual(groupedLines[3].split("\t").filter((_,i)=>i%2===0),["RAID 50 / 60","2","4"]);
  assert.deepEqual(groupedLines.slice(5),paired.levels.map(l=>[l.level,l.usable,l.usable_tib,l.redundancy,paired.reserved,paired.unused].join("\t")));
  if(process.env.SHOT&&locale==="zh-TW"&&engine===chromium){
   await page.setViewportSize({width:840,height:800});
   await page.screenshot({path:process.env.SHOT,fullPage:true});
   await page.setViewportSize({width:340,height:650});
  }
  await page.fill("#target",goal.target);
  assert.equal(await page.locator(".plan.met").count(),2);
  assert(await page.locator(".amount").evaluateAll(nodes=>nodes.length===7&&nodes.every(n=>getComputedStyle(n).textAlign==="right")));
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.click("#copy");
  const rows=(await page.evaluate(()=>window.report)).split("\n").slice(-7);
  for(const [i,l] of planned.levels.entries()){
   const values=rows[i].split("\t");
   assert.equal(values.at(-2),l.shortfall);
   if(l.additional_drives===null)assert(Number.isNaN(Number(values.at(-1))));
   else assert.equal(values.at(-1),String(l.additional_drives));
  }
  if(locale==="zh-TW"&&process.env.TARGET_SHOT&&engine===chromium){
   await page.setViewportSize({width:920,height:900});
   await page.screenshot({path:process.env.TARGET_SHOT,fullPage:true});
   await page.setViewportSize({width:340,height:650});
  }
  await page.fill("#target","4.0001");
  assert(await page.isDisabled("#copy")&&await page.isHidden("#panel"));
  await page.fill("#target","");
  assert.equal(await page.locator(".plan").count(),0);
  await extra.nth(1).fill("4");
  assert(await page.isDisabled("#parity"));
  assert.equal(await page.inputValue("#parity"),"0");
  await extra.nth(1).fill("3");
  assert.equal(await page.inputValue("#parity"),"2");
  await extra.first().fill("3");await extra.nth(2).fill("3");
  assert(await page.isDisabled("#copy"));
  await extra.nth(2).fill("0");
  assert((await page.innerText("#allocation")).includes("4.000"));
  await page.click(".group button");
  assert(await page.isHidden("#allocation"));
  await page.setViewportSize({width:340,height:650});
  for(const unit of ["GB","TB","GiB","TiB"]){
   await page.selectOption("#unit",unit);
   await page.click("#copy");
   const lines=(await page.evaluate(()=>window.report)).split("\n").slice(3);
   const expected=quote({unit});
   assert.deepEqual(lines,expected.levels.map(l=>[l.level,l.usable,l.usable_tib,l.redundancy,expected.reserved].join("\t")));
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  }
  await page.fill("#spares","0");
  assert.equal(await page.locator(".reason").count(),1);
  await page.fill("#spares","4");
  assert(await page.isDisabled("#copy")&&await page.isHidden("#panel"));
  await page.fill("#target","12");
  await page.click("#reset");
  assert.equal(await page.inputValue("#target"),"");
  assert.equal(await page.inputValue("#unit"),"TB");
  assert(await page.isEnabled("#copy"));
  await page.fill("#drives","13");
  assert.equal(await page.inputValue("#parity"),"0");
  assert.deepEqual(await page.locator("#parity option").evaluateAll(nodes=>nodes.map(o=>o.value)),["0","2","3","4"]);
  assert.deepEqual(errors,[]);await page.close();
  console.log(engine.name(),locale,"通過");
 }}finally{await b.close()}
}})().catch(e=>{console.error(e);process.exitCode=1});
