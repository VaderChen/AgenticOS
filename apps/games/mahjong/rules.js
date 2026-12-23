const range=n=>Array.from({length:n},(_,i)=>i), sort=a=>a.sort((x,y)=>x-y)
const counts=a=>{const c=Array(34).fill(0);for(const t of a)c[t]++;return c}
// 正式牌名用在紀錄、提示與算臺。牌面字樣與角色口語各自處理。
const tileNames=[...range(27).map(t=>'一二三四五六七八九'[t%9]+'萬筒索'[Math.floor(t/9)]),
 ...'東南西北','紅中','青發','白板',...'春夏秋冬梅蘭菊竹']
const face=t=>tileNames[t]
function remove(a,t){const i=a.indexOf(t);if(i<0)throw Error('缺牌');a.splice(i,1)}
function forms(h){
 const c=counts(h),out=[]
 function scan(pair,groups){
  const t=c.findIndex(x=>x>0)
  if(t<0){out.push({pair,groups});return}
  for(const g of [c[t]>=3&&[t,t,t],t<27&&t%9<7&&c[t+1]&&c[t+2]&&[t,t+1,t+2]]){
   if(!g)continue
   g.forEach(x=>c[x]--);scan(pair,[...groups,g]);g.forEach(x=>c[x]++)
  }
 }
 c.forEach((n,t)=>{if(n>=2){c[t]-=2;scan(t,[]);c[t]+=2}})
 if(h.length===17&&c.filter(x=>x===2).length===7&&c.includes(3))out.push({seven:true,groups:[]})
 return out
}
const waits=(h,m=[])=>{const c=counts(h.concat(m.flatMap(x=>x.g)));return range(34).filter(t=>c[t]<4&&forms([...h,t]).length)}
const total=a=>a.reduce((s,x)=>s+x[1],0)
function score(h,m,f,t,seat,round,self,event){
 const pre=h.slice();remove(pre,t)
 const listening=waits(pre,m),closed=m.every(x=>x.hidden),all=h.concat(m.flatMap(x=>x.g))
 const suits=new Set(all.filter(x=>x<27).map(x=>Math.floor(x/9))),honor=all.some(x=>x>=27)
 let best=null
 for(const {pair,groups,seven} of forms(h)){
  // 同一張胡牌可歸入不同面子，逐一選最高臺。
  for(const win of seven?[-1]:[...range(groups.length).filter(i=>groups[i].includes(t)),...(pair===t?[-1]:[])]){
   const a=[],add=(x,n=1)=>a.push([x,n])
   const sets=[...groups,...m.map(x=>x.g)].filter(g=>g[0]===g[1]).map(g=>g[0])
   const dark=groups.filter((g,i)=>g[0]===g[1]&&(self||i!==win)).length+m.filter(x=>x.hidden).length
   const winds=sets.filter(x=>x>=27&&x<31).length,dragons=sets.filter(x=>x>=31).length
   if(event)add(event,({天胡:24,地胡:16,人胡:8})[event]||1)
   if(closed&&self)add('門清一摸三',3)
   else if(closed)add('門清')
   else if(self)add('自摸')
   for(const start of [34,38]){
    if(f.filter(x=>x>=start&&x<start+4).length===4)add('花槓・'+(start===34?'四季':'四君子'),2)
    else if(f.includes(start+seat))add('正花・'+face(start+seat))
   }
   if(seven)add('嚦咕嚦咕',8)
   else{
    if(winds===4)add('大四喜',16)
    else if(winds===3&&pair>=27&&pair<=30)add('小四喜',8)
    else{if(sets.includes(27+seat))add('門風');if(sets.includes(27+round))add('圈風')}
    if(dragons===3)add('大三元',8)
    else if(dragons===2&&pair>=31)add('小三元',4)
    else sets.filter(x=>x>=31).forEach(x=>add('三元・'+face(x)))
    if(dark>=3)add('三四五'[dark-3]+'暗刻',[2,5,8][dark-3])
    if(sets.length===5&&dark!==5)add('碰碰胡',4)
    const open=m.length===5&&m.every(x=>!x.hidden)
    if(open)add(self?'半求人':'全求人',self?1:2)
    else if(listening.length===1)add('獨聽')
    if(!sets.length&&!honor&&!self&&!f.length&&listening.length>=2&&win>=0){
     const g=groups[win];if((g[0]===t&&t%9<6)||(g[2]===t&&t%9>2))add('平胡',2)
    }
   }
   if(!suits.size)add('字一色',16)
   else if(suits.size===1)add(honor?'混一色':'清一色',honor?4:8)
   if(!best||total(a)>total(best))best=a
  }
 }
 return best
}
function choices(h,t,next,kong){
 const c=counts(h),a=[]
 if(forms([...h,t]).length)a.push(['胡'])
 if(kong)return a
 if(c[t]>=3)a.push(['槓',t,t,t])
 if(c[t]>=2)a.push(['碰',t,t])
 if(next&&t<27)for(let x=t-2;x<=t;x++){
  if(x<0||x%9>6)continue
  const g=[x,x+1,x+2].filter(v=>v!==t)
  if(g.every(v=>c[v]))a.push(['吃',...g])
 }
 return a
}
// 探索每個花色的完整面子、搭子和將眼組合，快取單一花色以免逐張重算。
const suitCache=new Map()
function shapes(tiles,start=0){
 // 每張牌的張數只需三個位元。前置的 1 讓七種字牌與九種數牌的鍵永不重疊。
 const end=Math.min(start+9,tiles.length)
 let key=1
 for(let j=start;j<end;j++)key=(key<<3)|tiles[j]
 const hit=suitCache.get(key)
 if(hit)return hit
 // 命中快取時不必切陣列。只有第一次遇到的花色需要獨立陣列做遞迴。
 const c=tiles.length>9?tiles.slice(start,end):tiles
 const honors=c.length===7
 const i=c.findIndex(n=>n)
 if(i<0){
  const empty=[[0,0,0]]
  suitCache.set(key,empty)
  return empty
 }
 const combinations=new Map()
 function add(ids,m,d,p){
  if(ids.some(x=>!c[x]))return
  ids.forEach(x=>c[x]--)
  for(const [meld,part,pair] of shapes(c)){
   if(pair+p>1)continue
   const k=(meld+m)*2+pair+p,prior=combinations.get(k)
   if(!prior||prior[1]<part+d)combinations.set(k,[meld+m,part+d,pair+p])
  }
  ids.forEach(x=>c[x]++)
 }
 add([i],0,0,0)
 if(c[i]>=3)add([i,i,i],1,0,0)
 if(c[i]>=2){add([i,i],0,0,1);add([i,i],0,1,0)}
 if(!honors){
  add([i,i+1,i+2],1,0,0)
  add([i,i+1],0,1,0)
  add([i,i+2],0,1,0)
 }
 // 同樣有無將眼時，面子更多且面子與搭子的總進度不減，任意接上其他花色都不會更差。
 // 進度等於 min(2*m+d,5+m)，只保留兩項都可能勝出的組合。
 const options=[...combinations.values()]
 const result=options.filter(([m,d,p])=>!options.some(([x,y,z])=>p===z&&x>m&&2*x+y>=2*m+d))
 if(suitCache.size>=4096)suitCache.clear()
 suitCache.set(key,result)
 return result
}
function distance(h,open){
 return countDistance(counts(h),open)
}
const handShapes=c=>[shapes(c),shapes(c,9),shapes(c,18),shapes(c,27)]
function countDistance(c,open,groups=handShapes(c)){
 let best=10
 function combine(i,m,d,p){
  if(m>5||p>1)return
  if(i===4){best=Math.min(best,10-2*m-Math.min(d,5-m)-p);return}
  const row=groups[i]
  for(let n=0;n<row.length;n++){
   const g=row[n]
   if(p+g[2]<=1)combine(i+1,m+g[0],d+g[1],p+g[2])
  }
 }
 combine(0,open,0,0)
 if(!open){
  // 嚦咕嚦咕需要八種不同牌，一刻加七對。
  // 四張相同牌只能用其中三張。湊不滿八種時還需要先摸到新的牌種。
  let kinds=0,pairs=0,triple=0
  for(const n of c)if(n){kinds++;if(n>=2)pairs++;if(n>=3)triple=1}
  best=Math.min(best,16-Math.min(8,kinds)-Math.min(8,pairs)-triple)
 }
 return best
}
function advice(h,m,seen){
 const c=counts(h),known=counts(h.concat(seen)),options=[]
 for(const t of new Set(h)){
  const rest=h.slice();remove(rest,t)
  const gap=distance(rest,m.length)
  const winning=gap===0?waits(rest,m):[]
  const outs=winning.reduce((n,x)=>n+Math.max(0,4-known[x]),0)
  const near=d=>t<27&&Math.floor(t/9)===Math.floor((t+d)/9)?c[t+d]:0
  const value=(c[t]-1)*4+(near(1)+near(-1))*2+near(-2)+near(2)
  options.push({t,gap,winning,outs,value})
 }
 return options
}
function discardIndex(h,level,style,visible,m=[]){
 if(!level&&Math.random()<.42)return Math.floor(Math.random()*h.length)
 const seen=counts(visible)
 let low=Infinity,index=0
 for(const {t,gap,outs,value} of advice(h,m,visible)){
  let v=value+Math.random()*(1.6-style)
  if(level===1)v+=gap*14
  if(level===2){
   v+=gap*1000-outs*18
   v-=Math.min(3,seen[t])*(1.2-style)
   if(!gap&&!outs)v+=45
  }
  if(v<low){low=v;index=h.indexOf(t)}
 }
 return index
}
// 大師只接收自己的手牌與公開資訊。每種棄牌和吃碰後的牌形，都試算下一摸能減少向聽數的餘張。
const peakLevel=4
function masterMove(h,open,visible,opponents,options,reply,style,comparisons,seat=-1,round=-1,strategy=null){
 const plans=strategy?[]:null
 const known=counts(h.concat(visible)),c=counts(h)
 // 打出的牌和用於副露的牌仍是已知牌。沒有相鄰兩格、同牌或同花色連結的孤張不會使牌形前進。
 const near=(t,d)=>t<27&&t%9+d>=0&&t%9+d<9
 const needsKind=!open&&c.filter(Boolean).length<=8
 const draws=range(34).filter(t=>known[t]<4&&(needsKind||c[t]||[-2,-1,1,2].some(d=>near(t,d)&&c[t+d])))
 const available=draws.reduce((n,t)=>n+4-known[t],0)
 const risk=range(34).map(t=>{
  // 以公開副露、牌河與剩餘搭子估計放槍風險。曾打過的牌仍可能放槍。
  const live=d=>near(t,d)?4-known[t+d]:0
  const links=Math.min(live(-2),live(-1))+Math.min(live(-1),live(1))+Math.min(live(1),live(2))
  if(strategy?.defend){
   // 每位對手分別估算。字牌沒有順子風險，數牌則要看相鄰牌是否已用盡。
   // 台灣麻將可胡打過的牌，因此即使是熟張也只降權。
   const liveSame=4-known[t]
   return opponents.reduce((sum,q)=>{
    const recency=q.river.lastIndexOf(t)
    const familiar=recency<0?1:recency===q.river.length-1?.12:.35
    const pressure=1+q.open+q.river.length/6
    return sum+pressure*familiar*(liveSame+links)/12
   },0)
  }
  const pressure=opponents.reduce((n,q)=>n+(1+q.open+q.river.length/8)*(q.river.includes(t)?.45:1),0)
  return (4-known[t]+links)*pressure*(1.2-style*.6)/12
 })
 let best=-Infinity,move
 function evaluate(melds,option,discard,cost){
  const groups=handShapes(c)
  const gap=countDistance(c,melds,groups),weight=gap?3:16
  const base=-1000*gap-cost-(discard==null?0:risk[discard])
  if(!comparisons&&!plans&&base+weight*available<best)return
  // 教學直接保留這次試算的牌種，選牌和展開詳解時不重跑搜尋。
  const improving=comparisons||plans&&!strategy.defend?[]:null
  let outs=0,types=0
  for(const t of draws){
   // 模擬下一摸只影響一個花色，另外三組沿用這次棄牌的結果。
   const suit=Math.floor(t/9),prior=groups[suit]
   c[t]++
   groups[suit]=shapes(c,suit*9)
   if(countDistance(c,melds,groups)<gap){outs+=4-known[t];types++;improving?.push(t)}
   groups[suit]=prior
   c[t]--
  }
  // 聽牌時只計仍可能摸到的胡牌。公開資訊已排除所有胡牌時，允許改聽。
  const value=base+(!gap&&!outs?-1100:outs*weight)
  // 牌效和風險相同時，留有機會成刻加臺的字牌。只評估打掉最後一張的情形。
  const honor=gap>=2&&!option&&discard>=27&&!c[discard]&&known[discard]<=2?
   (discard>=31?1:Number(discard===27+seat)+Number(discard===27+round)):0
  const moveInfo={option,discard,gap,outs,types,risk:risk[discard]||0,value,honor}
  if(improving)moveInfo.improving=improving
  if(comparisons&&!option)comparisons.push(moveInfo)
  if(plans)plans.push(strategy.defend?moveInfo:{move:moveInfo,rest:c.slice(),melds,cost})
  if(value>best||value===best&&honor<move.honor){best=value;move=moveInfo}
 }
 function discards(melds,option,cost){
  for(let t=0;t<34;t++)if(c[t]){
   c[t]--;evaluate(melds,option,t,cost);c[t]++
  }
 }
 if(reply)evaluate(open,['過'],null,0)
 else discards(open,null,0)
 for(const option of options){
  const [kind,...g]=option
  if(kind==='暗槓')g.push(g[0],g[0],g[0])
  g.forEach(t=>c[t]--)
  if(kind.endsWith('槓'))evaluate(open+Number(kind!=='加槓'),option,null,kind==='加槓'?risk[g[0]]:0)
  else discards(open+1,option,(open?0:6)+(1-style)*6)
  g.forEach(t=>c[t]++)
 }
 if(strategy?.defend)return defensiveDecision(plans,strategy.left,opponents)
 return plans?peakDecision(plans,strategy,known,risk,seat,round):move
}

