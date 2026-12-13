"use strict";
const assert=require("node:assert/strict");
const {spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const binary=process.argv[2]||"target/debug/agenticos";
function invoke(args,input){
  const run=spawnSync(binary,args,{input,encoding:"utf8",maxBuffer:16*1024*1024});
  assert.equal(run.status,0,run.stderr);
  return run.stdout;
}
const catalog=JSON.parse(invoke(["--bundled-apps-json"]));
const pkg=JSON.parse(catalog.find(app=>app.id==="development.table").package);
assert.equal(pkg.category,"development");
const fs=require("node:fs");
const view={type:"web",html:fs.readFileSync("apps/table-tools/index.html","utf8"),script:fs.readFileSync("apps/table-tools/table.js","utf8")};
assert.deepEqual(pkg.view,view);
const digest=require("node:crypto").createHash("sha256").update(JSON.stringify(view)).digest("hex");
const updates=fs.readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(row=>row.startsWith("development.table\t"));
assert.ok(updates.length);
for(const row of updates) assert.equal(row.split("\t")[2],digest);
const lookup=JSON.parse(invoke(["--find-tools","CSV 轉 JSON","--limit","1","--json"])).matches[0];
assert.equal(lookup.tool.name,"table_tools");
const formats=["csv","tsv","json"],actions=["convert","transpose","unique"];
for(const key of ["from","to","action"])
  assert.deepEqual(lookup.tool.parameters.properties[key].enum,key==="action"?actions:[...formats,"records"]);
const apiRows='[{"b":9007199254740993,"2":null},{"__proto__":[1, {"k":2}],"b":1e999,"2":true},{}]';
const apiCSV=invoke(["--table","records","csv"],apiRows);
assert.equal(apiCSV,'b,2,__proto__\n9007199254740993,,\n1e999,true,"[1, {""k"":2}]"\n,,');
const apiExport=invoke(["--table","csv","records"],apiCSV);
assert.equal(apiExport,'[{"b":"9007199254740993","2":"","__proto__":""},{"b":"1e999","2":"true","__proto__":"[1, {\\"k\\":2}]"},{"b":"","2":"","__proto__":""}]');
const apiSteps=[{op:"select",pointer:"/items"},{op:"table",from:"records",to:"csv",action:"convert"}];
assert.equal(invoke(["--transform",JSON.stringify(apiSteps)],'{"items":[{"item":"A","qty":2}]}'),"item,qty\nA,2");
const data=[["代碼","名稱","備註"],["001","甲,乙",'有"引號"'],["=2+2","🎵","段落\n第二行"],["","<img src=x>","\t"],["001","甲,乙",'有"引號"']];
const raw=JSON.stringify(data);
const steps=[{op:"select",pointer:"/rows"},{op:"table",from:"json",to:"csv",action:"unique"}];
const unique=invoke(["--transform",JSON.stringify(steps)],JSON.stringify({rows:data}));
assert.deepEqual(JSON.parse(invoke(["--table","csv","json"],unique)),data.slice(0,4));
const input={},expected={};
for(const f of formats){
  input[f]=invoke(["--table","json",f],raw);
  for(const to of formats)for(const action of actions)
    expected[[f,to,action]]=invoke(["--table",f,to,"--action",action],input[f]);
}
for(const invalid of ['a,b\nx','a,"b','a,"b"c',"x".repeat(262145)]){
  const run=spawnSync(binary,["--table","csv","tsv"],{input:invalid});
  assert.notEqual(run.status,0);assert.equal(run.stdout.length,0);
}
const query={header:true,filter:{column:2,contains:"甲"},sort:{column:3,descending:true},columns:[2,1]};
const values=[["ID","組別","排序"],["01","甲一","\ue000"],["02","乙","B"],["03","甲一","🎵"],["04","甲二","🎵"]];
const records=JSON.stringify(values);
const out=invoke(["--table","json","csv","--query",JSON.stringify(query)],records);
assert.equal(out,"組別,ID\n甲一,03\n甲二,04\n甲一,01");
assert.equal(invoke(["--transform",JSON.stringify([{op:"select",pointer:"/rows"},{op:"table_query",from:"json",to:"csv",query}])],JSON.stringify({rows:values})),out);
for(const term of ["CSV 數值篩選","filter CSV by number","CSV 数値フィルター","CSV 숫자 필터","篩選 CSV","filter CSV rows","CSV 絞り込み","표 필터","CSV 分組計數","count rows by column","グループ別件数","그룹별 개수","CSV 加總","sum by group","列の合計","그룹별 합계"]){
  const result=JSON.parse(invoke(["--find-tools",term,"--limit","1","--json"])).matches[0];
  assert.equal(result.tool.name,"table_query");
}
const groupedInput=JSON.stringify([
  ["代碼","類別","月份"],["1","甲","5"],["01","甲","5"],["1","甲","4"],["01","甲","5"],
  ["","乙","5"],["a,b","c","5"],["a","b,c","5"],["=2+2","丙","5"]
]);
const groupQuery={header:true,filter:{column:3,equals:"5"},group_by:[2,1],
  sort:{column:3,numeric:true,descending:true},columns:[2,3,1]};
const groupedOutput=invoke(["--table","json","csv","--query",JSON.stringify(groupQuery)],groupedInput);
assert.equal(groupedOutput,'代碼,count,類別\n01,2,甲\n1,1,甲\n,1,乙\n"a,b",1,c\na,1,"b,c"\n=2+2,1,丙');
assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"json",to:"csv",query:groupQuery}])],groupedInput),groupedOutput);
const sumInput=JSON.stringify([
  ["區域","收入","支出","月份"],["甲","9007199254740993.1","-9.99","5"],["乙","-.001","","5"],
  ["甲",".20","+10","5"],["乙"," ","-1.25","5"],["丙","0","","5"],["丁","=1+2","0","6"]
]);
const sumQuery={header:true,group_by:[1],sum:[3,2],filter:{column:4,equals:"5"},
  sort:{column:4,numeric:true,descending:true},columns:[1,4,3,2]};
