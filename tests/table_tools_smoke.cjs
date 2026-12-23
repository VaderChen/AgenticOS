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
const view={type:"web",html:fs.readFileSync("apps/table-tools/index.html","utf8"),script:fs.readFileSync("apps/table-tools/table.bundle.js","utf8")};
assert.deepEqual(pkg.view,view);
const sourceHash=require("node:crypto").createHash("sha256").update(fs.readFileSync("apps/table-tools/table.js")).digest("hex");
assert.equal(view.script.split("\n")[0],"// source-sha256 "+sourceHash);
const digest=require("node:crypto").createHash("sha256").update(JSON.stringify(view)).digest("hex");
const updates=fs.readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(row=>row.startsWith("development.table\t"));
assert.ok(updates.length);
for(const row of updates) assert.equal(row.split("\t")[2],digest);
const lookup=JSON.parse(invoke(["--find-tools","CSV 轉 JSON","--limit","1","--json"])).matches[0];
assert.equal(lookup.tool.name,"table_tools");
const formats=["csv","tsv","json"],actions=["convert","transpose","unique","fill_down","fill_up","fill_right","fill_left","trim","drop_blank_rows","drop_blank_columns","clean","halfwidth","fullwidth","uppercase","lowercase","compact"];
for(const key of ["from","to","action"])
  assert.deepEqual(lookup.tool.parameters.properties[key].enum,key==="action"?actions:[...formats,"records","jsonl"]);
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
for(const term of ["分組排名","密集排名","dense rank","順位","순위","前筆差額","移動平均","累計加總","CSV 全距","CSV range","CSV 範囲差","CSV 범위 차이","每組首筆","末筆非空白","first nonblank by group","last nonblank by group","眾數","最頻値","최빈값","most frequent value","CSV mode","中位數","median","中央値","중앙값","分組平均","不重複計數","非空白筆數","count distinct","count nonblank","重複なしの件数","고유값 개수","CSV 開頭篩選","filter CSV by suffix","CSV 後方一致","CSV 접두사 필터","表格找重複","CSV 依欄去重","find duplicate rows","CSV 重複抽出","CSV 중복 제거","CSV 空白欄位","filter blank cells","CSV 空白セル","CSV 빈 셀","表格分頁","paginate CSV","CSV 上位","CSV 상위","CSV 平均","CSV 最小值","CSV 最大值","average by group","列の平均","그룹별 평균","CSV 數值篩選","filter CSV by number","CSV 数値フィルター","CSV 숫자 필터","篩選 CSV","filter CSV rows","CSV 絞り込み","표 필터","CSV 分組計數","count rows by column","グループ別件数","그룹별 개수","CSV 加總","sum by group","列の合計","그룹별 합계"]){
  const result=JSON.parse(invoke(["--find-tools",term,"--limit","1","--json"])).matches[0];
  assert.equal(result?.tool.name,"table_query",term);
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
const statsInput=JSON.stringify([
  ["組","值"],["甲","9007199254740993.7"],["乙","-1"],["甲","9007199254740993.8"],
  ["乙","-1"],["乙","0"],["乙"," "],["丙",""],["丁","-9.9999995"],["戊","-.00000049"]
]);
const statsQuery={header:true,group_by:[1],sum:[2],avg:[2],min:[2],max:[2]};
const statsOutput=["組,count,sum_2,avg_2,min_2,max_2",
  "甲,2,18014398509481987.5,9007199254740993.75,9007199254740993.7,9007199254740993.8",
  "乙,4,-2,-0.666667,-1,0","丙,1,,,,","丁,1,-9.9999995,-10,-9.9999995,-9.9999995",
  "戊,1,-0.00000049,0,-0.00000049,-0.00000049"].join("\n");
assert.equal(invoke(["--table","json","csv","--query",JSON.stringify(statsQuery)],statsInput),statsOutput);
assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"json",to:"csv",query:statsQuery}])],statsInput),statsOutput);
const countInput=JSON.stringify([["店","顧客","月"],["北","01","1"],["北","1","1"],["北","01","1"],["北"," ","2"],["南","","1"],["南","A","2"],["南","a","2"]]);
const counts={header:true,group_by:[1],nonblank:[2],distinct:[2],blank:[2],duplicates:[2]};
const countOutput="店,count,nonblank_2,distinct_2,blank_2,duplicates_2\n北,4,3,2,1,1\n南,3,2,2,1,0";
assert.equal(invoke(["--table","json","csv","--query",JSON.stringify(counts)],countInput),countOutput);
assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"json",to:"csv",query:counts}])],countInput),countOutput);
const medianInput=JSON.stringify([["店","金額","月"],["北","10","1"],["北","2","1"],["北","-1","1"],["北"," ","1"],["南","0","2"],["南",".0000001","2"],["西","","1"],["東","9007199254740993","2"],["東","9007199254740994","2"]]);
const quartiles={header:true,group_by:[1],median:[2],q1:[2],q3:[2],iqr:[2]};
const quartileOutput="店,count,median_2,q1_2,q3_2,iqr_2\n北,4,2,0.5,6,5.5\n南,2,0.00000005,0.000000025,0.000000075,0.00000005\n西,1,,,,\n東,2,9007199254740993.5,9007199254740993.25,9007199254740993.75,0.5";
assert.equal(invoke(["--table","json","csv","--query",JSON.stringify(quartiles)],medianInput),quartileOutput);
assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"json",to:"csv",query:quartiles}])],medianInput),quartileOutput);
const rangeQuery={header:true,group_by:[1],pivot:[3],range:[2]};
const rangeOutput="店,1,2\n北,11,\n南,,0.0000001\n西,,\n東,,1";
assert.equal(invoke(["--table","json","csv","--query",JSON.stringify(rangeQuery)],medianInput),rangeOutput);
assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"json",to:"csv",query:rangeQuery}])],medianInput),rangeOutput);
const medianQuery={header:true,group_by:[1],pivot:[3],median:[2]};
const medianOutput="店,1,2\n北,2,\n南,,0.00000005\n西,,\n東,,9007199254740993.5";
assert.equal(invoke(["--table","json","csv","--query",JSON.stringify(medianQuery)],medianInput),medianOutput);
assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"json",to:"csv",query:medianQuery}])],medianInput),medianOutput);
const messages=[
  {id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
  {method:"notifications/initialized",params:{}},
  {id:2,method:"tools/call",params:{name:"table_query",arguments:{
    from:"json",to:"csv",text:statsInput,query:JSON.stringify(statsQuery)}}}
].map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n";
const listInput='碼,品名\n001,甲\n1,乙\n"北,南",丙\n,丁\n A,戊\nA,己';
const listCases=[
  ["one_of","001, A, 001",["001","A","001"],"碼,品名\n001,甲\nA,己"],
  ["none_of",'["北,南",""," A","1"]',["北,南",""," A","1"],"碼,品名\n001,甲\nA,己"]
];
for(const [op,,values,want] of listCases){
  const spec={header:true,filter:[{column:1,[op]:values}]},query=JSON.stringify(spec);
  assert.equal(invoke(["--table","csv","csv","--query",query],listInput),want);
  assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"csv",to:"csv",query:spec}])],listInput),want);
  const requests=messages.trim().split("\n").map(line=>JSON.parse(line));
  requests.at(-1).params.arguments={from:"csv",to:"csv",text:listInput,query};
  const reply=invoke(["--mcp","--allow","table_query"],requests.map(m=>JSON.stringify(m)).join("\n")+"\n");
  assert.deepEqual(JSON.parse(reply.trim().split("\n").at(-1)).result.structuredContent,{rows:3,columns:2,text:want});
}
const wide=JSON.stringify([["店","01","02"],["北","001",""],["南","10","0"]]);
const unfolded="店,variable,value\n北,02,\n北,01,001\n南,02,0\n南,01,10";
const unpivot={header:true,unpivot:[3,2]};
assert.equal(invoke(["--table","json","csv","--query",JSON.stringify(unpivot)],wide),unfolded);
assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"json",to:"csv",query:unpivot}])],wide),unfolded);
const unfoldRequests=messages.trim().split("\n").map(line=>JSON.parse(line));
unfoldRequests.at(-1).params.arguments={from:"json",to:"csv",text:wide,query:JSON.stringify(unpivot)};
const unfoldReply=invoke(["--mcp","--allow","table_query"],unfoldRequests.map(m=>JSON.stringify(m)).join("\n")+"\n");
assert.deepEqual(JSON.parse(unfoldReply.trim().split("\n").at(-1)).result.structuredContent,{rows:5,columns:3,text:unfolded});
const modeInput=JSON.stringify([["店","貨號","月"],["北","01","1"],["北","1","1"],["北","1","1"],["北","01","1"],["南"," ","2"],["西","a","1"],["西","A","1"],["西","A","1"]]);
const modeQuery={header:true,group_by:[1],mode:[2],distinct:[2]};
const modeOutput="店,count,distinct_2,mode_2\n北,4,2,01\n南,1,0,\n西,3,2,A";
const modePivot="店,1,2\n北,01,\n南,,\n西,A,";
const endpoints={header:true,group_by:[1],first_nonblank:[2],last_nonblank:[2]};
const endpointsOutput="店,count,first_nonblank_2,last_nonblank_2\n北,4,01,01\n南,1,,\n西,3,a,A";
for(const [query,expected] of [[endpoints,endpointsOutput],[modeQuery,modeOutput],[{header:true,group_by:[1],mode:[2],pivot:[3]},modePivot]]){
  assert.equal(invoke(["--table","json","csv","--query",JSON.stringify(query)],modeInput),expected);
  assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"json",to:"csv",query}])],modeInput),expected);
  const lines=messages.trim().split("\n");
  const call=JSON.parse(lines.pop());
  Object.assign(call.params.arguments,{text:modeInput,query:JSON.stringify(query)});
  lines.push(JSON.stringify(call));
  const reply=JSON.parse(invoke(["--mcp"],lines.join("\n")+"\n").trim().split("\n").at(-1));
  assert.deepEqual(reply.result.structuredContent,{rows:4,columns:query.pivot?3:4,text:expected});
}
for(const [spec,expected] of [[medianQuery,medianOutput],[rangeQuery,rangeOutput],[quartiles,quartileOutput]]){
  const lines=messages.trim().split("\n");
  const call=JSON.parse(lines.pop());
  Object.assign(call.params.arguments,{text:medianInput,query:JSON.stringify(spec)});
  lines.push(JSON.stringify(call));
  const result=JSON.parse(invoke(["--mcp"],lines.join("\n")+"\n").trim().split("\n").at(-1));
  assert.deepEqual(result.result.structuredContent,{rows:5,columns:spec===quartiles?6:3,text:expected});
}
const reply=JSON.parse(invoke(["--mcp"],messages).trim().split("\n").at(-1));
assert.deepEqual(reply.result.structuredContent,{rows:6,columns:6,text:statsOutput});
const countMessages=messages.trim().split("\n").map(line=>JSON.parse(line));
countMessages.at(-1).params.arguments={from:"json",to:"csv",text:countInput,query:JSON.stringify(counts)};
const countReply=invoke(["--mcp","--allow","table_query"],countMessages.map(m=>JSON.stringify(m)).join("\n")+"\n");
assert.deepEqual(JSON.parse(countReply.trim().split("\n").at(-1)).result.structuredContent,{rows:3,columns:6,text:countOutput});
const pivotInput=JSON.stringify([["區","月","收入"],["甲","02","9007199254740993.1"],["乙","01","7"],["甲","02",".20"],["甲","01","0"]]);
const pivotQuery={header:true,group_by:[1],pivot:[2],sum:[3]};
const pivotOutput="區,02,01\n甲,9007199254740993.3,0\n乙,,7";
assert.equal(invoke(["--table","json","csv","--query",JSON.stringify(pivotQuery)],pivotInput),pivotOutput);
assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"json",to:"csv",query:pivotQuery}])],pivotInput),pivotOutput);
const pivotMessages=messages.trim().split("\n").map(line=>JSON.parse(line));
pivotMessages.at(-1).params.arguments={from:"json",to:"csv",text:pivotInput,query:JSON.stringify(pivotQuery)};
const pivotReply=invoke(["--mcp","--allow","table_query"],pivotMessages.map(m=>JSON.stringify(m)).join("\n")+"\n");
assert.deepEqual(JSON.parse(pivotReply.trim().split("\n").at(-1)).result.structuredContent,{rows:3,columns:3,text:pivotOutput});
const multiPivot={...pivotQuery,avg:[3]};
const multiPivotOutput="區,02_sum_3,02_avg_3,01_sum_3,01_avg_3\n甲,9007199254740993.3,4503599627370496.65,0,0\n乙,,,7,7";
assert.equal(invoke(["--table","json","csv","--query",JSON.stringify(multiPivot)],pivotInput),multiPivotOutput);
assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"json",to:"csv",query:multiPivot}])],pivotInput),multiPivotOutput);
pivotMessages.at(-1).params.arguments.query=JSON.stringify(multiPivot);
const multiReply=invoke(["--mcp","--allow","table_query"],pivotMessages.map(m=>JSON.stringify(m)).join("\n")+"\n");
assert.deepEqual(JSON.parse(multiReply.trim().split("\n").at(-1)).result.structuredContent,{rows:3,columns:5,text:multiPivotOutput});