// 陪局者只在低風險的選擇中比較牌效。尾盤或對手副露多時，寧可拆掉聽牌。
// 吃碰後還得再打一張，若沒有安全的出路就過，不能用「過」的零風險去比較每張牌。
function defensiveDecision(plans,left,opponents){
 const pass=plans.find(m=>m.option?.[0]==='過')
 const cuts=plans.filter(m=>m.discard!=null)
 const threat=Math.max(0,...opponents.map(q=>q.open+q.river.length/6))
 const tight=left<=22||threat>=3
 const limit=Math.min(...cuts.map(m=>m.risk))+(tight?.18:.8)
 let best=-Infinity,chosen=pass
 for(const m of cuts){
  if(m.risk>limit)continue
  if(pass&&(m.gap>=pass.gap||m.risk>(tight?1:2.5)))continue
  const v=-1000*m.gap+(m.outs||-100)-m.risk*12
  if(v>best){best=v;chosen=m}
 }
 return chosen
}

// 只按手牌和公開牌張計算。第一摸後可因牌而異地選擇第二次棄牌，
// 不可先看第二摸再決定棄牌，同一張牌也不可重複計入兩次摸牌。
function twoDraws(plan,known,risk){
 const {move,rest:c,melds}=plan
 const target=move.gap-1
 let paths=0
 for(const first of move.improving){
  c[first]++;known[first]++
  let best=0
  const groups=handShapes(c)
  // 將眼以外的孤張無法在下一摸改善牌形。嚦咕嚦咕拆單後仍可能需要新牌種。
  const needKind=!melds&&c.filter(Boolean).length<=9
  const draws=[]
  for(let t=0;t<34;t++)if(known[t]<4&&(needKind||c[t]||t<27&&(
    t%9>0&&c[t-1]||t%9>1&&c[t-2]||t%9<8&&c[t+1]||t%9<7&&c[t+2])))draws.push(t)
  for(let cut=0;cut<34;cut++)if(c[cut]&&cut!==first){
   const suit=Math.floor(cut/9),saved=groups[suit]
   c[cut]--;groups[suit]=shapes(c,suit*9)
   if(countDistance(c,melds,groups)===target){
    let n=0
    for(const draw of draws){
     const j=Math.floor(draw/9),prior=groups[j]
     c[draw]++;groups[j]=shapes(c,j*9)
     if(countDistance(c,melds,groups)<target)n+=4-known[draw]
     groups[j]=prior;c[draw]--
    }
    best=Math.max(best,n-risk[cut]*.1)
   }
   groups[suit]=saved;c[cut]++
  }
  known[first]--;c[first]--
  paths+=(4-known[first])*best
 }
 return paths
}
function winningValue(plan,peak,known,seat,round){
 const {move,rest}=plan
 const hand=rest.flatMap((n,t)=>Array(n).fill(t))
 let melds=peak.melds
 const [kind,...tiles]=move.option||[]
 if(kind==='加槓'){
  melds=melds.map(m=>m.g.length===3&&m.g.every(t=>t===tiles[0])?{...m,g:[...m.g,tiles[0]]}:m)
 }else if(kind&&kind!=='過'){
  const hidden=kind==='暗槓'
  const g=hidden?Array(4).fill(tiles[0]):sort([...tiles,peak.last])
  melds=[...melds,{hidden,g}]
 }
 let value=0
 for(const tile of move.improving){
  const result=score([...hand,tile],melds,peak.flowers,tile,seat,round,false,null)
  if(result)value+=(4-known[tile])*(3+total(result))
 }
 return value
}
function peakDecision(plans,peak,known,risk,seat,round){
 const late=Math.max(0,1-peak.left/44)
 const bestGap=Math.min(...plans.map(({move:m})=>m.gap||(!m.outs?1:0)))
 // 若連最佳牌形都難在剩餘輪次內靠摸牌完成，允許犧牲進度來避開高風險棄牌。
 const defend=bestGap>0&&peak.left<=4*bestGap
 let best=-Infinity,chosen
 for(const plan of plans){
  const {move:m,cost}=plan
  // 聽牌比較實際牌型臺數。餘張為零時可換聽，尾盤沒有兩摸就不再估算兩摸。
  const danger=(m.discard==null?0:m.risk)*(1+late*late*(m.gap?28:9))
  let value=-1000*m.gap-danger-cost
  if(!m.gap){
   value+=m.outs?m.outs*8+winningValue(plan,peak,known,seat,round)*2:-1100
  }else if(defend){
   value=-1000-(m.gap-1)*5-danger-cost+m.outs*.5
  }else{
   value+=m.outs*3
   if(m.gap===bestGap&&peak.left>4&&m.outs){
    m.paths=twoDraws(plan,known,risk)
    // 一向聽的第二摸已能胡牌。其餘路徑降低權重，避免高估遠期牌效。
    value+=Math.min(450,m.paths*(m.gap===1?2:.32))
   }
  }
  if(value>best||value===best&&m.honor<chosen.honor){best=value;chosen=m}
 }
 return chosen
}
class Table{
 constructor(styles,level,dealer=0,round=0,streak=0,wall=null){
  Object.assign(this,{styles,level,dealer,round,streak,turn:dealer,wall:range(144).map(i=>i<136?i%34:i-102),h:[[],[],[],[]],m:[[],[],[],[]],f:[[],[],[],[]],r:[[],[],[],[]],pass:[],moves:0,phase:'draw'})
  if(wall)this.wall=wall.slice()
  else for(let i=143;i;i--){const j=Math.floor(Math.random()*(i+1));[this.wall[i],this.wall[j]]=[this.wall[j],this.wall[i]]}
  // 只記錄牌山和已執行的決策。重播不重算電腦策略，也不依賴亂數序列。
  this.initial=this.wall.slice()
  this.movesLog=[]
  for(let i=0;i<64;i++)this.take((dealer+i)%4,false)
  this.h.forEach(sort)
 }
 take(p,tail){
  while(this.wall.length>16&&!this.result){
   const t=tail?this.wall.pop():this.wall.shift()
   if(t<34){this.h[p].push(t);return t}
   this.f[p].push(t);tail=true
   const q=this.f.findIndex(a=>a.length===7)
   if(this.f[p].length===8)this.end(p,p,[['八仙過海',8]])
   else if(q>=0&&this.f.flat().length===8)this.end(q,this.f.findIndex(a=>a.length===1),[['七搶一',8]])
  }
  if(!this.result)this.end(-1)
 }
 visible(p){
  // 暗槓的牌面只有槓牌者自己看得見。
  return this.r.flat().concat(this.m.flatMap((melds,q)=>melds.flatMap(x=>x.hidden&&p!==q?[]:x.g)))
 }
 seat(p){return (p-this.dealer+4)%4}
 end(p,from,a=[]){
  const delta=[0,0,0,0],bonus=1+2*this.streak
  if(p>=0)for(let i=0;i<4;i++)if(i!==p&&(from===p||i===from)){
   const cost=30+10*(total(a)+((i===this.dealer||p===this.dealer)?bonus:0))
   delta[p]+=cost;delta[i]-=cost
  }
  const tile=p<0||a.some(([k])=>k==='七搶一'||k==='八仙過海')?null:(p===from?this.drawn:this.last)
  this.result={p,from,a,delta,bonus,tile};this.phase='end'
 }
 win(p){
  const self=this.turn===p,t=self?this.drawn:this.last
  const event=this.rob?'搶槓':this.afterKong&&self?'槓上開花':!this.moves&&self?'天胡':this.moves===1&&!self&&!this.m.flat().length?'人胡':self&&this.moves<4&&!this.m.flat().length?'地胡':this.wall.length===16?(self?'海底撈月':'河底撈魚'):null
  this.end(p,this.turn,score(self?this.h[p]:[...this.h[p],t],this.m[p],this.f[p],t,this.seat(p),this.round,self,event))
 }
 draw(k=false){
  if(!k)this.movesLog.push(-2)
  const p=this.turn;this.pass[p]=false;this.afterKong=k;this.rob=false
  const n=this.f[p].length
  this.drawn=this.take(p,k)
  this.newFlowers=this.f[p].slice(n)
  if(this.result)return
  this.phase='play';this.options=[]
  if(forms(this.h[p]).length)this.options.push(['胡'])
  if(this.wall.length>16)counts(this.h[p]).forEach((n,t)=>{
   if(n===4)this.options.push(['暗槓',t])
   if(n&&this.m[p].some(x=>x.g.length===3&&x.g.every(v=>v===t)))this.options.push(['加槓',t])
  })
 }
 discard(i){
  const p=this.turn
  if(this.phase!=='play'||!Number.isInteger(i)||i<0||i>=this.h[p].length)throw Error('無效的出牌位置')
  this.movesLog.push(this.h[p][i]);this.last=this.h[p].splice(i,1)[0];sort(this.h[p]);this.r[p].push(this.last)
  this.recent=p;this.moves++;this.rob=false;this.responses()
 }
 responses(){
  this.queue=[]
  for(let d=1;d<=3;d++){
   const p=(this.turn+d)%4
   const a=choices(this.h[p],this.last,d===1,this.rob).filter(([k])=>k==='胡'?!this.pass[p]:this.wall.length>16)
   for(const priority of [0,1,2]){
    const opts=a.filter(([k])=>(k==='胡'?0:k==='吃'?2:1)===priority)
    if(opts.length)this.queue.push({p,priority,opts})
   }
  }
  this.queue.sort((a,b)=>a.priority-b.priority);this.advance()
 }
 advance(){
  const q=this.queue.shift()
  if(q){
   this.phase='claim';this.actor=q.p;this.options=q.opts
   while(this.queue[0]?.p===q.p)this.options.push(...this.queue.shift().opts)
   return
  }
  if(this.rob){
   remove(this.h[this.turn],this.last);sort(this.h[this.turn])
   this.m[this.turn].find(x=>x.g.every(v=>v===this.last)).g.push(this.last);this.draw(true)
  }else{this.turn=(this.turn+1)%4;this.phase='draw'}
 }
 act(option){
  const [k,...g]=option
  const index=this.options?.findIndex(a=>a.length===option.length&&a.every((v,i)=>v===option[i]))
  if(k==='過')this.movesLog.push(-1)
  else this.movesLog.push(34+index)
  const p=this.phase==='claim'?this.actor:this.turn,h=this.h[p]
  if(k==='胡')return this.win(p)
  if(k==='過'){
   if(this.options.some(o=>o[0]==='胡'))this.pass[p]=true
   this.queue=this.queue.filter(q=>q.p!==p)
   return this.advance()
  }
  if(this.phase==='claim'&&this.options.some(o=>o[0]==='胡'))this.pass[p]=true
  if(k==='加槓'){this.last=g[0];this.rob=true;return this.responses()}
  const hidden=k==='暗槓'
  if(hidden)g.push(g[0],g[0],g[0])
  g.forEach(t=>remove(h,t));sort(h)
  if(!hidden)g.push(this.r[this.turn].pop())
  this.recent=null
  this.m[p].push({g:sort(g),hidden,from:this.turn,claimed:hidden?null:this.last});this.turn=p;this.options=[];this.drawn=null;this.phase='play'
  if(k.endsWith('槓'))this.draw(true)
 }
 expert(p,comparisons,defend=false){
  const win=this.options.find(o=>o[0]==='胡')
  if(win)return {option:win}
  const opponents=this.r.flatMap((river,q)=>q===p?[]:[{river,open:this.m[q].length}])
  return masterMove(this.h[p],this.m[p].length,this.visible(p),opponents,this.options,this.phase==='claim',this.styles[p],comparisons,this.seat(p),this.round,
   defend?{defend,left:this.wall.length-16}:
   this.level===peakLevel?{left:this.wall.length-16,melds:this.m[p],flowers:this.f[p],last:this.last}:null)
 }
 ai(defend=false){
  if(this.phase==='draw'){this.draw();return '摸牌'}
  const reply=this.phase==='claim',p=reply?this.actor:this.turn,s=this.styles[p],h=this.h[p]
  let o=this.options[0]
  if(defend||this.level>=3){
   const move=this.expert(p,undefined,defend)
   if(!move.option){this.discard(h.indexOf(move.discard));return face(this.last)}
   o=move.option
   this.act(o);return o[0]
  }
  if(reply&&o[0]!=='胡'){
   const gap=distance(h,this.m[p].length)
   // 先比較吃碰後的牌形。高手不為了吃牌拆掉已聽的牌。
   const ranked=this.options.map(option=>{
    const rest=h.slice()
    option.slice(1).forEach(t=>remove(rest,t))
    return {option,gap:distance(rest,this.m[p].length+1)}
   }).sort((x,y)=>x.gap-y.gap)
   if(this.level===2&&(gap===0||ranked[0].gap>gap))o=['過']
   else if(this.level===2&&ranked[0].gap<gap)o=ranked[0].option
   else if(Math.random()>s+.1*this.level)o=['過']
   else o=this.level?ranked[0].option:this.options[Math.floor(Math.random()*this.options.length)]
  }
  if(o){this.act(o);return o[0]}
  this.discard(discardIndex(h,this.level,s,this.visible(p),this.m[p]))
  return face(this.last)
 }
}

// 從完整牌山重播有效動作。存檔中的牌型、可用按鈕與輸贏皆由規則重新推導。
function replayTable(styles,level,dealer,round,streak,wall,moves){
 if(!Array.isArray(wall)||wall.length!==144||!Array.isArray(moves)||moves.length>512)throw Error('存局長度無效')
 const stock=range(42).map(t=>t<34?4:1)
 for(const t of wall)if(!Number.isInteger(t)||t<0||t>=stock.length||!stock[t]--)throw Error('存局牌山無效')
 const game=new Table(styles,level,dealer,round,streak,wall)
 for(const code of moves){
  if(!Number.isInteger(code)||game.result)throw Error('存局回合無效')
  if(code===-2&&game.phase==='draw')game.draw()
  else if(code===-1&&game.phase==='claim')game.act(['過'])
  else if(code>=0&&code<34&&game.phase==='play')game.discard(game.h[game.turn].indexOf(code))
  else if(code>=34&&(game.phase==='play'||game.phase==='claim')&&game.options[code-34])game.act(game.options[code-34])
  else throw Error('存局動作無效')
 }
 return game
}
