const assert=require("node:assert/strict"),{execFileSync}=require("node:child_process"),{chromium,webkit}=require("playwright");
const run=(args,input)=>execFileSync(process.argv[2],args,{input,encoding:"utf8",maxBuffer:16777216});
const pkg=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="utilities.bill-split").package);
const request=JSON.stringify({decimals:2,people:[{name:"A",paid:"10.01",shares:0},{name:"B",paid:"3.00",shares:1},{name:"C",paid:"0",shares:2}]});
const bill=JSON.parse(run(["--split-bill"],request));
assert.deepEqual(bill.transfers,[{from:"B",to:"A",amount:"1.34"},{from:"C",to:"A",amount:"8.67"}]);
const mixed=JSON.stringify({decimals:2,people:[{name:"A",paid:"10.01",shares:0,personal:"2"},{name:"B",paid:"3.00",shares:1,personal:"1.01"},{name:"C",paid:"0",shares:2}]});
const detailed=JSON.parse(run(["--split-bill"],mixed));
assert.equal(detailed.shared,"10.00");
assert.deepEqual(detailed.people.map(p=>[p.personal,p.shared,p.owed]),[["2.00","0.00","2.00"],["1.01","3.33","4.34"],["0.00","6.67","6.67"]]);
assert.equal("shared" in bill,false);
const exact=JSON.stringify({decimals:0,people:[{name:"A",paid:"100",shares:0,personal:"55"},{name:"B",paid:"0",shares:0,personal:"45"}]});
assert.equal(JSON.parse(run(["--split-bill"],exact)).transfers[0].amount,"45");
for(const error of [exact.replace('"55"','"56"'),exact.replace('"45"','"44"'),mixed.replace('"1.01"','"1.001"')]){
 const bad=require("node:child_process").spawnSync(process.argv[2],["--split-bill",error]);
 assert.equal(bad.status,1);
}
const groups=[{name:"飲料",amount:"1.01",members:["B","A"]},{name:"點心",amount:"2.99",members:["C","B"]}];
const grouped=JSON.stringify({...JSON.parse(mixed),groups});
const split=JSON.parse(run(["--split-bill"],grouped));
assert.equal(split.grouped,"4.00");
assert.equal(split.shared,"6.00");
assert.deepEqual(split.people.map(p=>[p.grouped,p.shared,p.owed]),[["0.51","0.00","2.51"],["2.00","2.00","5.01"],["1.49","4.00","5.49"]]);
assert.equal(JSON.parse(run(["--split-bill"],JSON.stringify({...JSON.parse(exact),people:[{name:"A",paid:"9",shares:0},{name:"B",paid:"0",shares:0}],groups:[{...groups[0],amount:"9"}]}))).people[0].owed,"5");
for(const invalid of [{members:["A"]},{members:["B","B"]},{members:["A","D"]},{amount:"0"},{amount:"10.01"},{name:" "}]){
 const bad=JSON.stringify({...JSON.parse(mixed),groups:[{...groups[0],...invalid}]});
 assert.equal(require("node:child_process").spawnSync(process.argv[2],["--split-bill",bad]).status,1);
}
const digest=require("node:crypto").createHash("sha256").update(JSON.stringify({type:"web",html:pkg.view.html,script:pkg.view.script})).digest("hex");
assert(require("node:fs").readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").some(line=>line.startsWith("utilities.bill-split\t")&&line.endsWith("\t"+digest)));
const reduced=JSON.stringify({decimals:0,reduce_transfers:true,
 people:[13,17,3,7].map((paid,i)=>({name:"ABCD"[i],paid:String(paid)}))});
const optimized=JSON.parse(run(["--split-bill"],reduced));
assert.deepEqual(optimized.settlement,{original:3,count:2,optimal:true});
assert.deepEqual(optimized.transfers,[{from:"C",to:"B",amount:"7"},{from:"D",to:"A",amount:"3"}]);
const paidRequest=payments=>JSON.stringify({...JSON.parse(request),payments});
const partial=paidRequest([{from:"B",to:"A",amount:"1"}]);
const remaining=JSON.parse(run(["--split-bill"],partial));
assert.equal(remaining.total,bill.total);
assert.deepEqual(remaining.people.map(p=>p.owed),bill.people.map(p=>p.owed));
assert.deepEqual(remaining.people.map(p=>p.net_sent),["-1.00","1.00","0.00"]);
assert.deepEqual(remaining.transfers,[{from:"B",to:"A",amount:"0.34"},bill.transfers[1]]);
assert.deepEqual(JSON.parse(run(["--split-bill"],paidRequest([...remaining.payments,...remaining.transfers]))).transfers,[]);
assert.deepEqual(JSON.parse(run(["--split-bill"],paidRequest([...bill.transfers,{from:"B",to:"A",amount:"0.01"}]))).transfers,[{from:"A",to:"B",amount:"0.01"}]);
for(const payments of [[{from:"A",to:"A",amount:"1"}],[{from:"D",to:"A",amount:"1"}],[{from:"B",to:"A",amount:"0"}],Array(33).fill(remaining.payments[0])]){
 assert.equal(require("node:child_process").spawnSync(process.argv[2],["--split-bill",paidRequest(payments)]).status,1);
}
for(const [payload,expected] of [[partial,remaining],[request,bill],[mixed,detailed],[reduced,optimized],[grouped,split]])for(const deferred of [false,true]){
 const params={name:"split_bill",arguments:{request:payload}};
 const msgs=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},{method:"tools/call",id:2,params:deferred?{name:"agenticos.call",arguments:params}:params}];
 const result=run(["--mcp","--allow","split_bill",...(deferred?["--defer-tools"]:[])],msgs.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
 assert.deepEqual(JSON.parse(result.trim().split("\n").pop()).result.structuredContent,expected);
}
(async()=>{for(const engine of [chromium,webkit]){
 const b=await engine.launch(engine===webkit?{executablePath:process.env.BILL_WEBKIT_BIN}:{});
 try{for(const locale of ["zh-TW","en","ja","ko"]){
 const p=await b.newPage({locale,viewport:{width:340,height:650}});
 await p.route("**/*",route=>{
   const script=route.request().url().endsWith("/app.js");
   return route.fulfill({body:script?pkg.view.script:pkg.view.html,
     contentType:script?"text/javascript; charset=utf-8":"text/html; charset=utf-8"});
 });
 await p.goto("https://bill.test/");
 await p.selectOption("#precision","2");await p.click("#add");
 const inputs=p.locator(".row > input");
 for(const [i,x] of ["A","10.01","0","B","3","1","C","0","2"].entries())await inputs.nth(i).fill(x);
 assert.deepEqual(await p.locator(".transfer strong").allTextContents(),bill.transfers.map(x=>x.amount));
 assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
 await p.locator(".transfer button").first().click();
 assert.equal(await p.locator("#payments input").inputValue(),"1.34");
 await p.fill("#payments input","1");
 assert.deepEqual(await p.locator(".transfer strong").allTextContents(),remaining.transfers.map(x=>x.amount));
 await inputs.nth(3).fill("Bee");
 assert.equal(await p.locator("#payments select").first().evaluate(el=>el.selectedOptions[0].text),"Bee");
 assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
 await inputs.nth(3).fill("B");
 await p.click("#payments button");
 assert.equal(await p.locator(".personal:visible").count(),0);
 await p.selectOption("#mode","personal");
 const costs=p.locator(".personal input");
 await costs.nth(0).fill("2");await costs.nth(1).fill("1.01");
 assert.deepEqual(await p.locator(".transfer strong").allTextContents(),detailed.transfers.map(x=>x.amount));
 assert((await p.textContent("#shared")).includes("10.00"));
 for(const width of [340,800]){
   await p.setViewportSize({width,height:650});
   assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth &&
     [...document.querySelectorAll(".personal input")].every(i=>i.getBoundingClientRect().width>60)));
 }
 await p.setViewportSize({width:340,height:650});
 for(const item of groups){
   await p.click("#addGroup");assert(await p.isHidden("#result"));
   const box=p.locator("#groups fieldset").last();
   await box.locator(".groupFields input").first().fill(item.name);
   await box.locator(".groupFields input").last().fill(item.amount);
   for(const m of item.members)await box.getByRole("checkbox",{name:m,exact:true}).check();
 }
 assert.deepEqual(await p.locator(".transfer strong").allTextContents(),split.transfers.map(x=>x.amount));
 assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
 await p.evaluate(()=>{Object.defineProperty(window,"webkit",{configurable:true,value:{messageHandlers:{documentEditor:{postMessage(text){window.reportText=text;return "OK";}}}}});});
 await p.click("#copy");
 assert((await p.evaluate(()=>window.reportText)).includes("飲料\t1.01\tA, B"));
 await inputs.nth(3).fill("Bee");
 assert.equal(await p.locator(".members input:checked + span").filter({hasText:"Bee"}).count(),2);
 await inputs.nth(3).fill("B");
 for(let i=0;i<2;i++)await p.locator(".groupFields button").first().click();
 await costs.nth(0).fill("20");assert(await p.isHidden("#result"));
 await p.selectOption("#mode","shares");
 assert.deepEqual(await p.locator(".transfer strong").allTextContents(),bill.transfers.map(x=>x.amount));
 await inputs.nth(6).fill("B");assert(await p.isHidden("#result"));
 await p.click("#reset");await p.selectOption("#precision","0");
 await p.click("#add");await p.click("#add");
 for(const [i,person] of JSON.parse(reduced).people.entries()){
   await inputs.nth(3*i).fill(person.name);
   await inputs.nth(3*i+1).fill(person.paid);
 }
 assert.equal(await p.locator(".transfer").count(),3);
 await p.selectOption("#strategy","reduce");
 assert.deepEqual(await p.locator(".transfer span").allTextContents(),optimized.transfers.map(x=>x.from+" → "+x.to));
 assert.deepEqual(await p.locator(".transfer strong").allTextContents(),optimized.transfers.map(x=>x.amount));
 assert((await p.textContent("#saving")).endsWith("3 → 2"));
 assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
 await p.click("#reset");assert.equal(await p.inputValue("#strategy"),"ordered");
 await p.click("#add");await p.click("#addGroup");
 const checks=p.locator(".members input");
 await checks.nth(0).check();await checks.nth(2).check();
 await p.click("#addPayment");
 const parties=p.locator("#payments select");
 await parties.nth(0).selectOption({index:1});await parties.nth(1).selectOption({index:3});
 await p.fill("#payments input","3");
 await p.locator("#people button").nth(0).click();
 assert.equal(await parties.first().inputValue(),"");
 assert.equal(await parties.last().inputValue(),"3");
 assert(await p.isHidden("#result"));
 assert.equal(await checks.count(),2);
 assert(!await checks.nth(0).isChecked());assert(await checks.nth(1).isChecked());
 await p.click("#reset");assert.equal(await checks.count(),0);
 await p.close();
 }}finally{await b.close();}
 console.log(engine.name(),"四語分帳通過");
}})().catch(e=>{console.error(e);process.exitCode=1;});