const pivotTotals={...multiPivot,pivot_totals:true};
const totalsOutput="區,02_sum_3,02_avg_3,01_sum_3,01_avg_3,total_sum_3,total_avg_3\n甲,9007199254740993.3,4503599627370496.65,0,0,9007199254740993.3,3002399751580331.1\n乙,,,7,7,7,7";
assert.equal(invoke(["--table","json","csv","--query",JSON.stringify(pivotTotals)],pivotInput),totalsOutput);
assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"json",to:"csv",query:pivotTotals}])],pivotInput),totalsOutput);
pivotMessages.at(-1).params.arguments.query=JSON.stringify(pivotTotals);
const totalsReply=invoke(["--mcp","--allow","table_query"],pivotMessages.map(m=>JSON.stringify(m)).join("\n")+"\n");
assert.deepEqual(JSON.parse(totalsReply.trim().split("\n").at(-1)).result.structuredContent,{rows:3,columns:7,text:totalsOutput});
const bothTotals={...pivotTotals,pivot_column_totals:true};
const bothOutput=totalsOutput+"\ntotal,9007199254740993.3,4503599627370496.65,7,3.5,9007199254741000.3,2251799813685250.075";
assert.equal(invoke(["--table","json","csv","--query",JSON.stringify(bothTotals)],pivotInput),bothOutput);
assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"json",to:"csv",query:bothTotals}])],pivotInput),bothOutput);
pivotMessages.at(-1).params.arguments.query=JSON.stringify(bothTotals);
const bothReply=invoke(["--mcp","--allow","table_query"],pivotMessages.map(m=>JSON.stringify(m)).join("\n")+"\n");
assert.deepEqual(JSON.parse(bothReply.trim().split("\n").at(-1)).result.structuredContent,{rows:4,columns:7,text:bothOutput});
for(const term of ["樞紐欄總計","pivot column totals","ピボット列総計","피벗 열 총계","樞紐列總計","pivot row totals","樞紐分析表","pivot table","ピボットテーブル","피벗 테이블"])
  assert.equal(JSON.parse(invoke(["--find-tools",term,"--limit","1","--json"])).matches[0].tool.name,"table_query",term);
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
const multiInput=JSON.stringify([["Team","Cost","Code"],["A","2","z"],["B","12","y"],["A","11","x"],["B","1","w"],["A","11","t"]]);
const multiOutput={all:"Team,Cost,Code\nA,11,x\nA,11,t",any:"Team,Cost,Code\nA,11,x\nA,11,t\nA,2,z\nB,12,y"};
for(const filter_mode of ["all","any"]){
  const query={header:true,filter_mode,filter:[{column:1,equals:"A"},{column:2,number:{gte:"10"}}],
    sort:[{column:1},{column:2,descending:true,numeric:true}]};
  const args={from:"json",to:"csv",text:multiInput,query:JSON.stringify(query)};
  assert.equal(invoke(["--table","json","csv","--query",args.query],multiInput),multiOutput[filter_mode]);
  assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"json",to:"csv",query}])],multiInput),multiOutput[filter_mode]);
  const lines=messages.trim().split("\n");
  const request=JSON.parse(lines.pop());
  request.params.arguments=args;
  const result=JSON.parse(invoke(["--mcp"],[...lines,JSON.stringify(request),""].join("\n")).trim().split("\n").at(-1));
  assert.equal(result.result.structuredContent.text,multiOutput[filter_mode]);
}
const blankInput=JSON.stringify([["ID","值"],["A",""],["B"," \t\r\n"],["C","0"],["D","　"]]);
const blankCases=[["blank",true,"ID\nA\nB"],["filled",false,"ID\nC\nD"]];
const textInput=JSON.stringify([["ID","檔名"],["A","台北🎵.csv"],["B","台北.csv.bak"],["C"," 台北.CSV"],["D",""]]);
const textCases=[
  ["starts_with","台北","ID\nA\nB"],["ends_with",".csv","ID\nA"],
  ["not_equals","台北.csv.bak","ID\nA\nC\nD"],["not_contains","🎵","ID\nB\nC\nD"]
];
for(const [input,condition,expected] of [
  ...blankCases.map(([,blank,out])=>[blankInput,{blank},out]),
  ...textCases.map(([op,value,out])=>[textInput,{[op]:value},out])
]){
  const query={header:true,filter:{column:2,...condition},columns:[1]};
  const args={from:"json",to:"csv",text:input,query:JSON.stringify(query)};
  assert.equal(invoke(["--table","json","csv","--query",args.query],input),expected);
  assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"json",to:"csv",query}])],input),expected);
  const lines=messages.trim().split("\n");
  const request=JSON.parse(lines.pop());
  request.params.arguments=args;
  const result=JSON.parse(invoke(["--mcp","--allow","table_query"],[...lines,JSON.stringify(request),""].join("\n")).trim().split("\n").at(-1));
  assert.equal(result.result.structuredContent.text,expected);
}
const queryDir=fs.mkdtempSync(require("node:path").join(require("node:os").tmpdir(),"agenticos-query-"));
const runFile=(text,input=multiInput)=>{
  const file=queryDir+"/設定.json";
  fs.writeFileSync(file,text);
  return invoke(["--table","json","csv","--query-file",file],input);
};
assert.equal(runFile("\uFEFF"+JSON.stringify({header:true,columns:[1]})),"Team\nA\nB\nA\nB\nA");
for(const bad of ["{}",'{"bad":2}'].map((v,i)=>i?v:v+" ".repeat(32767))){
  const file=queryDir+"/invalid.json";
  fs.writeFileSync(file,bad);
  const result=spawnSync(binary,["--table","json","csv","--query-file",file],{input:multiInput});
  assert.notEqual(result.status,0);
  assert.equal(result.stdout.length,0);
}
process.on("exit",()=>fs.rmSync(queryDir,{recursive:true,force:true}));
const mainSheet="sku,shop\n01,A\n01,A\n1,B\n,A",lookupSheet="site\tcode\tprice\nA\t01\t9\nB\t01\t8\nA\t\t3";
const joinCases={left:"sku,shop,price\n01,A,9\n01,A,9\n1,B,\n,A,",inner:"sku,shop,price\n01,A,9\n01,A,9",anti:"sku,shop\n1,B\n,A",
  full:"sku,shop,price\n01,A,9\n01,A,9\n1,B,\n,A,\n01,B,8\n,A,3",
  right:"sku,shop,price\n01,A,9\n01,A,9\n01,B,8\n,A,3",
  unmatched:"sku,shop,price\n1,B,\n,A,\n01,B,8\n,A,3"};
