"use strict";
// 以打包後的桌面規則核對所有 3×2 盤面。正確旗子只會放在雷上。
const assert=require("node:assert/strict");
const {execFileSync,spawnSync}=require("node:child_process");
const {readFileSync}=require("node:fs");
const binary=process.argv[2];
const run=(args,input)=>execFileSync(binary,args,{input,encoding:"utf8",maxBuffer:16*1024*1024});
const pkg=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(p=>p.id==="games.minesweeper").package);
const rules=readFileSync("apps/games/mines-rules.js","utf8");
assert(pkg.view.script.includes(rules));
const infer=new Function(rules+"\nreturn findMineClue;")();
function solve(board){
  const rows=board.split("/"),w=rows[0].length,chars=[...rows.join("")];
  const visible=new Proxy(chars,{get(a,i){assert.match(a[i],/^[0-8]$/);return Number(a[i]);}});
  const clue=infer(visible,chars.map(c=>c==="F"),chars.map(c=>/^[0-8]$/.test(c)),w,rows.length);
  const pos=i=>[1+Math.floor(i/w),1+i%w];
  if(!clue)return {action:"none",sources:[],cells:[]};
  return {action:clue.action,sources:(clue.sources||[clue.index,clue.second]).filter(i=>i!==undefined).map(pos),
    cells:clue.covered.map(pos)};
}
const cases=new Set(["11#/###","#11/###","13#/###","14#/###","F0/##","1##/###","1F#/###","0#","F#","##/##","1#2/###"]);
const linked="1#3#1####/#########", forced="2#23#####/#########", conflict="####/1#31/####";
for(const board of [linked,forced,conflict])cases.add(board);
assert.deepEqual(solve(linked),{action:"open",sources:[[1,1],[1,3],[1,5]],cells:[[1,6],[2,1],[2,5],[2,6]]});
assert.deepEqual(solve(forced),{action:"flag",sources:[[1,1],[1,3],[1,4]],cells:[[1,5],[2,1],[2,5]]});
assert.deepEqual(solve(conflict),{action:"conflict",sources:[[2,1],[2,3],[2,4]],cells:[]});
const limited=new Function(rules+"\nreturn linkedMineClue;")();
const regions=[{index:0,covered:[1,9,10],missing:1},{index:2,covered:[1,3,10,11,12],missing:3},
  {index:4,covered:[3,5,12,13,14],missing:1}];
assert.equal(limited(regions,24),null);
assert.equal(limited(regions).action,"open");
// 獨立窮舉九個未翻格的 512 種配置，驗證每種公開數字組合下的推薦都成立。
const unknown=[1,3,5,6,7,8,9,10,11], solutions=new Map();
for(let mask=0;mask<512;mask++){
  const mines=unknown.filter((_,bit)=>mask&(1<<bit));
  const counts=[0,2,4].map(x=>mines.filter(i=>Math.abs(i%6-x)<=1).length);
  const key=counts.join("#")+"#/######";
  if(!solutions.has(key))solutions.set(key,[]);
  solutions.get(key).push(mines);
}
for(const [key,layouts] of solutions){
  const hint=solve(key);
  assert.notEqual(hint.action,"conflict",key);
  for(const [r,c] of hint.cells)
    assert(layouts.every(mines=>mines.includes((r-1)*6+c-1)===(hint.action==="flag")),key);
  if(hint.action==="none")for(const cell of unknown){
    assert(layouts.some(mines=>mines.includes(cell)) && layouts.some(mines=>!mines.includes(cell)),key);
  }
  cases.add(key);
}
for(let n=0;n<4096;n++){
  const state=Array.from({length:6},(_,i)=>(n>>(2*i))&3);
  const text=state.map((s,i)=>s===3?"F":s!==1?"#":String(state.filter((t,j)=>t>=2&&Math.abs(i%3-j%3)<=1).length)).join("");
  const board=text.slice(0,3)+"/"+text.slice(3),res=solve(board);
  assert.notEqual(res.action,"conflict",board);
  for(const [r,c] of res.cells)assert.equal(state[3*(r-1)+c-1],res.action==="open"?0:2,board);
  if(n%83===0)cases.add(board);
}
assert.deepEqual(solve("11#/###").cells,[[1,3],[2,3]]);
assert.deepEqual(solve("#11/###").cells,[[1,1],[2,1]]);
assert.equal(solve("13#/###").action,"flag");
assert.equal(solve("14#/###").action,"conflict");
assert.equal(solve("1#2/###").action,"open");
for(const board of ["","###/#","9#", "##//##","a","#".repeat(17)])assert.notEqual(spawnSync(binary,["--mines-hint",board]).status,0);
assert.match(run(["--find-tools","app:games.minesweeper","--limit","1"]),/mines_hint/);
for(const board of [...cases].slice(0,14)){
  assert.deepEqual(JSON.parse(run(["--mines-hint",board])),solve(board));
  assert.deepEqual(JSON.parse(run(["--local-tool","mines_hint",JSON.stringify({board})])),solve(board));
}
// 每批保留在 MCP 的等候佇列容量內，同時驗證兩種派送方式。
const allBoards=[...cases];
for(const deferred of [false,true])for(let start=0;start<allBoards.length;start+=32){
  const batch=allBoards.slice(start,start+32);
  const msgs=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"}];
  for(const board of batch){
    const params={name:"mines_hint",arguments:{board}};
    msgs.push({id:msgs.length+1,method:"tools/call",params:deferred?{name:"agenticos.call",arguments:params}:params});
  }
  const data=run(["--mcp","--allow","mines_hint",...(deferred?["--defer-tools"]:[])],
    msgs.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n").trim().split("\n").map(JSON.parse);
  let id=3;
  for(const board of batch){
    const reply=data.find(x=>x.id===id);
    assert(reply?.result,JSON.stringify(reply));
    assert.deepEqual(reply.result.structuredContent,solve(board),board); id++;
  }
}
console.log("4096 組小盤面、512 組多數字配置、命令列、本機工具與兩種 MCP 模式通過");
