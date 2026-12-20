const assert=require('node:assert/strict')
const {Table,forms,score,choices,waits,distance,advice,counts,masterMove,replayTable}=Function(require('fs').readFileSync(__dirname+'/rules.js','utf8')+';return {Table,forms,score,choices,waits,distance,advice,counts,masterMove,replayTable}')()
assert.deepEqual(choices([0,1,2,2,2,3,4],2,true,false).map(x=>x[0]),['胡','槓','碰','吃','吃','吃'])
function check(h,f,expected){
 const a=score(h,[],f,h.at(-1),0,0,true,null)
 for(const x of expected)assert.ok(a.some(([k])=>k===x),JSON.stringify(a))
}
check([27,28,29,30,31].flatMap(t=>[t,t,t]).concat(32,32),[34,35,36,37,38],['正花・梅','花槓・四季','大四喜','字一色','五暗刻'])
check([0,1,2,3,4,5,6].flatMap(t=>[t,t]).concat(7,7,7),[],['嚦咕嚦咕','清一色'])
check([31,32,33,0,1].flatMap(t=>[t,t,t]).concat(2,2),[],['大三元','混一色'])
for(const [t,name] of [[31,'紅中'],[32,'青發'],[33,'白板']]){
 check([0,1,2,3,4,5,9,10,11,18,19,20,t,t,t,26,26],[],['三元・'+name])
}
// 可重播的固定牌山序列，避免偶發測試無法重現。
let seed=0xace77
Math.random=()=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)/4294967296)
// 拒絕破損牌山、不合法的操作順序與不在手上的牌。
const saved=new Table([.5,.5,.5,.5],3)
const restore=(wall,moves)=>replayTable(saved.styles,3,0,0,0,wall,moves)
assert.throws(()=>restore([42,...saved.initial.slice(1)],[]),/牌山/)
assert.throws(()=>restore(saved.initial,[0]),/動作/)
assert.throws(()=>restore(saved.initial,[-2,-2]),/動作/)
const rounds=1200
let wins=0
for(let i=0;i<rounds;i++){
 const b=new Table([.2,.45,.5,.7],i%4,Math.floor(i/4)%4)
 for(let j=0;!b.result;j++){
  assert.ok(j<500)
  if(i<40&&b.phase==='play'&&b.turn===0&&!b.options.length){
   const details=[],move=b.expert(0,details)
   const {improving,...decision}=move
   assert.deepEqual(decision,b.expert(0))
   assert.equal(details.length,new Set(b.h[0]).size)
   // 獨立枚舉全部 34 種摸牌，核對教學的進張種類和餘張。
   const known=counts(b.h[0].concat(b.visible(0)))
   const rest=b.h[0].slice()
   rest.splice(rest.indexOf(move.discard),1)
   const gap=distance(rest,b.m[0].length)
   let outs=0
   const expected=[]
   known.forEach((n,t)=>{
    if(n<4&&(gap?distance([...rest,t],b.m[0].length)<gap:forms([...rest,t]).length)){expected.push(t);outs+=4-n}
   })
   assert.deepEqual(improving,expected)
   assert.deepEqual([move.gap,move.types,move.outs],[gap,expected.length,outs])
  }
  b.ai()
  const all=b.wall.concat(b.h.flat(),b.m.flat().flatMap(x=>x.g),b.r.flat(),b.f.flat())
  assert.equal(all.length,144)
  const inventory=Array(42).fill(0)
  all.forEach(t=>inventory[t]++)
  assert.ok(inventory.every((n,t)=>n===(t<34?4:1)))
  if(b.phase==='play'&&b.options.some(o=>o[0]==='胡'))assert.equal(distance(b.h[b.turn],b.m[b.turn].length),-1)
  if(b.phase==='claim'&&b.options.some(o=>o[0]==='胡'))assert.equal(distance(b.h[b.actor],b.m[b.actor].length),0)
  if(b.phase==='play')assert.equal(b.h[b.turn].length+3*b.m[b.turn].length,17)
 }
 const replay=replayTable(b.styles,b.level,b.dealer,b.round,b.streak,b.initial,b.movesLog)
 assert.deepEqual(replay,b)
 if(b.result.p>=0)wins++
 assert.equal(b.result.delta.reduce((a,b)=>a+b),0)
}
assert.ok(wins>0&&wins<rounds)
console.log(rounds,'局通過，胡牌',wins,'流局',rounds-wins)
function fixture(){
 const b=new Table([.4,.4,.4,.4],2,0,0,2)
 b.result=null;b.phase='draw';b.f=[[],[],[],[]];b.wall=Array(17).fill(0);b.wall[16]=41
 return b
}
for(const [player,label,from] of [[0,'八仙過海',0],[2,'七搶一',2]]){
 const b=fixture()
 b.f[0]=[34,35,36,37,38,39,40]
 b.take(player,true)
 assert.equal(b.result.a[0][0],label)
 assert.equal(b.result.from,from)
 assert.equal(b.result.delta[0],player===0?480:160)
}
const b=fixture()
b.m[0]=[{g:[0,0,0],hidden:false}]
b.h[0]=[0]
b.h[1]=[1,2,3,4,5,6,7,8,9,10,11,12,13,14,27,27]
b.moves=8
b.act(['加槓',0])
assert.equal(b.actor,1)
b.act(['胡'])
assert.ok(b.result.a.some(([k])=>k==='搶槓'))
assert.equal(b.result.delta[1],30+10*(5+b.result.a.reduce((s,x)=>s+x[1],0)))
const c=fixture()
c.wall[16]=6;c.phase='play';c.h[0]=[1,1,1,1,2,2,2,3,3,3,4,4,4,5,5,5,6]
c.act(['暗槓',1])
assert.equal(c.m[0][0].hidden,true)
assert.equal(c.h[0].length,14)
console.log('花胡、連莊、搶槓與暗槓補牌通過')
const hand=[0,1,2,3,4,5,11,12,13,19,20,21,30,30,30,31]
const sevenKinds=[27,27,27,27,...[28,29,30,31,32,33].flatMap(t=>[t,t])]
assert.equal(distance(sevenKinds,0),1)
assert.deepEqual(waits(sevenKinds),[])
const review=[]
masterMove([...sevenKinds,0],0,[],[],[],false,.5,review)
assert.deepEqual(review.find(x=>x.discard===0).improving,Array.from({length:27},(_,i)=>i))
assert.equal(distance(hand,0),0)
assert.deepEqual(waits(hand),[31])
const out=advice([...hand,28],[],[31,31]).find(o=>o.t===28)
assert.equal(out.outs,1)
assert.deepEqual(out.winning,[31])
const d=fixture()
d.m[2]=[{hidden:true,g:[30,30,30,30]}]
assert.deepEqual(d.visible(0),[])
assert.deepEqual(d.visible(2),[30,30,30,30])
const e=fixture()
e.turn=3;e.last=3;e.r[3]=[3]
e.h[0]=[1,2,3,3,4,5,10,12,14,15,17,22,23,28,31,32]
e.h[1]=[];e.h[2]=[]
e.responses()
assert.deepEqual(e.options.map(o=>o[0]),['碰','吃','吃','吃'])
e.act(['過'])
assert.equal(e.phase,'draw')
assert.equal(e.turn,0)
const f=fixture()
f.turn=3;f.last=31;f.r[3]=[31]
f.h[0]=[31,31];f.h[1]=hand.slice();f.h[2]=[]
f.responses()
assert.equal(f.actor,1)
assert.equal(f.options[0][0],'胡')
f.act(['過'])
assert.ok(f.pass[1])
assert.equal(f.actor,0)
f.act(['碰',31,31])
assert.equal(f.phase,'play')
assert.equal(f.r[3].length,0)
f.wall[16]=32;f.turn=1;f.draw()
assert.equal(f.pass[1],false)
const flat=[0,1,2,3,4,5,10,11,12,18,19,20,24,24,14,15,16]
const flatScore=score(flat,[],[],16,1,0,false,null)
assert.ok(flatScore.some(([k,n])=>k==='平胡'&&n===2))
assert.ok(!score(flat,[],[35],16,1,0,false,null).some(([k])=>k==='平胡'))
assert.ok(!score(flat,[],[],16,1,0,true,null).some(([k])=>k==='平胡'))
console.log('聽牌、餘張、暗槓隱藏、吃碰胡順位、過水及平胡通過')

