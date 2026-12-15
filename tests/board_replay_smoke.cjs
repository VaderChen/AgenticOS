"use strict";
// 用內建套件的回放規則逐手核對 CLI、一般和延後載入的 MCP。
const assert=require("node:assert/strict");
const {execFileSync,spawnSync}=require("node:child_process");
const {readFileSync}=require("node:fs");
const binary=process.argv[2];
const run=(args,input)=>execFileSync(binary,args,{input,encoding:"utf8",maxBuffer:16*1024*1024});
const packages=JSON.parse(run(["--bundled-apps-json"]));
const rules=readFileSync("apps/games/chess-rules.js","utf8");
const replay=new Function(rules+"\nreturn replayBoard;")();
const widths={go:["9","13","19"],gomoku:["11","13","15"]};
for (const game in widths) {
  const pkg=JSON.parse(packages.find(item=>item.id==="games."+game).package);
  assert(pkg.view.script.includes(rules));
  assert.match(run(["--find-tools","app:games."+game,"--limit","1"]),/board_replay/);
}
function expected(record) {
  const game=record.split(" ")[0], {n,frames}=replay(record,game,widths[game]);
  const {cells,winner,captures,score}=frames.at(-1);
  const moves=frames.length-1;
  const board=Array.from({length:n},(_,r)=>cells.slice(r*n,r*n+n).join(""));
  const result={game,size:n,moves,board,outcome:[null,"black","white","draw"][winner||0],next:winner?null:moves%2?"white":"black"};
  if (game==="go") {
    result.captures={black:captures[0],white:captures[1]};
    result.score=score?{black:score[0],white:score[1]}:null;
  }
  return result;
}
const cases=new Set(["go 19 S19 I1 pass B17","go 13 a1 b1 pass PASS","gomoku 13 M13 A1","go 9 pass pass"]);
for (const sequence of ["go 9 B9 A9 A8 pass pass","gomoku 11 A1 A2 B1 B2 C1 C2 D1 D2 E1",
    "gomoku 15 O15 E9 O14 D10 M8 C11 I4 B12 H3 A13"]) {
  const words=sequence.split(" ");
  for(let i=2;i<=words.length;i++)cases.add(words.slice(0,i).join(" "));
}
for(const record of cases){
  assert.deepEqual(JSON.parse(run(["--board-replay",record])),expected(record));
}
assert.deepEqual(JSON.parse(run(["--local-tool","board_replay",JSON.stringify({record:"go 9 B9 A9 A8 pass pass"})])).score,{black:81,white:6.5});
const ko="go 9 B2 B1 D2 D1 C3 C2 C1 C2";
assert.match(spawnSync(binary,["--board-replay",ko],{encoding:"utf8"}).stderr,/第 8 手重複盤面/);
for(const record of ["go 9 B9 A9 A8 A9",ko,"go 9 A1 A1","go 9 A0",
  "go 9 pass pass A2","go 9 J1","go 9 A01","go 9 Ａ1","gomoku 15 pass","gomoku 19 A1","gomoku 11 A1 A2 B1 B2 C1 C2 D1 D2 E1 F1"]) {
  const game=record.split(" ")[0];
  assert.throws(()=>replay(record,game,widths[game]),undefined,record);
  assert.notEqual(spawnSync(binary,["--board-replay",record]).status,0,record);
}
for(const deferred of [false,true]){
  const messages=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"}];
  for(const record of cases) {
    const params={name:"board_replay",arguments:{record}};
    messages.push({id:messages.length+1,method:"tools/call",params:deferred?{name:"agenticos.call",arguments:params}:params});
  }
  const input=messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n";
  const replies=run(["--mcp","--allow","board_replay",...(deferred?["--defer-tools"]:[])],input).trim().split("\n").map(JSON.parse);
  let id=3;
  for(const record of cases) {
    assert.deepEqual(replies.find(x=>x.id===id).result.structuredContent,expected(record),record);
    id++;
  }
}
console.log(cases.size,"組棋譜與非法落子、CLI、本機工具及兩種 MCP 模式通過");
const sourceRecord="go 9 B9 A9 A8 pass pass";
for(const [record,step,moves] of [[sourceRecord,0,""],[sourceRecord,2,"C9 B8"],
  [sourceRecord,3,"pass pass"],["gomoku 11 A1 A2 B1 B2 C1 C2 D1 D2 E1",7,"E1"]]){
  const branch=[...record.split(" ").slice(0,step+2),...moves.split(" ").filter(Boolean)].join(" ");
  const want={...expected(branch),branch_at:step,record:branch};
  const args={record,step:String(step),moves};
  assert.deepEqual(JSON.parse(run(["--board-replay",record,"--at",String(step),...(moves?["--moves",moves]:[])])),want);
  assert.deepEqual(JSON.parse(run(["--local-tool","board_variation",JSON.stringify(args)])),want);
  for(const deferred of [false,true]){
    const params={name:"board_variation",arguments:args};
    const messages=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},
      {method:"tools/call",id:2,params:deferred?{name:"agenticos.call",arguments:params}:params}];
    const input=messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n";
    const replies=run(["--mcp","--allow","board_variation",...(deferred?["--defer-tools"]:[])],input).trim().split("\n").map(JSON.parse);
    assert.deepEqual(replies.at(-1).result.structuredContent,want);
  }
}
const trial=replay(ko.slice(0,-3),"go",widths.go);
assert.throws(()=>trial.append("C2"));
trial.append("A9");trial.pop();trial.append("A9");
assert.throws(()=>trial.append("A9"));
for(const [record,step,moves] of [[sourceRecord,6,""],[sourceRecord,5,"C2"],[ko.slice(0,-3),7,"C2"],[ko,1,"A1"]]){
  assert.notEqual(spawnSync(binary,["--board-replay",record,"--at",String(step),"--moves",moves]).status,0);
}
console.log("試下、取回指定局面、劫爭與終局限制通過");
