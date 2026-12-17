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
for(const invalid of [{payer:"D"},{payer:" "},{members:["A"]},{members:["B","B"]},{members:["A","D"]},{amount:"0"},{amount:"10.01"},{name:" "}]){
 const bad=JSON.stringify({...JSON.parse(mixed),groups:[{...groups[0],...invalid}]});
 assert.equal(require("node:child_process").spawnSync(process.argv[2],["--split-bill",bad]).status,1);
}
const digest=require("node:crypto").createHash("sha256").update(JSON.stringify({type:"web",html:pkg.view.html,script:pkg.view.script})).digest("hex");
assert(require("node:fs").readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").some(line=>line.startsWith("utilities.bill-split\t")&&line.endsWith("\t"+digest)));
const reduced=JSON.stringify({decimals:0,reduce_transfers:true,
 people:[13,17,3,7].map((paid,i)=>({name:"ABCD"[i],paid:String(paid)}))});
const routed=JSON.stringify({decimals:0,people:JSON.parse(reduced).people,coordinator:"A"});
const through=JSON.parse(run(["--split-bill"],routed));
assert.equal(through.coordinator,"A");
assert.deepEqual(through.transfers,[{from:"C",to:"A",amount:"7"},{from:"D",to:"A",amount:"3"},{from:"A",to:"B",amount:"7"}]);
const route=extra=>JSON.parse(run(["--split-bill"],JSON.stringify({...JSON.parse(routed),...extra})));
assert.deepEqual(route({coordinator:" C "}).transfers,[{from:"D",to:"C",amount:"3"},{from:"C",to:"A",amount:"3"},{from:"C",to:"B",amount:"7"}]);
assert.deepEqual(route({payments:[{from:"C",to:"A",amount:"4"}]}).transfers,[{from:"C",to:"A",amount:"3"},{from:"D",to:"A",amount:"3"},{from:"A",to:"B",amount:"7"}]);
assert.deepEqual(route({people:["A","B","C"].map((name,i)=>({name,paid:["1","2","0"][i]}))}).transfers,
 [{from:"C",to:"A",amount:"1"},{from:"A",to:"B",amount:"1"}]);
for(const extra of [{coordinator:" "},{coordinator:"E"},{reduce_transfers:true}]){
 const invalid=JSON.stringify({...JSON.parse(routed),...extra});
 assert.equal(require("node:child_process").spawnSync(process.argv[2],["--split-bill",invalid]).status,1);
}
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
const weighted=JSON.stringify({...JSON.parse(mixed),groups:[{...groups[0],shares:[2,1]},groups[1]]});
const sponsored=JSON.stringify({...JSON.parse(mixed),groups:[{...groups[0],shares:[2,1],payer:"C"},groups[1]]});
const sponsoredResult=JSON.parse(run(["--split-bill"],sponsored));
assert.equal(sponsoredResult.total,"14.02");
assert.equal(sponsoredResult.shared,"7.01");
assert.equal(sponsoredResult.people[2].paid,"1.01");
assert.equal(sponsoredResult.groups[0].payer,"C");
const ride=JSON.stringify({decimals:0,people:["A","B","C"].map(name=>({name,paid:"0"})),groups:[{name:"Ride",members:["A","B"],payer:"C",amount:"101"}]});
const rideResult=JSON.parse(run(["--split-bill"],ride));
assert.deepEqual(rideResult.transfers,[{from:"A",to:"C",amount:"51"},{from:"B",to:"C",amount:"50"}]);
assert.equal(rideResult.groups[0].payer,"C");
const byItem=JSON.parse(run(["--split-bill"],weighted));
assert.deepEqual(byItem.groups[0].members,[{name:"A",shares:1,owed:"0.34"},{name:"B",shares:2,owed:"0.67"}]);
assert.deepEqual(byItem.people.map(p=>p.owed),["2.34","5.18","5.49"]);
assert.deepEqual(byItem.groups[1].members.map(m=>m.owed),["1.50","1.49"]);
assert.equal("groups" in split,false);
for(const shares of [[],[1],[1,0],[100,1],[1.5,1],[1,1,2]]){
 const bad=JSON.stringify({...JSON.parse(mixed),groups:[{...groups[0],shares}]});
 assert.equal(require("node:child_process").spawnSync(process.argv[2],["--split-bill",bad]).status,1);
}
// 分組順序與姓名順序不同。即使份數相同仍依原名單分配零頭。
const tied={decimals:2,people:["A","B","C"].map((name,i)=>({name,paid:i?"0":"0.01",shares:0})),
 groups:[{name:"單分",amount:"0.01",members:["C","B"],shares:[99,99]}]};
const penny=JSON.parse(run(["--split-bill"],JSON.stringify(tied)));
assert.deepEqual(penny.people.map(p=>p.grouped),["0.00","0.01","0.00"]);
assert.deepEqual(penny.transfers,[{from:"B",to:"A",amount:"0.01"}]);
const many=Array.from({length:32},(_,i)=>({name:"P"+i,paid:"999999999.99",shares:0}));
const full={decimals:2,people:many,groups:many.map((p,i)=>({name:"G"+i,amount:p.paid,
 members:[p.name,many[(i+1)%many.length].name],shares:[99,1]}))};
const large=JSON.parse(run(["--split-bill"],JSON.stringify(full)));
assert.equal(large.total,"31999999999.68");
assert.equal(large.grouped,large.total);
assert.deepEqual(large.transfers,[]);
assert(large.people.every(p=>p.owed===p.paid));
const expenses=[{name:"Bus",payer:"A",amount:"1"},{name:"Lunch",payer:"B",amount:"2"},{name:"Bus",payer:"A",amount:"3"}];
const receipts=JSON.stringify({...JSON.parse(request),expenses});
const recorded=JSON.parse(run(["--split-bill"],receipts));
assert.equal(recorded.total,"19.01");
assert.deepEqual(recorded.people.map(r=>r.paid),["14.01","5.00","0.00"]);
assert.deepEqual(recorded.transfers.map(r=>r.amount),["1.34","12.67"]);
assert.deepEqual(recorded.expenses,expenses.map(r=>({...r,amount:r.amount+".00"})));
assert.equal("expenses" in bill,false);
const receiptsPaid=JSON.stringify({...JSON.parse(receipts),payments:[{from:"B",to:"A",amount:"1.34"}]});
const paidResult=JSON.parse(run(["--split-bill"],receiptsPaid));
assert.deepEqual(paidResult.transfers,[{from:"C",to:"A",amount:"12.67"}]);
const assigned=JSON.stringify({...JSON.parse(request),expenses:[{...expenses[0],beneficiary:" B "},...expenses.slice(1)]});
const direct=JSON.parse(run(["--split-bill"],assigned));
assert.equal(direct.shared,"18.01");
assert.equal(direct.expenses[0].beneficiary,"B");
assert.deepEqual(direct.people.map(r=>[r.personal,r.owed]),[["0.00","0.00"],["1.00","7.00"],["0.00","12.01"]]);
assert.deepEqual(direct.transfers.map(r=>r.amount),["2.00","12.01"]);
const individual=JSON.stringify({decimals:2,people:[{name:"A",paid:"1.20",personal:"1.20",shares:0},{name:"B",paid:"0",shares:0}],
 expenses:[{name:"Book",payer:"A",beneficiary:"B",amount:"7.09"},{name:"Tea",payer:"B",beneficiary:"B",amount:"0.50"}],
 payments:[{from:"B",to:"A",amount:"2.00"}]});
const individualResult=JSON.parse(run(["--split-bill"],individual));
assert.equal(individualResult.shared,"0.00");
assert.equal(individualResult.people[1].personal,"7.59");
assert.deepEqual(individualResult.transfers,[{from:"B",to:"A",amount:"5.09"}]);
for(const invalid of [{beneficiary:" "},{beneficiary:"D"},{payer:"D"},{amount:"0"},{amount:"0.009"},{name:" "},{name:"x".repeat(33)}]){
 const input=JSON.stringify({...JSON.parse(request),expenses:[{...expenses[0],...invalid}]});
 assert.equal(require("node:child_process").spawnSync(process.argv[2],["--split-bill",input]).status,1);
}
const statementCases=[];
for(const raw of [partial,routed,reduced,weighted,assigned,receiptsPaid]){
 const input=JSON.parse(raw),all=JSON.parse(run(["--split-bill"],raw));
 for(const person of all.people){
   const involved=entry=>entry.from===person.name||entry.to===person.name;
   const expected={person,payments:(all.payments||[]).filter(involved),transfers:all.transfers.filter(involved)};
   const payload=JSON.stringify({...input,statement_for:" "+person.name+" "});
   assert.deepEqual(JSON.parse(run(["--split-bill"],payload)),expected);
   if(person.name==="B")statementCases.push([payload,expected]);
 }
}
const viaZero=route({statement_for:"A",people:["A","B","C"].map((name,i)=>({name,paid:["1","2","0"][i]}))});
assert.equal(viaZero.person.balance,"0");
assert.equal(viaZero.transfers.length,2);
for(const statement_for of ["","   ","Missing",123]){
 const invalid=JSON.stringify({...JSON.parse(request),statement_for});
 assert.equal(require("node:child_process").spawnSync(process.argv[2],["--split-bill",invalid]).status,1);
}
const tableRequest=JSON.stringify({...JSON.parse(grouped),include_tsv:true});
const withTable=JSON.parse(run(["--split-bill"],tableRequest));
const body=withTable.tsv.split("\n").slice(1);
assert.deepEqual(body,split.people.map(p=>["'"+p.name,p.shares,p.paid,p.personal,p.grouped,p.shared,p.owed,"0.00",p.balance].join("\t")));
assert(!("tsv" in split)&&!("ledger_tsv" in split));
const ledgerHeader="from\tto\tpaid\tpending";
assert.deepEqual(withTable.ledger_tsv.split("\n"),[ledgerHeader,...split.transfers.map(t=>"'"+t.from+"\t'"+t.to+"\t0.00\t"+t.amount)]);
const ledgerRequest=JSON.stringify({decimals:0,include_tsv:true,statement_for:"甲",
 people:[{name:"甲",paid:"100"},{name:"乙",paid:"0"},{name:"丙",paid:"200"}],
 payments:[{from:"乙",to:"丙",amount:"10"},{from:"乙",to:"甲",amount:"20"}]});
const ledgerResult=JSON.parse(run(["--split-bill"],ledgerRequest));
assert.equal(ledgerResult.ledger_tsv,ledgerHeader+"\n'乙\t'甲\t20\t0\n'甲\t'丙\t0\t20");
const personalRequest=JSON.stringify({...JSON.parse(reduced),statement_for:"A",include_tsv:true});
const personalTable=JSON.parse(run(["--split-bill"],personalRequest));
assert.deepEqual(personalTable.tsv.split("\n").slice(1),["'A\t1\t13\t0\t0\t10\t10\t0\t3"]);
for(const [payload,expected] of [...statementCases,[ledgerRequest,ledgerResult],[tableRequest,withTable],[personalRequest,personalTable],[routed,through],[assigned,direct],[individual,individualResult],[receipts,recorded],[receiptsPaid,paidResult],[sponsored,sponsoredResult],[weighted,byItem],[partial,remaining],[request,bill],[mixed,detailed],[reduced,optimized],[grouped,split]])for(const deferred of [false,true]){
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
 for(const r of expenses){
   await p.click("#addExpense");
   assert(await p.isHidden("#result"));
   const box=p.locator("#expenses fieldset").last();
   await box.locator("input").first().fill(r.name);
   await box.locator(".payer").selectOption({label:r.payer});
   await box.locator("input").nth(1).fill(r.amount);
 }
 assert.equal(await p.textContent("#total"),recorded.total);
 assert.deepEqual(await p.locator(".transfer strong").allTextContents(),recorded.transfers.map(r=>r.amount));
 assert((await p.locator(".paidTotal").first().textContent()).endsWith("14.01"));
 assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
 const beneficiary=p.locator("#expenses .beneficiary").first();
 await beneficiary.selectOption({label:"B"});
 const refund=p.locator("#expenses .refund").first();
 await refund.fill("1.01");
 assert(await p.isHidden("#result"));
 await refund.fill("0.57");
 const net=JSON.parse(directRequest());
 function directRequest(){return run(["--split-bill"],JSON.stringify({...JSON.parse(request),expenses:[{...expenses[0],beneficiary:"B",refund:"0.57"},...expenses.slice(1)]}));}
 assert.equal(await p.textContent("#total"),net.total);
 assert.deepEqual(await p.locator(".transfer strong").allTextContents(),net.transfers.map(r=>r.amount));
 await refund.fill("");
 assert.deepEqual(await p.locator(".transfer strong").allTextContents(),direct.transfers.map(r=>r.amount));
 assert((await p.textContent("#shared")).includes(direct.shared));
 await inputs.nth(3).fill("Bee");
 assert.equal(await beneficiary.evaluate(s=>s.selectedOptions[0].text),"Bee");
 await inputs.nth(3).fill("B");
 await beneficiary.selectOption("shared");
 assert.deepEqual(await p.locator(".transfer strong").allTextContents(),recorded.transfers.map(r=>r.amount));
 await inputs.nth(0).fill("Alice");
 assert.equal(await p.locator("#expenses .payer").last().evaluate(s=>s.selectedOptions[0].text),"Alice");
 await inputs.nth(0).fill("A");
 await p.locator(".transfer button").first().click();
 assert.deepEqual(await p.locator(".transfer strong").allTextContents(),["12.67"]);
 await p.click("#payments button");
 for(let i=0;i<3;i++)await p.locator("#expenses button").first().click();
 assert.equal(await p.textContent("#total"),bill.total);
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
 await p.click("#copyTable");
 const copiedTable=await p.evaluate(()=>window.reportText.split("\n"));
 assert.equal(copiedTable[0],"clip");
 assert.equal(copiedTable[1].split("\t").length,9);
 assert.deepEqual(copiedTable.slice(2),body);
 await p.click("#copyLedger");
 assert.deepEqual(await p.evaluate(()=>window.reportText.split("\n").slice(2)),withTable.ledger_tsv.split("\n").slice(1));
 await p.click("#copy");
 assert((await p.evaluate(()=>window.reportText)).includes("飲料\t1.01\tA, B"));
 const units=p.locator(".members").first().locator(".units");
 assert(await units.nth(2).isHidden());
 await units.nth(1).fill("0");assert(await p.isHidden("#result"));
 await units.nth(1).fill("2");
 assert.deepEqual(await p.locator(".transfer strong").allTextContents(),byItem.transfers.map(x=>x.amount));
 await p.click("#copy");
 assert((await p.evaluate(()=>window.reportText)).includes("A × 1 = 0.34, B × 2 = 0.67"));
 assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
 const groupPayer=p.locator("#groups select").first();
 await groupPayer.selectOption({index:3});
 assert.deepEqual(await p.locator(".transfer strong").allTextContents(),sponsoredResult.transfers.map(x=>x.amount));
 await p.click("#copy");
 assert((await p.evaluate(()=>window.reportText)).includes("0.67\t") && (await p.evaluate(()=>window.reportText)).includes(" C\n"));
 await groupPayer.selectOption({index:2});
 await inputs.nth(3).fill("Bee");
 assert.equal(await groupPayer.locator("option:checked").textContent(),"Bee");
 await groupPayer.selectOption({index:0});
 assert.deepEqual(await p.locator(".transfer strong").allTextContents(),byItem.transfers.map(x=>x.amount));
 assert.equal(await p.locator(".members input:checked + span").filter({hasText:"Bee"}).count(),2);
 await inputs.nth(3).fill("B");
 assert.equal(await units.nth(1).inputValue(),"2");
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
 await p.selectOption("#statement",{label:"A"});
 assert.equal(await p.locator("#breakdown .line").count(),2);
 assert.deepEqual(await p.locator(".transfer span").allTextContents(),["D → A"]);
 assert(await p.isHidden("#saving"));
 await p.click("#copy");
 const one=await p.evaluate(()=>window.reportText);
 await p.click("#copyTable");
 assert.deepEqual(await p.evaluate(()=>window.reportText.split("\n").slice(2)),personalTable.tsv.split("\n").slice(1));
 await p.click("#copyLedger");
 assert.deepEqual(await p.evaluate(()=>window.reportText.split("\n").slice(2)),["'D\t'A\t0\t3"]);
 assert(one.includes("D → A 3")&&!one.includes("C → B")&&!one.includes("3 → 2"));
 await p.selectOption("#strategy",{index:2});
 assert.deepEqual(await p.locator(".transfer span").allTextContents(),through.transfers.map(x=>x.from+" → "+x.to));
 assert.deepEqual(await p.locator(".transfer strong").allTextContents(),through.transfers.map(x=>x.amount));
 assert(await p.isHidden("#saving"));
 await inputs.nth(0).fill("甲".repeat(32));
 assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
 assert.equal(await p.locator("#statement option:checked").textContent(),"甲".repeat(32));
 assert((await p.locator("#strategy option:checked").textContent()).endsWith("甲".repeat(32)));
 await inputs.nth(0).fill("A");
 await p.locator(".transfer button").first().click();
 assert.deepEqual(await p.locator(".transfer span").allTextContents(),["D → A","A → B"]);
 await p.selectOption("#statement",{label:"C"});
 assert.equal(await p.locator(".transfer").count(),0);
 assert((await p.textContent("#history")).includes("C → A"));
 await p.click("#copy");
 const settled=await p.evaluate(()=>window.reportText);
 await p.click("#copyLedger");
 assert.deepEqual(await p.evaluate(()=>window.reportText.split("\n").slice(2)),["'C\t'A\t7\t0"]);
 assert(settled.includes("C → A")&&!settled.includes("A → B")&&!settled.includes("D → A"));
 await p.selectOption("#statement",{label:"A"});
 await p.locator("#people button").first().click();
 assert.equal(await p.inputValue("#statement"),"");
 assert.equal(await p.inputValue("#strategy"),"ordered");
 await p.click("#reset");assert.equal(await p.inputValue("#strategy"),"ordered");
 await p.click("#add");await p.click("#addGroup");
 const checks=p.locator(".members input[type=checkbox]");
 await checks.nth(0).check();await checks.nth(2).check();
 await p.click("#addPayment");
 const parties=p.locator("#payments select");
 await parties.nth(0).selectOption({index:1});await parties.nth(1).selectOption({index:3});
 await p.fill("#payments input","3");
 await p.click("#addExpense");
 await p.selectOption("#expenses .payer",{index:1});
 await p.locator("#people button").nth(0).click();
 assert.equal(await p.inputValue("#expenses .payer"),"");
 assert.equal(await parties.first().inputValue(),"");
 assert.equal(await parties.last().inputValue(),"3");
 assert(await p.isHidden("#result"));
 assert.equal(await checks.count(),2);
 assert(!await checks.nth(0).isChecked());assert(await checks.nth(1).isChecked());
 await p.click("#reset");assert.equal(await checks.count(),0);assert.equal(await p.locator("#expenses fieldset").count(),0);
 await p.click("#add");
 await p.click("#addExpense");
 await p.locator("#expenses input").first().fill("Coffee");
 await p.locator("#expenses input").nth(1).fill("5");
 await p.selectOption("#expenses .payer",{index:1});
 await beneficiary.selectOption({index:2});
 assert(await p.isVisible("#result"));
 await p.locator("#people button").nth(1).click();
 assert.equal(await beneficiary.inputValue(),"");
 assert(await p.isHidden("#result"));
 await beneficiary.selectOption("shared");
 assert(await p.isVisible("#result"));
 await p.close();
 }}finally{await b.close();}
 console.log(engine.name(),"四語分帳通過");
}})().catch(e=>{console.error(e);process.exitCode=1;});