const sumOutput=invoke(["--table","json","csv","--query",JSON.stringify(sumQuery)],sumInput);
assert.equal(sumOutput,"區域,sum_2,sum_3,count\n甲,9007199254740993.3,0.01,2\n丙,0,,1\n乙,-0.001,-1.25,2");
assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"json",to:"csv",query:sumQuery}])],sumInput),sumOutput);
const amounts=["10","N/A","-0","02.00","-.05","2","+0.0","-10",".5","9007199254740993","9007199254740992","1e3",""," 2.1 "];
const numericRows=[["ID","金額"],...amounts.map((value,i)=>[String(i),value])];
const numericInput=JSON.stringify(numericRows);
const numericOutput={};
for(const descending of [false,true]){
  const query={header:true,sort:{column:2,numeric:true,descending}};
  const order=descending?[9,10,0,13,3,5,8,2,6,4,7,1,11,12]:[7,4,2,6,8,3,5,13,0,10,9,1,11,12];
  const expected=invoke(["--table","json","csv","--query",JSON.stringify(query)],numericInput);
  assert.deepEqual(JSON.parse(invoke(["--table","csv","json"],expected)),[numericRows[0],...order.map(i=>numericRows[i+1])]);
  assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"json",to:"csv",query}])],numericInput),expected);
  numericOutput[descending?"numeric-desc":"numeric-asc"]=expected;
}
const bounds=[["ID","n"],["A","-.5"],["B","0"],["C","+00.0"],["D","9007199254740992"],["E","9007199254740993"],["F",""],["G","1e3"]];
const rangeInput=JSON.stringify(bounds);
const rangeCases=[
  ["eq","-0",[2,3]],["gt","9007199254740992",[5]],["gte","9007199254740992",[4,5]],
  ["lt","0",[1]],["lte","+0.0",[1,2,3]],["between",["-.50","0"],[1,2,3]]
].map(([op,term,rows])=>{
  const expected=[0,...rows].map(i=>bounds[i].join(",")).join("\n");
  const query={header:true,filter:{column:2,number:{[op]:term}}};
  assert.equal(invoke(["--table","json","csv","--query",JSON.stringify(query)],rangeInput),expected);
  assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"json",to:"csv",query}])],rangeInput),expected);
  return [op,term,expected];
});
async function check(engine){
  const browser=await engine.launch();
  try{
    for(const [locale,width] of [["zh-TW",820],["en",360],["ko",620],["ja",360]]){
      const page=await browser.newPage({locale,viewport:{width,height:580}});
      const errors=[];
      page.on("pageerror",err=>errors.push(err.message));
      await page.route("**/*",route=>{
        const js=route.request().url()==="https://table.test/app.js";
        return route.fulfill({body:js?pkg.view.script:pkg.view.html,contentType:js?"text/javascript; charset=utf-8":"text/html; charset=utf-8"});
      });
      await page.goto("https://table.test/");
      assert.equal(await page.title(),pkg.name[locale]);
      await page.fill("#source",input.csv);
      await page.press("#source","Control+Enter");
      assert.equal(await page.inputValue("#result"),raw);
      await page.click("#preview");
      assert.equal(await page.locator("tbody tr").count(),5);
      assert.equal(await page.locator("td img").count(),0);
      assert.equal(await page.locator("td").nth(10).textContent(),"<img src=x>");
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.click("#swap");
      assert.equal(await page.inputValue("#result"),input.csv);
      await page.selectOption("#action","query");
      await page.fill("#source",records);
      await page.check("#heading");
      await page.selectOption("#match","contains");
      await page.fill("#field","2");
      await page.fill("#term","甲");
      await page.selectOption("#direction","desc");
      await page.fill("#order","3");
      await page.fill("#columns","2,1");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),out);
      await page.click("#preview");
      assert.equal(await page.locator("tbody .heading td").first().textContent(),"組別");
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.fill("#columns","1,1");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"");
      assert.ok(await page.isDisabled("#copy"));
      await page.fill("#columns","1");
      await page.selectOption("#match","equals");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"ID");
      await page.uncheck("#heading");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"");
      assert.ok(await page.isDisabled("#preview"));
      await page.check("#heading");
      await page.selectOption("#match","all");
      await page.fill("#source",numericInput);
      await page.fill("#columns","");
      await page.fill("#order","2");
      for(const [direction,expected] of Object.entries(numericOutput)){
        await page.selectOption("#direction",direction);
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),expected);
      }
      await page.selectOption("#direction","none");
      await page.fill("#source",rangeInput);
      for(const [op,term,expected] of rangeCases){
        await page.selectOption("#match",op);
        await page.fill("#field","2");
        await page.fill("#term",Array.isArray(term)?term[0]:term);
        assert.equal(await page.isVisible("#upper"),op==="between");
        if(op==="between") await page.fill("#upper",term[1]);
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),expected);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      }
      await page.fill("#upper","-1");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"");
      assert.ok(await page.isDisabled("#copy"));
      await page.fill("#source",groupedInput);
      await page.selectOption("#match","equals");
      await page.fill("#field","3");
      await page.fill("#term","5");
      await page.fill("#group","2, 1");
      await page.fill("#columns","2,3,1");
      await page.selectOption("#direction","numeric-desc");
      await page.fill("#order","3");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),groupedOutput);
      await page.click("#preview");
      assert.equal(await page.locator("tbody tr").count(),7);
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.fill("#group","1,1");
      await page.click("#convert");
      assert.ok(await page.isDisabled("#copy"));
      await page.fill("#group","2");
      await page.fill("#columns","");
      await page.click("#convert");
      assert.ok(await page.isDisabled("#preview"));
      await page.fill("#order","2");
      await page.fill("#term","6");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"類別,count");
      await page.fill("#source",sumInput);
      await page.fill("#field","4");
      await page.fill("#term","5");
      await page.fill("#sum","3, 2");
      await page.fill("#group","1");
      await page.fill("#columns","1,4,3,2");
      await page.fill("#order","4");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),sumOutput);
      await page.click("#preview");
      assert.equal(await page.locator("tbody tr").count(),4);
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.fill("#group","");
      await page.fill("#columns","");
      await page.selectOption("#direction","none");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"count,sum_3,sum_2\n5,-1.24,9007199254740993.299");
      await page.selectOption("#match","all");
      await page.click("#convert");
      assert.ok(await page.isDisabled("#copy"));
      assert.ok((await page.textContent("#status")).endsWith("2"));
      await page.fill("#sum","3,3");
      await page.click("#convert");
      assert.ok(await page.isDisabled("#preview"));
      await page.fill("#sum","1");
      await page.uncheck("#heading");
      await page.fill("#source",JSON.stringify([["9".repeat(1024)+".99"],[".01"]]));
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"2,1"+"0".repeat(1024));
      await page.click("#clear");
      assert.equal(await page.inputValue("#term"),"");
      assert.equal(await page.inputValue("#group"),"");
      assert.equal(await page.inputValue("#sum"),"");
      if(locale==="zh-TW"){
        for(const f of formats)for(const to of formats)for(const action of actions){
          await page.selectOption("#from",f);
          await page.selectOption("#to",to);
          await page.selectOption("#action",action);
          await page.fill("#source",input[f]);
          await page.click("#convert");
          assert.equal(await page.inputValue("#result"),expected[[f,to,action]]);
        }
        await page.selectOption("#from","csv");
        await page.fill("#source",'a,"b');
        await page.click("#convert");
        assert.ok(await page.isDisabled("#copy"));
        assert.equal(await page.inputValue("#result"),"");
        await page.fill("#source",Array(101).fill("1,".repeat(20)+"2").join("\n"));
        await page.selectOption("#action","convert");
        await page.click("#convert");
        await page.click("#preview");
        assert.equal(await page.locator("td").count(),2000);
        assert.equal(JSON.parse(await page.inputValue("#result")).length,101);
      }
      await page.click("#clear");
      assert.ok(await page.isDisabled("#preview"));
      assert.equal(await page.locator("td").count(),0);
      assert.ok(await page.isHidden("#open"));
      await page.addInitScript(()=>{
        window.calls=[];
        window.response='D\t報表.TSV\n姓名\t代號\r\n小明\t001';
        Object.defineProperty(window,"webkit",{configurable:true,value:{messageHandlers:{documentEditor:{
          async postMessage(command){
            window.calls.push(command);
            return command.startsWith("clip\n")?"OK":window.response;
          }
        }}}});
      });
      await page.reload();
      await page.click("#open");
      assert.equal(await page.inputValue("#from"),"tsv");
      assert.equal(await page.locator("#filename").textContent(),"報表.TSV");
      assert.equal(await page.locator("td").last().textContent(),"001");
      await page.click("#copy");
      assert.deepEqual(await page.evaluate(()=>calls),["open",'clip\n[["姓名","代號"],["小明","001"]]']);
      await page.evaluate(()=>window.response="C");
      await page.click("#export");
      assert.equal(await page.evaluate(()=>calls.at(-1)),'table-copy\njson\n[["姓名","代號"],["小明","001"]]');
      await page.evaluate(()=>window.response="E\texists");
      await page.click("#export");
      assert.ok(await page.isVisible("#status.invalid"));
      await page.evaluate(()=>window.response="S\t轉換.json");
      await page.click("#export");
      assert.ok((await page.textContent("#status")).includes("轉換.json"));
      assert.equal(await page.textContent("#filename"),"報表.TSV");
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.fill("#source","keep");
      assert.ok(await page.isDisabled("#export"));
      async function selected(reply){
        await page.evaluate(value=>{
          window.response=value;
          window.dispatchEvent(new Event("agenticos-editor-open"));
        },reply);
      }
      await selected('D\tbad.json\n{"not":"rows"}');
      assert.ok(await page.isVisible("#status.invalid"));
      assert.equal(await page.inputValue("#source"),"keep");
      await selected("D\tbig.csv\n"+"字".repeat(90000));
      assert.equal(await page.inputValue("#source"),"keep");
      await selected("D\tdata.csv\na,b");
      await page.click("#cancel");
      assert.equal(await page.inputValue("#source"),"keep");
      await selected('D\tdata.json\n[["01","B"]]');
      await page.click("#discard");
      assert.equal(await page.inputValue("#result"),"01,B");
      await selected("D\trows.json\n"+apiRows);
      assert.equal(await page.inputValue("#from"),"records");
      assert.equal(await page.inputValue("#result"),apiCSV);
      await page.click("#swap");
      assert.equal(await page.inputValue("#result"),apiExport);
      await page.click("#export");
      assert.equal(await page.evaluate(()=>calls.at(-1)),"table-copy\njson\n"+apiExport);
      await page.selectOption("#action","query");
      assert.ok(await page.isChecked("#heading")&&await page.isDisabled("#heading"));
      await page.fill("#source","group,n\nA,1\nA,2");
      await page.fill("#sum","2");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),'[{"count":"2","sum_2":"3"}]');
      await page.selectOption("#action","convert");
      await page.fill("#source","a,b");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"[]");
      assert.ok(await page.isDisabled("#swap"));
      assert.ok(!(await page.textContent("#status")).includes("256 KiB"));
      await page.fill("#source","x,x\n1,2");
      await page.click("#convert");
      assert.ok(await page.isVisible("#status.invalid"));
      await page.selectOption("#from","records");
      await page.selectOption("#to","csv");
      await page.fill("#source",'[{"a":1,"\\u0061":2}]');
      await page.click("#convert");
      assert.ok(await page.isVisible("#status.invalid"));
      await page.click("#clear");
      await page.evaluate(()=>window.dispatchEvent(new Event("agenticos-editor-close")));
      assert.equal(await page.evaluate(()=>calls.at(-1)),"close");
      assert.deepEqual(errors,[]);
      await page.close();
      console.log(engine.name(),locale,"通過");
    }
  }finally{await browser.close();}
}
(async()=>{for(const engine of [webkit,chromium])await check(engine);})().catch(err=>{console.error(err);process.exitCode=1;});