const lookupFile=queryDir+"/lookup.tsv";
fs.writeFileSync(lookupFile,lookupSheet);
for(const [mode,want] of Object.entries(joinCases)){
  const join=JSON.stringify({mode,left:[1,2],right:[2,1]});
  assert.equal(invoke(["--table","csv","csv","--join","tsv",lookupFile,join],mainSheet),want);
  const args={from:"csv",to:"csv",lookup_format:"tsv",text:mainSheet,lookup:lookupSheet,join};
  const requests=messages.trim().split("\n").map(line=>JSON.parse(line));
  requests[2].params={name:"table_join",arguments:args};
  const mcp=invoke(["--mcp","--allow","table_join"],requests.map(r=>JSON.stringify(r)).join("\n")+"\n");
  const result=JSON.parse(mcp.trim().split("\n").at(-1)).result;
  assert.deepEqual(result.structuredContent,{text:want,rows:want.split("\n").length,columns:mode==="anti"?2:3});
}
for(const term of ["跨表查找","join CSV","表の結合","표 병합"])
  assert.equal(JSON.parse(invoke(["--find-tools",term,"--limit","1","--json"])).matches[0].tool.name,"table_join",term);
const duplicateInput="店,號,額\n甲,01,5\n乙,01,6\n甲,1,4\n甲,01,10\n乙,01,8";
const duplicateCases={
  first:"店,號,額\n甲,01,5\n乙,01,6\n甲,1,4",
  last:"店,號,額\n甲,1,4\n甲,01,10\n乙,01,8",
  single:"店,號,額\n甲,1,4",
  repeated:"店,號,額\n甲,01,5\n乙,01,6\n甲,01,10\n乙,01,8"
};
for(const [keep,want] of Object.entries(duplicateCases)){
  const query={header:true,dedup:{columns:[1,2],keep}};
  assert.equal(invoke(["--table","csv","csv","--query",JSON.stringify(query)],duplicateInput),want);
  assert.equal(invoke(["--transform",JSON.stringify([{op:"table_query",from:"csv",to:"csv",query}])],duplicateInput),want);
  const requests=messages.trim().split("\n").map(line=>JSON.parse(line));
  requests[2].params.arguments={text:duplicateInput,from:"csv",to:"csv",query:JSON.stringify(query)};
  const output=invoke(["--mcp","--allow","table_query"],requests.map(r=>JSON.stringify(r)).join("\n")+"\n");
  assert.equal(JSON.parse(output.trim().split("\n").at(-1)).result.structuredContent.text,want);
}
async function check(engine){
  const browser=await engine.launch(engine===webkit&&process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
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
      await page.selectOption("#from","csv");
      await page.selectOption("#to","csv");
      const mixed='ＩD,名稱\nＡb０01,"＝１+２　日\nZ９"';
      for(const [action,want] of Object.entries({
        halfwidth:'ID,名稱\nAb001,"＝1+2　日\nZ9"',
        fullwidth:'ＩＤ,名稱\nＡｂ００１,"＝１+２　日\nＺ９"'
      })){
        await page.fill("#source",mixed);
        await page.selectOption("#action",action);
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),want);
        assert.equal(await page.inputValue("#source"),mixed);
        assert.equal(invoke(["--table","csv","csv","--action",action],mixed),want);
        assert.equal(invoke(["--transform",JSON.stringify([{op:"table",from:"csv",to:"csv",action}])],mixed),want);
      }
      await page.selectOption("#to","records");
      await page.fill("#source","ＩＤ,ID\n01,02");
      await page.selectOption("#action","halfwidth");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"");
      assert.ok(await page.isDisabled("#export"));
      await page.selectOption("#to","csv");
      const messy=" ID , ,名稱\n001,, 甲  乙 \n , ,\n0,,=2+2";
      await page.fill("#source",messy);
      for(const [action,want] of Object.entries({
        trim:"ID,,名稱\n001,,甲  乙\n,,\n0,,=2+2",
        drop_blank_rows:" ID , ,名稱\n001,, 甲  乙 \n0,,=2+2",
        drop_blank_columns:" ID ,名稱\n001, 甲  乙 \n ,\n0,=2+2",
        clean:"ID,名稱\n001,甲  乙\n0,=2+2"
      })){
        await page.selectOption("#action",action);
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),want);
        assert.equal(await page.inputValue("#source"),messy);
        assert.equal(invoke(["--transform",JSON.stringify([{op:"table",from:"csv",to:"csv",action}])],messy),want);
      }
      await page.fill("#source",",\n , ");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"");
      assert.ok(await page.isDisabled("#export"));
      const gaps="區,項,碼\n,甲,001\n北, ,\n,乙,0\n南,,";
      await page.fill("#source",gaps);
      for(const [action,want] of Object.entries({
        fill_right:"區,項,碼\n,甲,001\n北,北,北\n,乙,0\n南,南,南",
        fill_left:"區,項,碼\n甲,甲,001\n北, ,\n乙,乙,0\n南,,",
        fill_down:"區,項,碼\n,甲,001\n北,甲,001\n北,乙,0\n南,乙,0",
        fill_up:"區,項,碼\n北,甲,001\n北,乙,0\n南,乙,0\n南,,"
      })){
        await page.selectOption("#action",action);
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),want);
        assert.equal(await page.inputValue("#source"),gaps);
        const steps=[{op:"table",from:"csv",to:"csv",action}];
        assert.equal(invoke(["--transform",JSON.stringify(steps)],gaps),want);
      }
      if(locale==="zh-TW"){
        await page.fill("#source","區,值\n,1\n,2\n"+"字".repeat(44000)+",3");
        await page.click("#convert");
        assert.match(await page.textContent("#status"),/256 KiB/);
        assert.equal(await page.inputValue("#result"),"");
      }
      await page.selectOption("#action","query");
      await page.selectOption("#to","csv");
      await page.fill("#source",listInput);
      await page.check("#heading");
      for(const [op,text,values,want] of listCases){
        await page.selectOption("#match",op);
        await page.fill("#term",text);
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),want);
        await page.click("#editQuery");
        assert.deepEqual(JSON.parse(await page.inputValue("#queryText")).filter,[{column:1,[op]:values}]);
        await page.click("#applyQuery");
        assert.equal(await page.inputValue("#term"),JSON.stringify(values));
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),want);
      }
      for(const bad of ["[]","[1]","A,,B"]){
        await page.fill("#term",bad);
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),"");
        assert.ok(await page.isDisabled("#export"));
      }
      await page.click("#clear");
      await page.fill("#source",duplicateInput);
      await page.check("#heading");
      assert.ok(await page.isDisabled("#keep"));
      await page.fill("#dedupKeys","1,2");
      for(const [keep,want] of Object.entries(duplicateCases)){
        await page.selectOption("#keep",keep);
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),want);
        await page.click("#editQuery");
        const spec=JSON.parse(await page.inputValue("#queryText"));
        assert.deepEqual(spec.dedup,{columns:[1,2],keep});
        await page.click("#applyQuery");
        assert.equal(await page.inputValue("#result"),want);
      }
      await page.click("#clear");
      assert.ok(await page.isDisabled("#keep"));
      await page.selectOption("#action","join");
      await page.selectOption("#to","csv");
      await page.fill("#source",mainSheet);
      await page.selectOption("#lookupFormat","tsv");
      await page.fill("#lookup",lookupSheet);
      await page.fill("#leftKeys","1,2");
      await page.fill("#rightKeys","2,1");
      for(const [mode,want] of Object.entries(joinCases)){
        await page.selectOption("#joinMode",mode);
        await page.press("#lookup","Control+Enter");
        assert.equal(await page.inputValue("#result"),want);
        await page.click("#preview");
        assert.equal(await page.locator("tbody tr.heading").count(),1);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      }
      await page.check("#joinSource");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"sku,shop,price,_source\n1,B,,left\n,A,,left\n01,B,8,right\n,A,3,right");
      await page.uncheck("#joinSource");
      await page.fill("#lookup",lookupSheet+"\nA\t01\t5");
      await page.click("#convert");
      assert.ok(await page.isVisible("#status.invalid"));
      assert.ok(await page.isDisabled("#copy"));
      assert.equal(await page.inputValue("#result"),"");
      await page.click("#clear");
      await page.selectOption("#action","convert");
      await page.selectOption("#to","json");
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
      await page.fill("#source",multiInput);
      await page.check("#heading");
      await page.selectOption("#match","equals");
      await page.fill("#term","A");
      await page.click("#addFilter");
      await page.selectOption("#filters .rule:last-child .match","gte");
      await page.fill("#filters .rule:last-child .field","2");
      await page.fill("#filters .rule:last-child .term","10");
      await page.selectOption("#direction","asc");
      await page.click("#addSort");
      await page.selectOption("#sorts .rule:last-child .direction","numeric-desc");
      await page.click("#convert");
      assert.ok(await page.isDisabled("#copy"));
      await page.fill("#sorts .rule:last-child .order","2");
      for(const mode of ["all","any"]){
        await page.selectOption("#filterMode",mode);
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),multiOutput[mode]);
      }
      assert.ok(await page.evaluate(()=>["options","filters","sorts"].every(id=>{
        const el=document.getElementById(id);return el.scrollWidth<=el.clientWidth+1;
      })));
      await page.click("#editQuery");
      const settings=await page.inputValue("#queryText");
      const spec=JSON.parse(settings);
      assert.deepEqual(spec.filter,[{column:1,equals:"A"},{column:2,number:{gte:"10"}}]);
      assert.deepEqual(spec.sort,[{column:1},{column:2,numeric:true,descending:true}]);
      assert.equal(spec.filter_mode,"any");
      assert.equal(runFile(settings),multiOutput.any);
      const batch=messages.trim().split("\n");
      const call=JSON.parse(batch.pop());
      call.params.arguments={text:multiInput,from:"json",to:"csv",query:settings};
      const replies=invoke(["--mcp","--allow","table_query"],[...batch,JSON.stringify(call),""].join("\n"));
      assert.equal(JSON.parse(replies.trim().split("\n").at(-1)).result.structuredContent.text,multiOutput.any);
      assert.ok(await page.evaluate(()=>document.getElementById("settings").scrollWidth<=document.getElementById("settings").clientWidth+1));
      for(const bad of ['{"dedup":{"columns":[]}}','{"dedup":{"columns":[1,1]}}','{"dedup":{"columns":[1],"keep":"all"}}','{"filter":{"column":1,"blank":"true"}}','{"filter":{"column":1,"blank":false,"equals":"A"}}','{"offset":-1}','{"limit":32769}','{"limit":1.2}','{"unknown":true}','{"columns":[1],"columns":[2]}','{"header":1}','{"filter":[]}',
          '{"columns":[4]}','{"sum":[1]}','{"sort":{"column":1,"descending":"yes"}}','{"filter":{"column":1,"equals":"x","contains":"y"}}',
          '{"filter":{"column":1,"number":{"between":["3","2"]}}}','{"columns":[1,1]}','{"filter":[{"column":1,"equals":"'+("字".repeat(11000))+'"}]}']){
        await page.fill("#queryText",bad);
        await page.click("#applyQuery");
        assert.ok(await page.isVisible("#settings"),bad.slice(0,70));
        assert.ok(await page.textContent("#queryNotice"));
        assert.equal(await page.inputValue("#result"),multiOutput.any);
        assert.equal(await page.inputValue("#term"),"A");
      }
      const aggregate={header:true,filter:{column:2,number:{between:["2","12"]}},group_by:[1],sum:[2],avg:[2],max:[2],min:[2],sort:{column:3,descending:true,numeric:true},columns:[1,3,4]};
      await page.fill("#queryText",JSON.stringify(aggregate));
      await page.press("#queryText","Control+Enter");
      assert.ok(await page.isHidden("#settings"));
      assert.equal(await page.inputValue("#result"),runFile(JSON.stringify(aggregate)));
      assert.equal(await page.inputValue("#upper"),"12");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),runFile(JSON.stringify(aggregate)));
      await page.fill("#offset","1");
      await page.fill("#limit","1");
      await page.click("#convert");
      const paged=JSON.stringify({...aggregate,offset:1,limit:1});
      const pageText=runFile(paged);
      assert.equal(await page.inputValue("#result"),pageText);
      call.params.arguments.query=paged;
      const pagedReplies=invoke(["--mcp","--allow","table_query"],[...batch,JSON.stringify(call),""].join("\n"));
      assert.equal(JSON.parse(pagedReplies.trim().split("\n").at(-1)).result.structuredContent.text,pageText);
      await page.click("#editQuery");
      const savedPage=JSON.parse(await page.inputValue("#queryText"));
      assert.equal(savedPage.limit,1);
      assert.equal(savedPage.offset,1);
      await page.fill("#queryText",JSON.stringify({...aggregate,limit:0}));
      await page.click("#applyQuery");
      assert.equal(await page.inputValue("#limit"),"0");
      assert.equal(await page.inputValue("#result"),runFile(JSON.stringify({...aggregate,limit:0})));
      await page.click("#editQuery");
      await page.fill("#queryText",settings);
      await page.click("#applyQuery");
      assert.equal(await page.inputValue("#result"),multiOutput.any);
      await page.click("#sorts .rule:last-child button");
      assert.equal(await page.inputValue("#result"),"");
      await page.click("#filters .rule:last-child button");
      assert.ok(await page.isHidden("#filterMode"));
      await page.click("#addFilter");
      await page.click("#addSort");
      await page.click("#clear");
      assert.equal(await page.locator(".rule").count(),2);
      assert.equal(await page.inputValue("#filterMode"),"all");
      await page.fill("#source",blankInput);
      await page.check("#heading");
      await page.fill("#columns","1");
      for(const [op,blank,expected] of blankCases){
        await page.selectOption("#match",op);
        await page.fill("#field","2");
        assert.ok(await page.isHidden("#term"));
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),expected);
        await page.click("#editQuery");
        assert.deepEqual(JSON.parse(await page.inputValue("#queryText")).filter,[{column:2,blank}]);
        await page.click("#applyQuery");
        assert.equal(await page.inputValue("#match"),op);
        assert.equal(await page.inputValue("#result"),expected);
      }
      await page.fill("#source",textInput);
      for(const [op,value,expected] of textCases){
        await page.selectOption("#match",op);
        await page.fill("#term",value);
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),expected);
        await page.click("#editQuery");
        assert.deepEqual(JSON.parse(await page.inputValue("#queryText")).filter,[{column:2,[op]:value}]);
        await page.click("#applyQuery");
        assert.equal(await page.inputValue("#match"),op);
        assert.equal(await page.inputValue("#term"),value);
        assert.equal(await page.inputValue("#result"),expected);
      }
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
      await page.fill("#source",wide);
      await page.check("#heading");
      await page.fill("#unpivot","3,2");
      await page.click("#convert");
      assert.ok(await page.isDisabled("#copy"));
      await page.fill("#sum","");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),unfolded);
      await page.click("#editQuery");
      assert.deepEqual(JSON.parse(await page.inputValue("#queryText")),unpivot);
      await page.click("#applyQuery");
      assert.equal(await page.inputValue("#result"),unfolded);
      await page.fill("#unpivot","");
      await page.fill("#source",pivotInput);
      await page.check("#heading");
      await page.fill("#group","1");
      await page.fill("#pivot","2");
      await page.fill("#sum","3");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),pivotOutput);
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.click("#editQuery");
      assert.deepEqual(JSON.parse(await page.inputValue("#queryText")),pivotQuery);
      await page.click("#applyQuery");
      assert.equal(await page.inputValue("#result"),pivotOutput);
      await page.fill("#avg","3");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),multiPivotOutput);
      await page.click("#editQuery");
      assert.deepEqual(JSON.parse(await page.inputValue("#queryText")),multiPivot);
      await page.click("#applyQuery");
      assert.equal(await page.inputValue("#result"),multiPivotOutput);
      await page.check("#pivotTotals");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),totalsOutput);
      await page.click("#editQuery");
      assert.deepEqual(JSON.parse(await page.inputValue("#queryText")),pivotTotals);
      await page.click("#applyQuery");
      assert(await page.isChecked("#pivotTotals"));
      assert.equal(await page.inputValue("#result"),totalsOutput);
      assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.check("#pivotColumnTotals");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),bothOutput);
      await page.click("#editQuery");
      assert.deepEqual(JSON.parse(await page.inputValue("#queryText")),bothTotals);
      await page.fill("#queryText",JSON.stringify({...bothTotals,offset:1,limit:1,columns:[1,7]}));
      await page.click("#applyQuery");
      assert.equal(await page.inputValue("#result"),"區,total_avg_3\n乙,7\ntotal,2251799813685250.075");
      assert(await page.isChecked("#pivotColumnTotals"));
      await page.click("#editQuery");
      await page.fill("#queryText",JSON.stringify({...pivotQuery,pivot_column_totals:true,running_sum:[3]}));
      await page.click("#applyQuery");
      assert.equal(await page.inputValue("#result"),"區,02,01,running_sum_3\n甲,9007199254740993.3,0,0\n乙,,7,7\ntotal,9007199254740993.3,7,");
      assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.click("#editQuery");
      await page.fill("#queryText",JSON.stringify(pivotTotals));
      await page.click("#applyQuery");
      assert(!await page.isChecked("#pivotColumnTotals"));
      await page.uncheck("#pivotTotals");
      await page.fill("#avg","");
      await page.fill("#sum","");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"區,02,01\n甲,2,1\n乙,,1");
      await page.fill("#pivot","1");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"");
      await page.click("#clear");
      assert.equal(await page.inputValue("#pivot"),"");
      await page.fill("#source",statsInput);
      await page.check("#heading");
      await page.fill("#group","1");
      for(const op of ["sum","avg","min","max"])await page.fill("#"+op,"2");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),statsOutput);
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.click("#clear");
      await page.fill("#source",countInput);
      await page.check("#heading");
      await page.fill("#group","1");
      await page.fill("#blank","2");
      await page.fill("#duplicates","2");
      await page.fill("#nonblank","2");
      await page.fill("#distinct","2");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),countOutput);
      await page.fill("#blank","");
      await page.fill("#nonblank","");
      await page.fill("#distinct","");
      await page.fill("#pivot","3");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"店,1,2\n北,1,0\n南,0,0");
      await page.fill("#duplicates","");
      await page.fill("#distinct","2");
      await page.fill("#pivot","3");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"店,1,2\n北,2,0\n南,0,2");
      await page.click("#clear");
      await page.fill("#source",medianInput);
      await page.check("#heading");
      await page.fill("#group","1");
      await page.fill("#pivot","3");
      await page.fill("#median","2");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),medianOutput);
      await page.fill("#pivot","");
      for(const id of ["median","q1","q3","iqr"])await page.fill("#"+id,"2");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),quartileOutput);
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      for(const id of ["median","q1","q3","iqr"])await page.fill("#"+id,"");
      await page.fill("#pivot","3");

      assert.equal(await page.textContent("#rangeLabel"),{"zh-TW":"全距欄",en:"Range",ja:"範囲差",ko:"범위 차이"}[locale]);
      await page.fill("#range","2");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),rangeOutput);
      await page.fill("#pivot","");
      await page.fill("#min","2");
      await page.fill("#max","2");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),invoke(["--table","json","csv","--query",
        JSON.stringify({header:true,group_by:[1],min:[2],max:[2],range:[2]})],medianInput));
      await page.click("#clear");
      assert.equal(await page.textContent("#modeLabel"),{"zh-TW":"眾數欄",en:"Mode",ja:"最頻値",ko:"최빈값"}[locale]);
      await page.fill("#source",modeInput);
      await page.check("#heading");
      await page.fill("#group","1");
      await page.fill("#first_nonblank","2");
      await page.fill("#last_nonblank","2");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),endpointsOutput);
      assert.equal(await page.textContent("#first_nonblankLabel"),{"zh-TW":"首筆非空白值",en:"First nonblank",ja:"最初の空欄以外の値",ko:"첫 번째 빈칸 제외 값"}[locale]);
      await page.fill("#first_nonblank","");
      await page.fill("#pivot","3");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),modePivot);
      await page.fill("#pivot","");
      await page.fill("#last_nonblank","");
      await page.fill("#mode","2");
      await page.fill("#distinct","2");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),modeOutput);
      await page.fill("#distinct","");
      await page.fill("#pivot","3");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),modePivot);
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.click("#clear");
      for(const op of ["avg","min","max","distinct","nonblank","median","range","mode","first_nonblank","last_nonblank"])assert.equal(await page.inputValue("#"+op),"");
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
      await page.selectOption("#action","query");
      await page.check("#heading");
      await page.click("#editQuery");
      await page.click("#copyQuery");
      assert.equal(await page.evaluate(()=>calls.at(-1)),'clip\n{"header":true}');
      await page.evaluate(()=>window.response="S\t設定.json");
      await page.click("#saveQuery");
      assert.equal(await page.evaluate(()=>calls.at(-1)),'table-copy\njson\n{"header":true}');
      assert.ok((await page.textContent("#queryNotice")).includes("設定.json"));
      const draftBefore=await page.inputValue("#queryText");
      for(const bad of ["C","E\tio",'D\tbad.json\n{"sum":[0]}']){
        await page.evaluate(v=>window.response=v,bad);
        await page.click("#loadQuery");
        assert.equal(await page.inputValue("#queryText"),draftBefore);
      }
      const fileQuery='{"header":true,"columns":[2]}';
      await page.evaluate(v=>window.response="D\t範本.json\n"+v,fileQuery);
      await page.click("#loadQuery");
      assert.equal(await page.evaluate(()=>calls.at(-1)),"query-open");
      assert.equal(await page.inputValue("#queryText"),fileQuery);
      assert.equal(await page.inputValue("#columns"),"");
      await page.click("#applyQuery");
      assert.equal(await page.inputValue("#result"),'[["代號"],["001"]]');
      assert.equal(await page.textContent("#filename"),"報表.TSV");
      await page.click("#editQuery");
      await page.click("#cancelQuery");
      await page.selectOption("#action","convert");
      await page.fill("#source","keep");
      assert.ok(await page.isDisabled("#export"));
      async function selected(reply){
        await page.evaluate(value=>{
          window.response=value;
          window.dispatchEvent(new Event("agenticos-editor-open"));
        },reply);
      }
      await selected('D\tbad.jsonl\n{}\n\n[]');
      assert.ok(await page.isVisible("#status.invalid"));
      assert.match(await page.textContent("#status"),/3/);
      assert.equal(await page.inputValue("#source"),"keep");
      assert.ok(await page.isHidden("#locate"));
      await page.click("#clear");
      await selected('D\tlog.NDJSON\n\ufeff{"id":9007199254740993}\r\n\n{"n":1e999}');
      assert.equal(await page.inputValue("#from"),"jsonl");
      assert.equal(await page.inputValue("#result"),"id,n\n9007199254740993,\n,1e999");
      await page.click("#swap");
      const lines='{"id":"9007199254740993","n":""}\n{"id":"","n":"1e999"}';
      assert.equal(await page.inputValue("#result"),lines);
      await page.evaluate(()=>window.response="C");
      await page.click("#export");
      assert.equal(await page.evaluate(()=>calls.at(-1)),"table-copy\njsonl\n"+lines);
      await page.click("#swap");
      const duplicate='{"a":1,"\\u0061":2}';
      await page.fill("#source",'{"id":1}\n \n'+duplicate+"\n{}");
      await page.click("#convert");
      assert.equal(await page.getAttribute("#source","aria-invalid"),"true");
      await page.click("#locate");
      assert.equal(await page.locator("#source").evaluate(e=>e.value.slice(e.selectionStart,e.selectionEnd)),duplicate);
      await page.fill("#source",lines);
      assert.equal(await page.getAttribute("#source","aria-invalid"),null);
      assert.ok(await page.isHidden("#locate"));
      await page.fill("#source","keep");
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
      await page.selectOption("#action","join");
      await page.selectOption("#from","csv");
      await page.fill("#source",mainSheet);
      await page.evaluate(data=>window.response="D\t價格.tsv\n"+data,lookupSheet);
      await page.click("#lookupOpen");
      assert.equal(await page.inputValue("#lookupFormat"),"tsv");
      assert.equal(await page.inputValue("#source"),mainSheet);
      assert.equal(await page.inputValue("#lookup"),lookupSheet);
      await page.fill("#lookup","id\n1");
      await page.click("#lookupOpen");
      await page.click("#cancel");
      assert.equal(await page.inputValue("#lookup"),"id\n1");
      await page.evaluate(()=>window.response="D\t主表.csv\nid,qty\n1,3");
      await page.click("#open");
      await page.click("#discard");
      assert.equal(await page.inputValue("#source"),"id,qty\n1,3");
      assert.equal(await page.inputValue("#lookup"),"id\n1");
      assert.equal(await page.inputValue("#action"),"join");
      await page.evaluate(()=>window.dispatchEvent(new Event("agenticos-editor-close")));
      await page.click("#cancel");
      assert.equal(await page.evaluate(()=>calls.at(-1)),"stay");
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