// 前一張若留在手中只能等已見四張的牌，大師應換聽。手牌與牌河都不得被試算修改。
const closed=[...hand,28],river=[31,31,31]
assert.equal(masterMove(closed,0,river,[],[],false,.5).discard,31)
assert.deepEqual(closed,[...hand,28])
assert.deepEqual(river,[31,31,31])
const ready=hand.slice(0,12).concat(24,25,30,31)
assert.deepEqual(masterMove(ready,0,[26],[],choices(ready,26,true,false),true,.5).option,['吃',24,25])
assert.deepEqual(masterMove(hand,0,[1],[],choices(hand,1,true,false),true,.5).option,['過'])
// 對手牌河顯示曾打過其中一種牌。向聽與進張相同時，選公開風險較低的牌。
const draw=hand.slice(0,12).concat(24,25,26,30,31)
// 兩向聽且進張相同，東風東局保留可加兩臺的東，改成西風西局則留紅中。
const winds=hand.slice(0,12).concat(0,5,23,27,31)
assert.equal(masterMove(winds,0,[],[],[],false,.5,[],0,0).discard,31)
assert.equal(masterMove(winds,0,[],[],[],false,.5,[],2,2).discard,27)
for(const t of [30,31]){
 const other=t===30?31:30
 const opponents=[{open:4,river:[t]},{open:0,river:[other]}]
 assert.equal(masterMove(draw,0,[30,31],opponents,[],false,.5).discard,t)
}
console.log('大師換聽、吃牌、保聽與公開資訊判斷通過')

// 兩人一組，相同牌山交換難度和座位。輸出可重播的對局統計，耗時只供量測。
if(process.argv.includes('--compare')){
 const stats=[2,3].map(level=>({level,wins:0,lost:0,score:0,ms:[]}))
 const N=300
 for(let i=0;i<N;i++)for(let side=0;side<2;side++){
  seed=(i+12)*7919
  const b=new Table([.25,.4,.6,.8],2,i%4)
  const group=p=>stats[(p+side)%2]
  while(!b.result){
   const p=b.phase==='claim'?b.actor:b.turn,g=group(p)
   b.level=g.level
   if(b.phase==='draw'){b.ai();continue}
   const t=performance.now()
   b.ai()
   g.ms.push(performance.now()-t)
  }
  const {p,from,delta}=b.result
  if(p>=0){group(p).wins++;if(p!==from)group(from).lost++}
  delta.forEach((d,i)=>group(i).score+=d)
 }
 for(let {level,wins,lost,score,ms} of stats){
  ms.sort((a,b)=>a-b)
  console.log(level===3?'大師':'高手',2*N,'局，胡牌',wins,'放槍',lost,'淨點數',score,
    '決策',ms.length,'次，P95',ms[Math.floor(ms.length*.95)].toFixed(3),'毫秒')
 }
}
