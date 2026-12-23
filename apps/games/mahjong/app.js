const cast=[
 ['紅玉姐',38,'快手派・碰了再說',.79,'給我一張漂亮的！','碰！我就等這張。','好手氣，請喝茶！'],
 ['林教授',68,'觀察派・謹慎留牌',.18,'先看看各位的牌路。','這一步，剛剛好。','機率還是有用的。'],
 ['阿凱',26,'搖滾派・愛開槓',.72,'節奏跟上喔！','這拍我接！','安可！再來一局！'],
 ['小晴',24,'運動派・積極搶牌',.62,'今天要打全壘打！','好球！我來接！','滿壘轟出去啦！'],
 ['阿滿嬤',82,'慢活派・偏愛門清',.12,'茶燒燒，慢慢摸。','這張阿嬤有用喔。','歹勢啦，阿嬤胡了！'],
 ['海龍叔',48,'海派・敢吃敢碰',.84,'這尾有夠大！','收網囉！','滿載而歸啦！'],
 ['星星',21,'直覺派・靈活變招',.49,'今天幸運色是綠色！','叮！組合成功！','哇，真的中了耶！'],
 ['俊傑',32,'精算派・重視防守',.24,'讓我算一下。','這筆划算。','剛好達成目標！']
]
const root=document.getElementById('mj'),winds='東南西北',levels=['入門','標準','高手','大師','巔峰']
let picks=[0,3,4],level=1,b,points,selected=-1,timer,talk,modal='',speed=700,help=false,notice=''
let chapter=null,cleared=0,standard=null
let storyFrame=null,introSeen=false,faceIndex=0,callIndex=0
const introPending=()=>chapter===0&&!cleared&&!introSeen
let windowAway=false
let turns=0,layoutKey='',pageAway=false,resizeFrame=null,moveFrame=null
let paused=false,pauses=0,lastPause=''
const viewport=window.visualViewport
// 有些檢視器會先給極小的非零尺寸。連一個觸控目標都放不下時保留原牌桌。
function sizeProblem(){
 if(!innerWidth||!innerHeight)return '視窗尺寸歸零'
 if(viewport&&(!viewport.width||!viewport.height))return '可視區域歸零'
 if(Math.min(innerWidth,innerHeight)<44)return '視窗過小'
 if(viewport&&Math.min(viewport.width,viewport.height)<44)return '可視區域過小'
 return ''
}
function pauseReason(){
 if(pageAway||document.hidden)return '頁面隱藏'
 if(windowAway)return '檢視器失焦'
 return sizeProblem()
}
const visibleTable=()=>!pauseReason()
const layoutId=()=>innerWidth+'x'+innerHeight+'@'+turns
function fit(){
 if(sizeProblem())return
 const w=turns%2?innerHeight:innerWidth,h=turns%2?innerWidth:innerHeight
 const key=layoutId()
 if(key===layoutKey)return
 layoutKey=key
 const scale=Math.min(w/1920,h/1080)
 root.style.setProperty('--angle',turns*90+'deg')
 root.style.transform='translate(-50%,-50%) rotate(var(--angle)) scale('+scale+')'
 // 固定按鈕與牌桌的比例，只放大透明的觸控範圍。
 root.style.setProperty('--tap',44/scale+'px')
 // showModal 的圖鑑位於頂層，需依旋轉後的可用寬高獨立排版。
 root.style.setProperty('--vw',w/100+'px')
 root.style.setProperty('--vh',h/100+'px')
 root.classList.toggle('compactAtlas',w<=h*1.25)
 root.classList.toggle('narrowAtlas',w<=430)
}
// 對局中只在連續兩幀讀到相同的新尺寸後縮放，略過轉向或切回前景的過渡尺寸。
function requestFit(){
 if(!visibleTable()){
  // 檢視器可能先在背景擷取預覽。只補上首次有效尺寸，既有牌桌仍保持原狀。
  if(!layoutKey&&!pageAway)fit()
  return suspendGame()
 }
 if(resizeFrame!==null)return
 let pending=''
 function settle(){
  resizeFrame=null
  if(!visibleTable())return suspendGame()
  const key=layoutId()
  if(b&&layoutKey&&key!==layoutKey&&key!==pending){
   pending=key
   resizeFrame=requestAnimationFrame(settle)
   return
  }
  paused=false
  fit()
  queueMove()
 }
 resizeFrame=requestAnimationFrame(settle)
}
window.addEventListener('resize',requestFit)
viewport?.addEventListener('resize',requestFit)
const btn=(id,title,c='',disabled=false)=>'<button data-do="'+id+'" class="'+c+'" '+(disabled?'disabled':'')+'>'+title+'</button>'
const art=(i,c='')=>'<div class="art '+c+'" style="--x:'+i%4*100/3+'%;--y:'+(i>=4?100:0)+'%"></div>'
const at=(x,y,s,c='')=>'<div class="at '+c+'" style="left:'+x+'px;top:'+y+'px">'+s+'</div>'
function cinema(i){
 const [title,text]=interludes[i]
 const last=i===chapters.length
 const label=i===0?'序章':last?'終章':'第 '+i+' 關通關'
 const passage=i?chapters[i-1].after+(text?'\n\n'+text:''):text
 const buttons=b?btn('settle','查看結算　›','gold'):
  introPending()?btn('returnStory','回首頁')+btn('beginDuel','前往榕樹下　›','gold'):
  (i?btn('previousScene','上一幕'):'')+(i<cleared?btn('nextScene','下一幕'):'')+
  btn('returnStory','回關卡','gold')
 return '<section class="cinema" role="dialog" aria-modal="true" aria-labelledby="storyTitle">'+
  '<div class="scene" style="--sx:'+i%3*50+'%;--sy:'+Math.floor(i/3)*50+'%" aria-hidden="true"></div>'+
  '<div><small>八盞燈　／　'+label+'</small><h2 id="storyTitle">'+title+'</h2><p>'+passage.replaceAll('\n\n','</p><p>')+'</p>'+
  '<footer>'+buttons+'</footer></div></section>'
}
function storyPage(){
 const {rival,title,scene,line,hall,difficulty}=challenge(chapter)
 const stages=halls.map((place,j)=>{
  const pair=[2*j,2*j+1].map(i=>{
   const who=chapters[i].rival
   const status=i<cleared?'已通關':i===cleared?'挑戰中':'未解鎖'
   return '<button data-do="stage'+i+'" aria-pressed="'+(i===chapter)+'" aria-label="第 '+(i+1)+' 關 '+cast[who][0]+'，'+status+'"'+
    (i>cleared?' disabled':'')+'>'+art(who,'portrait')+'<span>'+(i<cleared?'✓ ':i+1+' ')+cast[who][0]+'</span></button>'
  }).join('')
  return '<div><strong>'+place.name+'</strong><div class="row">'+pair+'</div></div>'
 }).join('')
 return '<section class="story"><header><strong>八盞燈</strong><span>長明牌館重開記</span><small>'+cleared+' / '+chapters.length+' 盞點亮</small>'+btn('faces','牌友表情')+(introPending()?'':btn('recap','故事回顧'))+'</header>'+
  '<div class="chapter" aria-live="polite">'+art(rival,'hero')+'<div><span>第 '+(chapter+1)+' 關　·　'+hall.name+'　·　'+levels[difficulty]+'</span>'+
  '<h2>'+title+'</h2><p>'+scene+'</p><blockquote><strong>'+cast[rival][0]+'</strong>「'+line+'」</blockquote>'+
  '<small class="guests">'+silhouette+guestName(1)+'　'+silhouette+guestName(3)+'</small></div></div>'+
  '<nav aria-label="麻將館與對手">'+stages+'</nav></section>'
}
function lobby(){
 const cards=cast.map(([n,a,d],i)=>{
  const chosen=picks.includes(i)
  return '<button class="card '+(chosen?'selected':'')+'" data-do="pick'+i+'" aria-pressed="'+chosen+'">'+
   art(i)+'<footer><small>'+a+' 歲</small><strong>'+n+'</strong><label>'+d+'</label></footer>'+
   (chosen?'<span class="tick">✓</span>':'')+'</button>'
 }).join('')
 const hints=['偶爾隨興出牌，適合熟悉牌型','看搭子和對子決定要留什麼牌','計算聽牌餘張，留意牌河風險','推算下一摸的進張，衡量攻守與吃碰','推算兩巡與臺數，無教學和代打']
 const story=chapter!==null
 const startLabel=!story?'開局':introPending()?'開始':chapter<cleared?'再次挑戰':'開始挑戰'
 const modes='<div class="row modes" role="group" aria-label="遊戲模式">'+['標準模式','故事模式'].map((label,i)=>
  '<button data-do="mode'+i+'" aria-pressed="'+(story===!!i)+'">'+label+'</button>').join('')+'</div>'
 const settings=story?'<div class="choose duel"><strong>對決　'+cast[chapters[chapter].rival][0]+'　·　各 '+challenge(chapter).hall.points+' 點</strong>'+
  '<small>對手歸零就過關，你歸零可重試。<br>阿貓、阿狗以防守為主。</small></div>':
  '<div class="choose"><strong>難易度</strong><div class="row">'+levels.map((l,i)=>btn('level'+i,l,i===level?'chosen':'')).join('')+
  '</div><small>'+hints[level]+'<br>底 30 點　每臺 10 點</small></div>'
 return '<div class="lobby"><button class="rotate" data-do="rotate" title="順時針旋轉 90°" aria-label="順時針旋轉 90°">'+
  '<svg aria-hidden="true" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M20 9a8.5 8.5 0 1 0 .2 5M20 3v6h-6"/></svg>90°</button><section class="setup"><div class="eyebrow">◆ 台灣十六張 ◆</div><h1>全民<br>打麻將</h1>'+
  modes+settings+btn('start',startLabel+'　›','gold start',!story&&picks.length!==3)+
  '<div class="row guides">'+btn('rules','玩法與算臺')+btn('atlas','全牌圖鑑')+'</div></section>'+
  (story?storyPage():'<section><div class="rosterHead"><div><strong>選擇牌友　'+picks.length+' / 3</strong><small role="status">'+
  (notice||'點選角色加入，再點一次取消')+'</small></div><div class="row">'+btn('faces','牌友表情')+btn('random','隨機選角')+'</div></div><div class="roster">'+cards+'</div></section>')+'</div>'
}
const prints=range(42).map(t=>{
 if(t<9)return '<b>'+face(t)[0]+'</b><b class="red">萬</b>'
 if(t===18||t>=34){
  const cell=t===18?0:t-33
  const label=cell?'<span class="caption'+(t>=38?' plants':'')+'"><i>'+((t-34)%4+1)+'</i><b>'+face(t)+'</b></span>':''
  return label+'<span class="motif" style="background-position:'+cell%3*50+'% '+Math.floor(cell/3)*50+'%"></span>'
 }
 if(t<27||t===33)return '<span class="print p'+t+'"></span>'
 return '<em class="'+(t===31?'red':t===32?'green':'')+'">'+face(t).slice(-1)+'</em>'
})
function tile(t,c='',cmd=''){
 if(t<0)c+=' back'
 const v=t<0?'':prints[t]
 return '<span class="tile '+c+'" '+(cmd?'data-do="'+cmd+'" ':'')+(t<0?'':'data-t="'+t+'" ')+'title="'+(t<0?'':face(t))+'">'+v+'</span>'
}
// 圖鑑與牌桌共用同一套牌。依實牌盒的順序排成五列，放大時只換預覽區的牌面。
function openAtlas(){
 const dialog=document.createElement('dialog')
 dialog.className='atlas'
 dialog.setAttribute('aria-labelledby','atlasTitle')
 const rows=[[9,9],[18,9],[0,9],[27,7],[34,8]]
 const first=18
 dialog.innerHTML='<header><h1 id="atlasTitle">全牌圖鑑</h1><span>42 種　共 144 張</span>'+
  '<form method="dialog"><button autofocus>關閉</button></form></header>'+
  '<div class="atlasBody"><div class="atlasSheet" role="radiogroup" aria-label="選一張牌放大">'+
  rows.map(([from,n])=>'<div>'+range(n).map(i=>{
   const t=from+i
   return '<label><input type="radio" name="face" value="'+t+'" aria-label="'+face(t)+'" '+(t===first?'checked':'')+'>'+tile(t)+'</label>'
  }).join('')+'</div>').join('')+'</div><div class="atlasDetail"></div></div>'
 function preview(t){
  const kind=t<27?face(t)[1]+'子':t<31?'風牌':t<34?'三元牌':t<38?'四季':'四君子'
  const detail=t<34?'每種 4 張':'各 1 張　'+winds[(t-34)%4]+'家正花'
  dialog.querySelector('.atlasDetail').innerHTML='<div aria-hidden="true">'+tile(t)+'</div><div><strong>'+face(t)+'</strong>'+
   '<div>'+kind+'</div><div>'+detail+'</div></div>'
 }
 preview(first)
 dialog.addEventListener('change',e=>preview(Number(e.target.value)))
 showGuide(dialog)
}
function showGuide(dialog){
 dialog.addEventListener('close',()=>{
  // close 是非同步事件。若牌桌已經重繪，沿用新牌桌的計時器。
  if(!dialog.isConnected)return
  dialog.remove()
  if(b&&!b.result&&!modal&&!help&&!root.querySelector('.atlas'))queueMove()
 },{once:true})
 stopMove()
 root.append(dialog)
 dialog.showModal()
}
// 吃進的牌置中，左右保留手牌順序。計分和聽牌仍使用牌局內的原始順子。
const chiTiles=([left,right],claimed)=>tile(left)+tile(claimed,'taken')+tile(right)
const line=(a,size,claimed=null)=>{
 const tiles=claimed===null?a.map(t=>tile(t)).join(''):chiTiles(a.filter(t=>t!==claimed),claimed)
 return '<span style="font-size:'+size+'px;white-space:nowrap">'+tiles+'</span>'
}
const isGuest=p=>picks[p-1]===guestId
const name=p=>!p?'你':isGuest(p)?guestName(p):cast[picks[p-1]][0]
const seatStyles=seats=>[.5,...seats.map(i=>i===guestId ? .5 : cast[i][3])]
const me=()=>b.phase==='claim'?b.actor:b.turn
const playing=()=>b.phase==='play'&&b.turn===0
const replying=()=>b.phase==='claim'&&b.actor===0
const signed=n=>(n>0?'+':'')+n
const roundName=()=>winds[b.round]+'風'+('一二三四'[b.dealer])+'局'
const seatName=p=>winds[b.seat(p)]+(b.dealer===p?' 莊':'')
let order=0,ranking=false,nextPaused=false
// 代打與教學共用同一次決策。重開檔案只恢復教學，避免尚未看清牌桌就出牌。
let teaching=false,autoPlay=false,coach=null,pastRounds=0
let tips=true,sound=true,audio,history=[],suggestions=[],waitInfo=[],remaining=[],log=[]
let waitKey=''
// 存局仍使用原本的速度代號。讀取代打建議的時間與對手摸打、結算倒數分開。
const autoDelays=new Map([[700,1200],[340,600],[1150,3000]])
const speedSteps=[...autoDelays.keys()]
// 保留舊存局的速度值。分開安排摸牌、電腦回應與出牌，人的吃碰選擇不設時限。
function moveDelay(phase){
 if(speed===1150)return phase==='draw'?speed*.46:speed
 const fast=speed===340
 if(phase==='draw')return fast?80:160
 if(phase==='claim')return fast?130:260
 return fast?230:460
}
let voices=0
// 檢視器重新載入檔案時，優先恢復這個分頁。外部程式重建分頁時再查本機備份。
const saveKey='agenticos.mahjong.table.v9'
const storyKey='agenticos.mahjong.lights.v1'
const stores=[]
for(const key of ['sessionStorage','localStorage']){
 try{if(window[key])stores.push(window[key])}catch{}
}
// 點燈進度與牌桌分開，重玩、回首頁與標準模式都不會清掉已通關的章節。
function readLights(){
 for(const store of stores)try{
  const n=Number(store.getItem(storyKey))
  if(Number.isInteger(n)&&n>cleared&&n<=chapters.length)cleared=n
 }catch{}
}
readLights()
function lightThrough(n){
 readLights()
 cleared=Math.max(cleared,n)
 for(const store of stores)try{store.setItem(storyKey,String(cleared))}catch{}
}
function outcome(){
 return chapter!==null&&b?.result?duelOutcome(points,b.result.delta):'playing'
}
let canSave=false,resumes=0,lastResume=0
function checkpoint(){
 if(!b)return
 if(outcome()==='won')lightThrough(chapter+1)
 const text=JSON.stringify({at:Date.now(),resumes,picks,level,chapter,standard,turns,points,order,speed,tips,teaching,sound,ranking,pastRounds,
  history:history.slice(-128),log:log.slice(-12),talk,dealer:b.dealer,round:b.round,streak:b.streak,
  wall:b.initial,moves:b.movesLog})
 canSave=false
 for(const store of stores){
  try{store.setItem(saveKey,text);canSave=true}catch{}
 }
}
function clearCheckpoint(){
 for(const store of stores)try{store.removeItem(saveKey)}catch{}
 canSave=false
}
function resumeGame(){
 const number=(n,max)=>Number.isInteger(n)&&n>=0&&n<=max
 const scores=a=>Array.isArray(a)&&a.length===4&&a.every(n=>Number.isSafeInteger(n)&&Math.abs(n)<=1e9)
 const plain=s=>typeof s==='string'&&s.length<=160&&!/[<>&]/.test(s)
 for(const store of stores){
  try{
   const text=store.getItem(saveKey)
   if(!text||text.length>65536)continue
   const x=JSON.parse(text)
   if(!Number.isSafeInteger(x.at)||Math.abs(Date.now()-x.at)>24*60*60*1000||
      !Array.isArray(x.picks)||x.picks.length!==3||
      !number(x.level,levels.length-1)||![x.turns,x.dealer,x.round].every(n=>number(n,3))||!number(x.order,2)||!number(x.streak,10000)||
      !speedSteps.includes(x.speed)||!number(x.pastRounds??0,1e8)||!scores(x.points)||!Array.isArray(x.history)||x.history.length>128||
      !x.history.every(h=>plain(h.title)&&scores(h.delta))||!Array.isArray(x.log)||!x.log.every(plain)||
      (x.talk!==null&&(!Array.isArray(x.talk)||!number(x.talk[0],3)||!plain(x.talk[1]))))continue
   const stage=x.chapter??null
   if(stage===null){
    if(new Set(x.picks).size!==3||!x.picks.every(n=>number(n,cast.length-1)))continue
   }else{
    if(!number(stage,chapters.length-1))continue
    if(!restoreSeats(x,stage)||x.ranking||x.points[0]<=0||x.points[2]<=0)continue
    const prev=x.standard
    if(!prev||!number(prev.level,levels.length-1)||!Array.isArray(prev.picks)||prev.picks.length>3||
       new Set(prev.picks).size!==prev.picks.length||!prev.picks.every(n=>number(n,7)))continue
   }
   const game=replayTable(seatStyles(x.picks),x.level,x.dealer,x.round,x.streak,x.wall,x.moves)
   chapter=stage;standard=stage===null?null:x.standard
   if(stage!==null)introSeen=true
   if(stage!==null&&game.result&&duelOutcome(x.points,game.result.delta)==='won')storyFrame=stage+1
   if(stage!==null&&stage>cleared)lightThrough(stage)
   b=game;picks=x.picks;level=x.level;turns=x.turns;points=x.points;order=x.order;speed=x.speed
   pastRounds=x.pastRounds??0;tips=x.tips===true;teaching=level!==peakLevel&&tips&&x.teaching===true;sound=x.sound===true;ranking=!!game.result&&x.ranking===true
   history=x.history;log=x.log;talk=x.talk;selected=-1
   // 舊版存的是文字，更新動作後的單字牌名，不改角色原本的句子。
   const fullName=s=>face(31+'中發白'.indexOf(s))
   log=log.map(s=>s.replace(/ (打出|碰|槓|加槓) ([中發白])$/,(_,verb,t)=>' '+verb+' '+fullName(t)))
   if(talk)talk[1]=talk[1].replaceAll('銃','槍').replace(/^[中發白](?=！)/,fullName)
   updateTips()
   // 只有從存局成功復原才記錄。切回前景、旋轉與重繪都不算重載。
   resumes=(number(x.resumes,1e8)?x.resumes:0)+1
   lastResume=Date.now()
   return
  }catch{try{store.removeItem(saveKey)}catch{}}
 }
}
function chime(kind){
 if(!sound||!audio||audio.state!=='running'||voices>=10)return
 // 部分檢視器會在背景、來電或切換輸出時中斷音訊。音效失敗不可打斷牌局。
 try{playNotes(kind)}catch{muteAudio()}
}
function muteAudio(){
 sound=false
 const old=audio
 audio=null;voices=0
 try{old?.close()?.catch(()=>{})}catch{}
}
function playNotes(kind){
 const notes={pick:[580],tile:[980,680],meld:[424,650],win:[523,659,784,1047],draw:[390,294],start:[392,523,659],flower:[784,988]}[kind]
 const short=kind==='pick'||kind==='tile'
 for(const [i,hz] of notes.entries()){
  const osc=audio.createOscillator(),gain=audio.createGain()
  const time=audio.currentTime+i*(short?.032:.105)
  osc.type=short?'triangle':'sine'
  osc.frequency.setValueAtTime(hz,time)
  osc.frequency.exponentialRampToValueAtTime(hz*(short?.46:1),time+.05)
  gain.gain.setValueAtTime(.06,time)
  gain.gain.exponentialRampToValueAtTime(.0001,time+(short?.067:.46))
  const context=audio
  osc.onended=()=>{
   if(audio===context)voices=Math.max(0,voices-1)
   try{osc.disconnect();gain.disconnect()}catch{}
  }
  osc.connect(gain);gain.connect(context.destination);osc.start(time);osc.stop(time+(short?.08:.48))
  voices++
 }
}
function prepareSound(){
 if(!sound)return
 try{
  if(!audio&&window.AudioContext)audio=new AudioContext()
  if(audio?.state==='suspended'||audio?.state==='interrupted')audio.resume().catch(()=>{})
 }catch{muteAudio()}
}
function arrange(){
 const h=b.h[0]
 const drawn=playing()&&b.drawn!=null?h.pop():null
 const position=t=>t>=27?t:(t+27-order*9)%27
 h.sort((a,b)=>position(a)-position(b))
 if(drawn!=null)h.push(drawn)
}
function updateTips(){
 arrange()
 if(!tips){
  coach=null;suggestions=[];waitInfo=[];waitKey=''
  return
 }
 const h=b.h[0],m=b.m[0],seen=b.visible(0)
 remaining=counts(h.concat(seen)).map(n=>Math.max(0,4-n))
 suggestions=playing()?advice(h,m,seen):[]
 // 別人摸打時，聽哪些牌不變，仍須逐手扣掉新亮出的牌。
 const key=!playing()&&h.length%3===1?h.join(',')+'|'+m.map(x=>x.g.join(',')).join('|'):''
 if(key!==waitKey){
  waitInfo=key?waits(h,m):[]
  waitKey=key
 }
 updateCoach()
}
function updateCoach(){
 coach=null
 if(b.level===peakLevel||!teaching||(!playing()&&!replying()))return
 // 只在局面或模式改變時試算。點選另一張手牌時直接比較既有結果。
 const choices=[]
 const move=b.expert(0,choices)
 const action=move.option?.[0]==='過'?'pass':move.option?'act'+b.options.indexOf(move.option):null
 const alternative=choices.filter(x=>x!==move).sort((a,b)=>b.value-a.value||a.honor-b.honor)[0]
 coach={move,choices,action,alternative}
}
function moveName({option,discard}){
 if(!option)return '打 '+face(discard)
 const [kind,...group]=option
 if(kind==='吃')return kind+sort([...group,b.last]).map(face).join('')
 if(kind==='過')return kind
 if(kind==='胡')return playing()?'自摸':'胡牌'
 return kind+face(group[0])
}
function selectedMove(){
 return coach.choices.find(x=>x.discard===b.h[0][selected]&&x!==coach.move)
}
function compareMove(move,other){
 const t=face(other.discard)
 if(!other.gap&&!other.outs)return '打'+t+'已無牌可胡'
 if(other.gap>move.gap)return '打'+t+'多 '+(other.gap-move.gap)+' 向聽'
 if(other.outs<move.outs)return '打'+t+'少 '+(move.outs-other.outs)+' 張'+(move.gap?'進張':'可胡')
 if(other.risk>move.risk)return '比打'+t+'估計較安全'
 if(other.honor>move.honor)return '留'+t+'成刻可加 '+other.honor+' 臺'
 return '打'+t+'也一樣好'
}
function reason(move,pick){
 const {option,discard:t,gap,outs,improving}=move
 if(option){
  if(t!=null)return '接著打'+face(t)
  if(option[0]==='過')return gap===0?'保留原本的聽牌':'保留手上的搭子'
  return '成槓後再補一張'
 }
 if(!gap&&!outs)return '聽牌已無餘張，等換牌'
 if(pick)return compareMove(move,pick)
 if(!gap)return '聽 '+improving.slice(0,3).map(face).join('、')+(improving.length>3?'等':'')
 if(coach.alternative?.value===move.value&&coach.alternative.honor>move.honor)return compareMove(move,coach.alternative)
 if(!suggestions.find(x=>x.t===t).value)return t>=27?'字牌單張，不能成順':'孤張，缺少相鄰的牌'
 return coach.alternative?compareMove(move,coach.alternative):'手上只剩這一種牌'
}
const progress=gap=>gap===0?'聽牌':gap+' 向聽'
function lesson(){
 const {move}=coach
 const head='<strong>建議'+moveName(move)+'</strong>'
 if(move.option?.[0]==='胡')return head+'<br>已經成胡，現在就收牌'
 const status=progress(move.gap)+'・'+move.types+' 種'+(move.gap?'進張':'胡牌')
 return '<button type="button" data-do="explain" aria-haspopup="dialog">'+head+'<br><span class="why">'+reason(move,selectedMove())+
  '</span><br>'+status+'<br>最多還有 '+move.outs+' 張　<b>詳解 ›</b></button>'
}
function openExplanation(){
 if(!coach?.move.improving||root.querySelector('dialog[open]'))return
 const {move,alternative}=coach,pick=selectedMove()
 const other=move.option?null:pick||alternative
 const dialog=document.createElement('dialog')
 dialog.className='atlas analysis'
 dialog.setAttribute('aria-labelledby','analysisTitle')
 const {discard:t,gap,outs,improving}=move
 let why
 if(!outs)why=gap?'能讓牌形直接前進的牌都已見過四張，先等機會調整搭子。':'目前沒有可胡的餘張，下一摸要考慮換聽。'
 else if(move.option){
  const kind=move.option[0]
  if(kind==='過')why=gap?'先過，保留手牌的組合。吃碰後還要打掉一張，這次不值得拆開手牌。':'已經聽牌，過牌可以保留下面的胡牌機會。'
  else if(t!=null)why=moveName(move)+'後打'+face(t)+'，'+(gap?'把手牌整理到 '+progress(gap)+'。':'就能聽牌。')
  else why='槓牌後從牌尾補一張。下列牌張是補牌時的目標。'
 }else if(!gap)why='打掉'+face(t)+'就能聽牌。'+(improving.length===1?'只等'+face(improving[0])+'，要留意已經出現幾張。':'能胡多種牌，保留較多等牌的機會。')
 else if(!suggestions.find(x=>x.t===t).value)why=face(t)+(t>=27?'是單張字牌，不能組順子。留下它要再摸到同一張才能湊對。':'是孤張。同花色前後兩格內都沒有手牌，先留能互相搭配的牌。')
 else why='先打'+face(t)+'，'+(gap===1?'再摸到下面任一種牌，就有機會打出一張後聽牌。':'摸到下面任一種牌，就能往聽牌推進一步。')
 if(other){
  const alt=face(other.discard)
  if(!other.gap&&!other.outs)why+='改打'+alt+'雖能聽牌，可胡的牌卻已用完。'
  else if(other.gap>gap)why+='改打'+alt+'會多 '+(other.gap-gap)+' 向聽。'
  else if(other.outs<outs)why+='改打'+alt+'會少 '+(outs-other.outs)+' 張'+(gap?'進張。':'可胡的牌。')
  else if(other.risk>move.risk)why+='從牌河和副露推估，打'+face(t)+'比打'+alt+'較不易放槍，仍有風險。'
  else if(other.honor>move.honor){
   const source=other.discard>=31?'三元牌':other.honor===2?'門風兼圈風':other.discard===27+b.seat(0)?'門風':'圈風'
   why+='兩種打法的進張和估計風險相同。留「'+alt+'」是因為它是'+source+'，湊成刻子可加 '+other.honor+' 臺。'
  }else why+='改打「'+alt+'」的向聽、餘張和估計風險也相同。'
 }
 const summary=x=>progress(x.gap)+'・'+x.types+' 種，最多 '+x.outs+' 張'
 const list=improving.map(i=>'<li><span aria-hidden="true">'+tile(i)+'</span>'+face(i)+' × '+remaining[i]+'</li>').join('')
 dialog.innerHTML='<header><h1 id="analysisTitle">大師詳解</h1>'+(autoPlay?'<span>代打已暫停</span>':'')+'<form method="dialog"><button autofocus>回牌桌</button></form></header>'+
  '<div class="analysisBody"><h2>建議'+moveName(move)+'</h2><p>'+why+'</p>'+
  '<div class="compare"><strong>'+moveName(move)+'</strong>'+summary(move)+'</div>'+
  (other?'<div class="compare"><strong>'+(pick?'你選的':'另一手')+'・打'+face(other.discard)+'</strong>'+summary(other)+'</div>':'')+
  (list?'<h3>'+(gap?'讓牌形前進的牌':'可以胡的牌')+'</h3><ul role="list">'+list+'</ul>':'')+
  '<footer>餘張已扣掉自己的手牌和明牌，也可能在對手手中或海底。</footer></div>'
 showGuide(dialog)
}

function person(p){
 const i=picks[p-1],x=[0,1550,810,70][p],y=p===2?16:374
 const message='<div class="bubble '+(p===2?'topTalk':'')+'" hidden></div>'
 const portrait=isGuest(p)?silhouette:moodArt(i,reactions.open[i])
 return at(x,y,'<div class="row">'+portrait+'<div class="seatInfo"></div></div>'+
 message+'<div class="extra"></div>','person '+(p===2?'north':''))
}
function reaction(p){
 const i=picks[p-1]
 if(b.result){
  const {p:winner,from,delta}=b.result
  if(winner<0)return reactions.even[i]
  if(winner===p)return (from===p?reactions.self:reactions.win)[i]
  if(from===p)return reactions.dealIn[i]
  return (delta[p]<0?reactions.lost:reactions.rest)[i]
 }
 if(talk?.[0]===p&&Object.prototype.hasOwnProperty.call(reactions,talk[2]))return reactions[talk[2]][i]
 if(me()===p&&b.phase==='play')return reactions[b.wall.length<=28?'tight':'draw'][i]
 return (b.r[p].length%3===1?reactions.waiting:reactions.rest)[i]
}
function flowers(p,size){
 return '<span style="font-size:'+size+'px">'+b.f[p].map(t=>tile(t,(t-34)%4===b.seat(p)?'ownFlower':'')).join('')+'</span>'
}
function melds(p,size,reveal=false){
 return b.m[p].map(x=>{
  const a=x.hidden&&!reveal&&p!==0?[-1,-1,-1,-1]:x.g
  const hint=x.hidden?'暗槓':name(x.from)+'打出'+face(x.claimed)
  const chi=a.length===3&&a[0]!==a[1]
  return '<span class="meld" title="'+hint+'">'+line(a,size,chi?x.claimed:null)+'</span>'
 }).join('')
}
function controls(){
 if(autoPlay&&!b.result)return '<small>'+(coach?'代打將'+moveName(coach.move):name(me())+' 思考中')+'</small>'+btn('takeOver','接手','gold')
 const choose=playing()||replying()
 let options=''
 if(choose)options=b.options.map(([k,...g],i)=>{
  const title=k==='胡'&&playing()?'自摸':k
  const group=k==='吃'?'<span class="combo">'+chiTiles(g,b.last)+'</span>':k.endsWith('槓')?' '+face(g[0]):''
  return btn('act'+i,title+group,(k==='胡'?'hu':'gold')+(coach?.action==='act'+i?' recommended':''))
 }).join('')
 if(replying())return '<small>'+name(b.turn)+(b.rob?' 加槓 ':' 打出 ')+face(b.last)+'</small>'+options+btn('pass','過',coach?.action==='pass'?'recommended':'')
 if(!playing())return '<small>'+name(me())+' 思考中</small>'
 if(selected>=0)return options+btn('discard','打出 '+face(b.h[0][selected]),'gold')+btn('deselect','取消')
 return options+(options?'':'<small>選一張手牌，再點一次打出</small>')
}
function hints(){
 if(coach)return lesson()
 if(!tips)return ''
 const suggestion=suggestions.find(o=>o.t===b.h[0][selected])
 const wins=suggestion?suggestion.winning:waitInfo
 if(wins.length){
  const count=wins.reduce((sum,x)=>sum+remaining[x],0)
  return '<strong>'+(suggestion?'打出後聽':'聽牌')+'　最多 '+count+' 張</strong><div class="outs">'+
   wins.map(t=>'<span>'+face(t)+' × '+remaining[t]+'</span>').join('')+'</div>'
 }
 if(suggestion)return suggestion.gap>0?'打出後　'+suggestion.gap+' 向聽':'可胡的牌已用盡'
 if(playing()){
  const ready=suggestions.filter(x=>x.outs>0)
  if(b.options.some(o=>o[0]==='胡'))return '可以自摸'
  if(ready.length)return '打出標「聽」的牌可聽牌'
  return '選牌可查看向聽數'
 }
 return ''
}
// 各區位置固定，只有內容改變才重建節點，避免每次摸牌都重建人物及整片牌河。
const rendered=new WeakMap()
let selection=null
function fill(part,html){
 if(rendered.get(part)!==html){
  part.innerHTML=html
  rendered.set(part,html)
 }
 return part.firstElementChild
}
function setLabel(el,text){
 if(el.textContent!==text)el.textContent=text
}
// 在原列增減牌。相同牌面可以出現多次，按現有順序各使用一次。
// 先移除已打出的牌，其餘牌只在理牌或換位時搬動。
function syncTiles(row,values,play,classes){
 const pool=new Map()
 for(const el of row.children){
  if(!el.hasAttribute('data-t'))continue
  const key=Number(el.dataset.t)
  if(!pool.has(key))pool.set(key,[])
  pool.get(key).push(el)
 }
 const kept=values.map(t=>pool.get(t)?.shift())
 for(const rest of pool.values())for(const el of rest)el.remove()
 let next=row.firstElementChild
 if(next?.classList.contains('myMelds'))next=next.nextElementSibling
 values.forEach((t,i)=>{
  let el=kept[i]
  if(!el){
   el=document.createElement('span')
   el.dataset.t=t
   el.title=face(t)
   el.innerHTML=prints[t]
  }
  const name='tile '+classes(t,i)
  if(el.className!==name)el.className=name
  if(play){
   if(el.dataset.do!=='hand'+i)el.dataset.do='hand'+i
  }else if(el.hasAttribute('data-do'))el.removeAttribute('data-do')
  if(el!==next)row.insertBefore(el,next)
  next=el.nextElementSibling
 })
}
function paintTable(locked){
 let board=root.querySelector('.board')
 if(!board){
  board=document.createElement('div')
  board.className='board'
  root.replaceChildren(board)
 }
 board.toggleAttribute('inert',locked)
 const venue=chapter===null?'standard':'hall'+Math.floor(chapter/2)
 if(board.dataset.venue!==venue)board.dataset.venue=venue
 for(const el of board.querySelectorAll('.pick,.match'))el.classList.remove('pick','match')
 let index=0
 function put(html){
  const part=board.children[index++]||board.appendChild(document.createElement('div'))
  return fill(part,html)
 }
 const play=playing(),h=b.h[0]
 const menuLeft=88
 put(at(menuLeft,44,btn('leave',chapter===null?'‹ 選角':'‹ 關卡')+' '+btn('rules','算臺表')+' '+btn('records','牌局紀錄'))+
 at(1450,44,btn('audio',sound?'音效開':'音效關')+' '+btn('speed',['正常','快速','慢速'][speedSteps.indexOf(speed)]+'出牌')))
 for(const p of [1,2,3]){
  const box=put(person(p))
  if(!isGuest(p))setReaction(box.querySelector('.portrait'),picks[p-1],reaction(p))
  const role=chapter!==null&&p===2?'對手・':''
  box.classList.toggle('rival',chapter!==null&&p===2)
  fill(box.querySelector('.seatInfo'),'<small>'+role+seatName(p)+'</small><br><strong>'+name(p)+'</strong><br>'+points[p])
  box.classList.toggle('turn',me()===p)
  const bubble=box.querySelector('.bubble')
  const message=talk&&talk[0]===p?talk[1]:''
  setLabel(bubble,message)
  if(bubble.hidden===Boolean(message))bubble.hidden=!message
  fill(box.querySelector('.extra'),flowers(p,30))
  const rack=put(at([0,1510,960,410][p],p===2?222:497,'<div style="position:absolute;transform:translate(-50%,-50%) rotate('+[0,-90,0,90][p]+'deg);white-space:nowrap">'+
   melds(p,33)+'<span style="font-size:33px;white-space:nowrap"></span></div>'))
  const backs=rack.firstElementChild.lastElementChild
  const count=b.h[p].length
  while(backs.childElementCount>count)backs.lastElementChild.remove()
  if(backs.childElementCount<count)backs.insertAdjacentHTML('beforeend',tile(-1).repeat(count-backs.childElementCount))
 }
 for(let p=0;p<4;p++){
  const a=b.r[p]
  const box=put(at([960,1230,960,690][p],[616,514,416,514][p],'<div class="river" style="transform:rotate('+[0,-90,180,90][p]+'deg) translate(-50%,0)"></div>'))
  const river=box.firstElementChild
  const size=Math.min(38,Math.floor(162/Math.max(1,Math.ceil(a.length/8))/1.48))+'px'
  if(river.style.fontSize!==size)river.style.fontSize=size
  const signature=(p===b.recent?'*':'')+a.join(',')
  if(rendered.get(river)!==signature){
   syncTiles(river,a,false,(_,i)=>p===b.recent&&i===a.length-1?'recent':'')
   rendered.set(river,signature)
  }
 }
 const active=b.phase==='claim'?name(b.turn)+(b.rob?' 加槓 ':' 打 ')+face(b.last):name(me())+(b.phase==='draw'?' 摸牌':' 出牌')
 // 這幾區每一手都會變動。保留外框、底色和位置，只換數字、文字及可用的操作。
 const center=put(at(807,430,'<span></span><br><strong></strong><br><span></span>','center'))
 setLabel(center.firstElementChild,roundName()+'　'+(b.streak?'連 '+b.streak:'莊 '+name(b.dealer)))
 setLabel(center.querySelector('strong'),'餘 '+(b.wall.length-16)+' 張')
 setLabel(center.lastElementChild,active)
 put(at(70,654,'<strong>'+seatName(0)+'　你　'+points[0]+' 點</strong><div class="extra">'+(b.f[0].length?flowers(0,35):'<small>尚無花牌</small>')+'</div>','player'))
 const panel=put(at(1550,608,'','hints'))
 panel.classList.toggle('lesson',!!coach)
 fill(panel,hints())
 fill(put(at(470,782,'','row actions')),controls())
 const mode=autoPlay?'代打':teaching?'教學':tips?'提示開':'提示關'
 const nextMode=autoPlay?'提示關':teaching?'代打':!tips?'提示開':b.level===peakLevel?'提示關':'教學'
 const tools=put(at(70,782,'<button type="button" data-do="tip"></button>'+btn('sort','理牌・'+'萬筒索'[order]),'row handTools'))
 const tip=tools.firstElementChild
 setLabel(tip,mode)
 const appearance=autoPlay?'autoPlay':teaching?'gold':tips?'tipOn':''
 if(tip.className!==appearance){
  tip.className=appearance
 }
 const description=mode+'，點按切換為'+nextMode
 if(tip.getAttribute('aria-label')!==description)tip.setAttribute('aria-label',description)
 const hand=put('<div class="hand at" style="font-size:92px"><div class="myMelds"></div></div>')
 fill(hand.firstElementChild,melds(0,62))
 const signature=play?null:h.join(',')
 if(play||rendered.get(hand)!==signature){
  const ready=new Set(suggestions.filter(o=>o.outs).map(o=>o.t))
  syncTiles(hand,h,play&&!autoPlay,(t,i)=>[play&&b.drawn!=null&&i===h.length-1?'drawn':'',
   coach&&!coach.action&&i===h.lastIndexOf(coach.move.discard)?'coached':tips&&play&&ready.has(t)?'ready':''].join(' '))
  rendered.set(hand,signature)
 }
 // 與「選角／關卡」首字對齊，略過按鈕邊框、內距和前方的「‹ 」。
 const keys=put(at(0,1027,'<small></small>','keys')+at(menuLeft+48,112,'','actionNote'))
 setLabel(keys.firstElementChild,levels[level]+'　・　'+(autoPlay?'代打中　按「接手」回到教學':replying()?'空白鍵過牌':'方向鍵選牌　Enter 出牌　Esc 取消'))
 setLabel(keys.nextElementSibling,log[log.length-1]||'')
 put(resumes?at(1450,120,'已重載續玩 '+resumes+' 次・'+new Date(lastResume).toTimeString().slice(0,8),'resumeNote'):'')
 put(chapter===null?'':at(110,1020,'第 '+(chapter+1)+' 關　'+challenge(chapter).hall.name+'　｜　你 '+points[0]+'　對　'+name(2)+' '+points[2],'duelScore'))
 selection=null
 if(playing())markHand(selected,true)
}
// 選牌時保留牌河、手牌和人物節點，避免反覆解析整張牌桌與重啟繪圖。
function markHand(index,on){
 if(index<0)return
 if(!selection){
  const same=range(34).map(()=>[])
  for(const el of root.querySelectorAll('.hand > .tile,.river > .tile:not(.recent)'))
   same[el.dataset.t].push(el)
  const panel=root.querySelector('.hints')
  selection={same,tiles:root.querySelectorAll('.hand > .tile'),actions:root.querySelector('.actions'),hints:panel,why:panel.querySelector('.why')}
 }
 selection.tiles[index].classList.toggle('pick',on)
 for(const el of selection.same[b.h[0][index]])el.classList.toggle('match',on)
}
function selectHand(index){
 if(selected===index)return
 const switching=selected>=0&&index>=0
 markHand(selected,false)
 selected=index
 markHand(index,true)
 const {actions,hints:panel,why}=selection
 if(switching){
  setLabel(actions.querySelector('[data-do=discard]'),'打出 '+face(b.h[0][index]))
  rendered.delete(actions)
 }else fill(actions,controls())
 // 換牌只改教學的比較結果，保留詳解按鈕和其餘三行。
 if(why){
  setLabel(why,reason(coach.move,selectedMove()))
  rendered.delete(panel)
 }else if(!coach)fill(panel,hints())
}
function result(){
 const {p,from,a,delta,bonus,tile:win}=b.result
 const title=p<0?'流局':name(p)+(from===p?' 自摸':' 胡牌　・　'+name(from)+' 放槍')
 const extra=p===b.dealer||from===b.dealer
 const speaker=p>0?p:from>0?from:2
 const who=picks[speaker-1]
 const say=isGuest(speaker)?'':p>0?cast[who][6]:p<0?lines.even[who]:lines.lost[who]
 const next=outcome()!=='playing'?'本關結算':p===b.dealer||p<0?'莊家續莊':'下一莊 '+name((b.dealer+1)%4)
 const portrait=isGuest(speaker)?silhouette:moodArt(who,reaction(speaker))
 const quote=say?'　'+name(speaker)+'「'+say+'」':''
 const winner='<div class="row verdict">'+portrait+'<div><h2>'+title+'</h2><small>'+roundName()+'　・　'+next+quote+'</small></div></div>'
 const details=p<0?'<p>牌牆保留最後 16 張，本局沒有輸贏。</p>':'<div class="points">'+(a.map(([k,n])=>'<span>'+k+'　'+n+' 臺</span>').join('')||'無臺')+
 (extra?'<span>莊家與連拉　'+bonus+' 臺</span>':'')+'</div><strong>共 '+(total(a)+(extra?bonus:0))+' 臺'+(!extra&&from===p?'　莊家另付 '+bonus+' 臺':'')+'　・　底 30 點，每臺 10 點</strong>'
 const rows=range(4).map(q=>{
  const h=b.h[q].slice()
  if(q===from&&(p===from||b.rob)&&win!=null)remove(h,win)
  const last=q===p&&win!=null?'<span class="winning">'+line([win],40)+'</span>':''
  return '<div class="showHand '+(q===p?'won':'')+'"><div>'+name(q)+'<br><small>'+seatName(q)+'</small></div><div>'+melds(q,36,true)+line(sort(h),39)+last+
   '</div><div>'+flowers(q,24)+'</div><b class="'+(delta[q]<0?'loss':'gain')+'">'+signed(delta[q])+'</b><strong>'+(points[q]+delta[q])+'</strong></div>'
 }).join('')
 return winner+details+'<div class="showHand header"><span>牌友</span><span>副露與手牌</span><span>花牌</span><span>本局</span><span>總點數</span></div>'+rows
}
const nextSeconds=3
function nextButtons(label,rank=false){
 if(!autoPlay)return rank?btn('rank','本圈排名','gold'):btn('next',label,'gold')
 const count=nextPaused?'':'　倒數 <span class="countdown">'+nextSeconds+'</span> 秒'
 return (rank?btn('rank','本圈排名')+' ':'')+btn('pauseNext',nextPaused?'恢復倒數':'暫停續局')+' '+btn('next',label+count,'gold')
}
function standings(){
 const scores=points.map((value,p)=>({p,value:value+b.result.delta[p]})).sort((x,y)=>y.value-x.value)
 return '<h2>'+winds[b.round]+'風圈結束</h2><small>共 '+(pastRounds+history.length+1)+' 局　・　累計點數</small><div class="standings">'+
 scores.map(({p,value})=>'<div class="rank"><span>第 '+(scores.findIndex(x=>x.value===value)+1)+' 名</span>'+
 (p?art(picks[p-1],'portrait'):'<div class="row portrait">你</div>')+
 '<strong>'+name(p)+'</strong><span>'+signed(value-1000)+'</span><strong>'+value+' 點</strong></div>').join('')+
 '</div>'+btn('exit','回選角')+' '+nextButtons('進入'+winds[(b.round+1)%4]+'風圈')
}
function records(){
 const restored=resumes?'此桌重載續玩 '+resumes+' 次・最近 '+new Date(lastResume).toTimeString().slice(0,8):'此桌尚未重載'
 const pauseNote=pauses?'<br>本頁暫停 '+pauses+' 次・最近 '+lastPause:''
 const summary=history.map((item,j)=>'<div class="summary"><strong>第 '+(pastRounds+j+1)+' 局</strong><span>'+item.title+'</span>'+item.delta.map(x=>'<b>'+signed(x)+'</b>').join('')+'</div>').reverse().join('')
 return '<h2>牌局紀錄</h2><small>'+(canSave?'本機已自動存局・24 小時內重新開啟可續玩':'檢視器未提供儲存空間，關閉後無法續玩')+'　｜　'+restored+pauseNote+'</small><div class="summary"><span>局次</span><span>結果</span>'+range(4).map(q=>'<strong>'+name(q)+'</strong>').join('')+'</div>'+
  '<div class="recordList">'+(summary||'尚未結算')+'</div><h3>本局最近動作</h3><div class="moves">'+log.slice(-12).reverse().map(s=>'<span>'+s+'</span>').join('')+'</div>'+btn('close','回牌桌','gold')
}
function rules(){
 const duel=chapter===null?'':'<p>故事模式每館兩關。四人照常結算，你與對面指定對手先降到零點或以下的一方落敗。兩人同局歸零則重賽。阿貓、阿狗只在風險低且能改善牌形時吃碰，為防放槍也會退聽。陪局者負分不判勝負，打完一圈繼續計分。</p>'
 return '<h2>台灣十六張　・　本桌算臺</h2>'+duel+'<p>每家起手 16 張，五組順子或刻子加一對將。只能吃上家的牌，胡優先於碰槓，其次才是吃。同時可胡採近家優先，過胡要等下次摸牌。花牌自動補，保留海底 16 張。金框是正花。巔峰僅可開關提示，對手推算兩巡進張與聽牌臺數。其餘難度依序切換提示開 → 教學 → 代打 → 提示關。教學會標「打」並比較你點的牌。代打會先解說再照建議行動。點「詳解」暫停代打，關閉詳解才會繼續。按「接手」回到教學。代打結算三秒後自動續局，可按「暫停續局」看牌。進張是讓牌形更接近聽牌的牌。0 向聽就是聽牌。聽牌餘張已扣除手牌和明牌，實際可摸張數可能更少。</p><p>底 30 點，每臺 10 點。自摸三家付，放槍一家付。莊家輸贏加 1 臺，每連莊再加 2 臺。流局續莊。四家輪莊後顯示排名，可繼續下一風圈。理牌可切換萬、筒、索的排列順序。</p><p>1 臺　門清、自摸、圈風、門風、每組紅中、青發或白板、獨聽、半求人、搶槓、槓上開花、海底撈月、河底撈魚。東南西北依序對春夏秋冬和梅蘭菊竹，正花每張 1 臺。</p><p>2 臺　平胡、全求人、三暗刻、花槓（同組四花，取代正花）。<br>3 臺　門清一摸三。　4 臺　混一色、碰碰胡、小三元。　5 臺　四暗刻。</p><p>8 臺　清一色、五暗刻、大三元、小四喜、嚦咕嚦咕（七對一刻）、七搶一、八仙過海、人胡。<br>16 臺　字一色、大四喜、地胡。　24 臺　天胡。</p><p>人胡限莊家首張放槍，地胡限無鳴牌的閒家首摸。三元、四喜不重計相關字牌，五暗刻不另計碰碰胡。特殊花胡直接結算。</p>'+btn('close','知道了','gold')
}
function resultDialog(){
 const back=btn('exit',chapter===null?'回選角':'回關卡')
 const status=outcome()
 if(status==='playing'){
  const rank=chapter===null&&b.dealer===3&&b.result.p>=0&&b.result.p!==3
  return result()+'<br>'+back+' '+nextButtons('下一局',rank)
 }
 const win=status==='won',final=win&&chapter===chapters.length-1
 const heading=final?'八盞燈・長明再開':win?'第 '+(chapter+1)+' 關通關':status==='tie'?'雙方歸零，平手':'挑戰未過關'
 const text=win?name(2)+'的點數已歸零。你點亮了第 '+(chapter+1)+' 盞燈。':status==='tie'?'你和'+name(2)+'同局歸零，重新開桌決勝負。':name(2)+'：「'+lines.retry[picks[1]]+'」'
 const button=win?(final?btn('exit','回顧旅程','gold'):btn('advance','下一關　'+cast[chapters[chapter+1].rival][0]+' ›','gold')):btn('retry','重新挑戰','gold')
 return '<div class="storyEnd"><strong>'+heading+'</strong><span>'+text+'</span></div>'+result()+'<br>'+(final?'':back+' ')+button
}
function render(){
 stopMove()
 // 玩家摸牌沒有決策，不要畫出還不能點的手牌再等電腦的延遲計時器。
 if(b&&!b.result&&b.phase==='draw'&&b.turn===0&&!modal&&!help&&visibleTable()){
  b.draw()
  return finishStep(0,'摸牌')
 }
 if(b&&!modal&&!help)checkpoint()
 root.querySelector('.cinema')?.remove()
 if(storyFrame!==null){
  if(b)paintTable(true)
  else root.replaceChildren()
  root.insertAdjacentHTML('beforeend',cinema(storyFrame))
  root.querySelector('.cinema .gold').focus({preventScroll:true})
  return
 }
 const leave=chapter===null?'本桌點數將重置。':'本關點數將重置，已點亮的燈會保留。'
 const dialog=ranking?standings():help?rules():modal==='records'?records():modal==='faces'?expressions(faceIndex):modal?'<h2>結束這桌？</h2>'+leave+'<br><br>'+btn('close','繼續玩')+' '+btn('exit',chapter===null?'回選角':'回關卡','gold'):b&&b.result?resultDialog():''
 root.querySelector('.overlay')?.remove()
 if(b)paintTable(!!dialog)
 else root.innerHTML=dialog?'<div inert>'+lobby()+'</div>':lobby()
 if(dialog)root.insertAdjacentHTML('beforeend','<div class="overlay"><article role="dialog" aria-modal="true">'+dialog+'</article></div>')
 if(b&&(!dialog||b.result))queueMove()
}
function stopMove(){
 clearTimeout(timer);timer=null
 if(moveFrame!==null){cancelAnimationFrame(moveFrame);moveFrame=null}
}
function canMove(){
 return b&&!b.result&&storyFrame===null&&!modal&&!help&&visibleTable()&&resizeFrame===null&&
  !finger?.hold&&(!playing()&&!replying()||autoPlay&&coach)&&!root.querySelector('.atlas')
}
// 使用畫面上已顯示的決策，避免再跑一次分析或按對手難度另選一手。
function playLesson(){
 const {option,discard}=coach.move
 if(option){
  b.act(option)
  return finishStep(0,option[0])
 }
 const index=b.h[0].lastIndexOf(discard)
 if(index<0){autoPlay=false;updateTips();return render()}
 b.discard(index)
 finishStep(0,face(b.last))
}
// 倒數和出牌共用同一個計時器。只在有下一局的結算畫面排程，手動操作或離開前景就取消。
function queueNext(game){
 const count=root.querySelector('.overlay [data-do=next] .countdown')
 if(!count)return
 const due=performance.now()+nextSeconds*1000
 function tick(){
  if(!autoPlay||nextPaused||finger?.hold||game!==b||!count.isConnected||!visibleTable()||resizeFrame!==null)return
  const ms=due-performance.now()
  if(ms<=0)return choose('next')
  const left=Math.ceil(ms/1000)
  setLabel(count,String(left))
  const pending=setTimeout(()=>{
   if(timer!==pending)return
   timer=null
   tick()
  },Math.ceil(ms-(left-1)*1000))
  timer=pending
 }
 tick()
}
function queueMove(retrying=false){
 if(timer!=null||moveFrame!==null||!b)return
 const game=b
 if(game.result)return autoPlay&&queueNext(game)
 if(!canMove())return
 const automatic=playing()||replying()
 const delay=automatic?autoDelays.get(speed):moveDelay(b.phase)
 const due=performance.now()+delay
 const pending=setTimeout(()=>{
  if(timer!==pending)return
  timer=null
  if(b!==game||!canMove())return
  // 部分檢視器停止繪圖時仍會觸發計時器。每一步只等一次繪圖通知，不持續輪詢。
  const frame=requestAnimationFrame(()=>{
   if(moveFrame!==frame)return
   moveFrame=null
   if(b!==game||!canMove())return
   if(!retrying&&performance.now()-due>=500){
    // 畫面停頓後留一次讀牌時間。持續低幀率時也能在下一次繪圖繼續。
    notePause('繪圖延遲')
    return queueMove(true)
   }
   if(automatic)return playLesson()
   const p=me(),action=b.ai(isGuest(p))
   finishStep(p,action)
  })
  moveFrame=frame
 },delay)
 timer=pending
}
function finishStep(p,action){
 selected=-1
 if(outcome()==='won')storyFrame=chapter+1
 const claim=['吃','碰','槓','暗槓','加槓'].includes(action)
 const flower=(action==='摸牌'||action.endsWith('槓'))&&b.newFlowers?.length&&b.turn===p
 if(action!=='過'&&action!=='摸牌'&&action!=='胡'){
  log.push(name(p)+(claim?' '+action+(action==='暗槓'?'':' '+face(b.last)):' 打出 '+action))
  if(p&&!isGuest(p)){
   const i=picks[p-1],actor=cast[i]
   const late=b.wall.length<=28
   const aside=claim?b.moves%2?actor[5]:lines.claim[i]:Math.random()<.24?(late?lines.tight[i]:actor[4]):''
   const phrase=!claim&&tileCalls[i][action]
   talk=[p,phrase||action+'！'+aside,claim?'claim':late?'tight':'rest']
  }else talk=null
  if(claim&&action!=='暗槓'&&action!=='加槓'){
   const from=b.m[p].at(-1)?.from
   if(from&&!isGuest(from)&&(!p||b.moves%3===0))talk=[from,lines.taken[picks[from-1]],'taken']
  }
 }
 if(p&&!isGuest(p)&&action==='摸牌'&&b.moves%5===0)talk=[p,lines.draw[picks[p-1]],'draw']
 if(flower){
  log.push(name(p)+' 補花 '+b.newFlowers.map(face).join(''))
  if(p&&!isGuest(p))talk=[p,'補花！'+lines.flower[picks[p-1]],'flower']
 }
 if(b.result)chime(b.result.p>=0?'win':'draw')
 else if(flower)chime('flower')
 else if(claim)chime('meld')
 else if(action!=='過'&&action!=='摸牌')chime('tile')
 updateTips()
 render()
}
function start(next){
 ranking=false;nextPaused=false
 const repeat=next&&(b.result.p===b.dealer||b.result.p<0)
 const d=next?(b.dealer+(repeat?0:1))%4:0
 if(!next){
  autoPlay=false
  if(chapter===null&&level===peakLevel)teaching=false
  let initial=1000
  if(chapter!==null){
   introSeen=true
   const match=challenge(chapter)
   if(!standard)standard={picks,level}
   picks=match.seats;level=match.difficulty;initial=match.hall.points
  }
  pauses=resumes=lastResume=0;points=Array(4).fill(initial);history=[];pastRounds=0
 }
 else{
  const {p,from,delta}=b.result
  if(history.length>=128){history.shift();pastRounds++}
  history.push({title:roundName()+'　'+(p<0?'流局':name(p)+(p===from?' 自摸':' 胡牌')),delta})
  points=points.map((v,i)=>v+delta[i])
 }
 b=new Table(seatStyles(picks),level,d,next?(b.round+(!repeat&&!d?1:0))%4:0,repeat?b.streak+1:0)
 if(outcome()==='won')storyFrame=chapter+1
 talk=[2,cast[picks[1]][4],'open'];selected=-1
 log=[roundName()+'　'+name(b.dealer)+'做莊']
 b.f.forEach((a,p)=>{if(a.length)log.push(name(p)+' 補花 '+a.map(face).join(''))})
 chime('start');updateTips()
}
function choose(id){
 const i=Number(id.match(/\d+$/)?.[0]);notice=''
 if(storyFrame!==null){
  if(!b&&id==='previousScene'&&storyFrame>0)storyFrame--
  else if(!b&&id==='nextScene'&&storyFrame<cleared)storyFrame++
  else if(!b&&id==='beginDuel'&&introPending()){
   storyFrame=null
   start(false)
  }
  else if(id===(b?'settle':'returnStory'))storyFrame=null
  else return
  return render()
 }
 if(autoPlay&&(id.startsWith('hand')||id.startsWith('act')||['discard','deselect','pass'].includes(id)))return
 if(id.startsWith('hand')&&(!b||!playing()||!Number.isInteger(i)||i>=b.h[0].length))return
 if(id==='pass'&&(!b||!replying()))return
 if(id.startsWith('act')&&(!b||(!playing()&&!replying())||!b.options[i]))return
 if((id==='discard'||id==='deselect')&&(!b||!playing()||selected<0||selected>=b.h[0].length))return
 if(id==='start'&&(b||(chapter===null&&picks.length!==3))||id==='next'&&(!b?.result||outcome()!=='playing'))return
 if(id==='mode0'||id==='mode1'){
  if(b||(id==='mode1')===(chapter!==null))return
  readLights()
  chapter=id==='mode0'?null:Math.min(cleared,chapters.length-1)
 }else if(id==='recap'&&!b&&chapter!==null&&!introPending()){
  storyFrame=0
 }else if(id.startsWith('stage')){
  if(b||chapter===null||!chapters[i]||i>cleared)return
  chapter=i
 }else if(id.startsWith('pick')){
  if(picks.includes(i))remove(picks,i)
  else if(picks.length<3)picks.push(i)
  else notice='先點一位已選牌友取消'
 }else if(id.startsWith('level')&&!b&&chapter===null&&levels[i])level=i
 else if(id==='random'){picks=[];const a=range(8);while(picks.length<3)picks.push(...a.splice(Math.floor(Math.random()*a.length),1))}
 else if(id==='start'&&introPending())storyFrame=0
 else if(id==='start'||id==='next')start(id==='next')
 else if(id==='rules')help=true
 else if(id==='faces'&&!b){faceIndex=chapter===null?0:chapters[chapter].rival;callIndex=0;modal='faces'}
 else if(modal==='faces'&&id==='nextCall'){
  root.querySelector('.callPreview').innerHTML=callPreview(faceIndex,++callIndex)
  return
 }
 else if(modal==='faces'&&(id==='prevFace'||id==='nextFace')){
  faceIndex=(faceIndex+cast.length+(id==='prevFace'?-1:1))%cast.length
  callIndex=0
  const gallery=root.querySelector('.gallery')
  setLabel(gallery.querySelector('h2'),cast[faceIndex][0])
  setLabel(gallery.querySelector('small'),faceCaption(faceIndex))
  gallery.querySelector('.expressions').innerHTML=faceGrid(faceIndex)
  gallery.querySelector('.callPreview').innerHTML=callPreview(faceIndex,callIndex)
  return
 }
 else if(id==='close'){help=false;modal=''}
 else if(id==='leave'||id==='records')modal=id
 else if(id==='rank')ranking=true
 else if(id==='pauseNext'&&autoPlay&&b?.result)nextPaused=!nextPaused
 else if(id==='retry'){
  if(!['lost','tie'].includes(outcome()))return
  start(false)
 }
 else if(id==='exit'||id==='advance'){
  if(id==='advance'){
   if(outcome()!=='won'||chapter+1>=chapters.length)return
   chapter++
  }
  if(standard){picks=standard.picks;level=standard.level;standard=null}
  clearCheckpoint();selection=null;coach=null;autoPlay=false;b=null;selected=-1;modal='';ranking=false
 }
 else if(id==='speed')speed=speedSteps[(speedSteps.indexOf(speed)+1)%speedSteps.length]
 else if(id==='audio'){sound=!sound;if(sound){prepareSound();chime('pick')}}
 else if(id==='takeOver'){autoPlay=false}
 else if(id==='tip'){
  if(b.level===peakLevel){tips=!tips;updateTips()}
  else if(autoPlay){autoPlay=false;teaching=false;tips=false;updateTips()}
  else if(teaching){autoPlay=true;selected=-1}
  else if(tips){teaching=true;updateCoach()}
  else{tips=true;updateTips()}
 }
 else if(id==='deselect')return selectHand(-1)
 else if(id==='sort'){
  order=(order+1)%3;arrange()
  selected=-1;chime('pick')
 }
 else if(id.startsWith('hand')&&selected!==i){chime('pick');return selectHand(i)}
 else if((id.startsWith('hand')||id==='discard')&&playing()&&selected>=0){
  b.discard(selected);return finishStep(0,face(b.last))
 }
 else if(id==='pass'||id.startsWith('act')){
  const option=id==='pass'?['過']:b.options[i]
  b.act(option);return finishStep(0,option[0])
 }
 render()
}
document.addEventListener('selectstart',e=>e.preventDefault())
// 同一根手指可能同時收到 pointer、touch 和合成 click。只處理最早送達的按下與放開。
let finger=null,handledPress=false
function clearPress(){
 const held=finger?.hold
 if(finger&&!finger.down)finger.el.removeAttribute('data-pressed')
 finger=null
 if(held)queueMove()
}
function commandNode(target){
 const el=target?.closest?.('[data-do]')
 return el&&root.contains(el)&&!el.disabled&&!el.closest('[inert]')?el:null
}
function activate(el){
 if(!el||!visibleTable())return
 if(el.dataset.do==='rotate'){turns=(turns+1)%4;fit();return}
 if(el.dataset.do==='atlas')return openAtlas()
 if(el.dataset.do==='explain')return openExplanation()
 prepareSound();choose(el.dataset.do)
}
function beginPress(e){
 const touch=e.type==='touchstart'
 if(touch?e.touches.length!==1:!e.isPrimary||e.button!==0){
  clearPress()
  return
 }
 const point=touch?e.touches[0]:e
 const source=touch?'touch':'pointer'
 const id=touch?point.identifier:e.pointerId
 // 兩種事件的識別碼不共用，記住兩者，以任一種抬起事件結束。
 if(finger&&finger[source]===undefined&&finger.type==='touch'&&(touch||e.pointerType==='touch')){
  finger[source]=id
  if(touch&&e.cancelable)e.preventDefault()
  return
 }
 clearPress()
 const el=commandNode(e.target)
 handledPress=!!el
 if(!el)return
 regainFocus()
 // cancelable 只決定能否阻止瀏覽器的預設動作，不影響遊戲接收按鍵。
 if(touch&&e.cancelable)e.preventDefault()
 const down=selected>=0&&b&&playing()&&el.dataset.do==='hand'+selected
 finger={el,cmd:el.dataset.do,x:point.clientX,y:point.clientY,type:touch?'touch':e.pointerType,[source]:id,down}
 // 慢按接手或詳解時，從指腹碰到按鈕就先停住，放開才觸發操作。
 if(autoPlay&&(b?.result||['takeOver','tip','explain'].includes(finger.cmd))){
  finger.hold=true
  stopMove()
 }
 if(down)activate(el)
 else if(finger.type==='touch')el.setAttribute('data-pressed','')
}
// 慢按時指腹會移動。只在放開落到別處時，才檢查落點與原控制項的距離。
function releasedOn(tap,point){
 const x=point.clientX,y=point.clientY,dx=x-tap.x,dy=y-tap.y
 const drift=dx*dx+dy*dy,slop=tap.type==='touch'?5:0
 if(drift<=slop*slop)return true
 // 指標捕捉下事件目標仍指向起點，實際落點須由畫面取得。
 const at=(x,y)=>commandNode(document.elementFromPoint(x,y))
 const hit=at(x,y)
 if(hit===tap.el||(!hit&&drift<=14*14))return true
 if(!slop)return false
 // 從落點往起點各軸最多退回 5 點，沿用旋轉、縮放後的實際觸控範圍。
 // 只認原先按下的控制項，滑入鄰牌深處仍會取消。
 const back=d=>Math.max(-slop,Math.min(slop,d))
 return at(x-back(dx),y-back(dy))===tap.el
}
function endPress(e){
 const tap=finger
 if(!tap)return
 const touch=e.type==='touchend'
 const point=touch?e.changedTouches[0]:e
 if(!point||(touch?point.identifier!==tap.touch:e.pointerId!==tap.pointer))return
 clearPress()
 if(touch&&e.cancelable)e.preventDefault()
 if(tap.down||touch&&e.touches.length||tap.el.dataset.do!==tap.cmd||!commandNode(tap.el))return
 if(releasedOn(tap,point))activate(tap.el)
}
function cancelPress(e){
 if(!finger)return
 if(e.type==='pointercancel'){
  if(e.pointerId!==finger.pointer)return
  // 有些檢視器只中止指標事件。仍有同一根手指時，等實際的 touchend 或 touchcancel。
  if(finger.touch!==undefined){finger.pointer=null;return}
 }
 clearPress()
}
for(const type of ['pointerdown','touchstart'])root.addEventListener(type,beginPress,{capture:true,passive:false})
for(const type of ['pointerup','touchend'])document.addEventListener(type,endPress,{capture:true,passive:false})
for(const type of ['pointercancel','touchcancel'])document.addEventListener(type,cancelPress,{capture:true,passive:true})
root.addEventListener('contextmenu',e=>{
 if((finger?.type==='touch'||e.pointerType==='touch')&&commandNode(e.target))e.preventDefault()
},{capture:true})
root.addEventListener('dblclick',e=>{e.preventDefault();e.stopPropagation()},{capture:true})
root.addEventListener('click',e=>{
 const el=commandNode(e.target)
 // 鍵盤、輔助使用及程式觸發的獨立 click 仍可操作。原生圖鑑控制項沿用預設行為。
 if(el&&handledPress&&e.detail>0){e.preventDefault();return}
 activate(el)
})
function notePause(reason){
 pauses++
 lastPause=new Date().toTimeString().slice(0,8)+'（'+reason+'）'
}
function suspendGame(){
 clearPress();stopMove()
 if(resizeFrame!==null){cancelAnimationFrame(resizeFrame);resizeFrame=null}
 if(paused)return
 paused=true
 if(b){
  notePause(pauseReason())
  checkpoint()
 }
}
// pagehide 和 visibilitychange 的順序不固定。離頁後即使先收到尺寸或可見通知，也要等 pageshow。
document.addEventListener('visibilitychange',()=>document.hidden?suspendGame():requestFit())
window.addEventListener('pagehide',()=>{pageAway=true;suspendGame()})
window.addEventListener('pageshow',()=>{pageAway=false;windowAway=false;requestFit()})
// 外部檢視器顯示原生視窗時，網頁可能仍是 visible，先凍結對手並保留最後一幀。
window.addEventListener('blur',()=>{if(b){windowAway=true;suspendGame()}})
function regainFocus(){
 if(!windowAway)return
 windowAway=false
 requestFit()
}
window.addEventListener('focus',regainFocus)
// 有的宿主回前景後沒有補送 focus。第一次真實觸控也能恢復。
root.addEventListener('pointerdown',regainFocus,{capture:true,passive:true})
document.addEventListener('keydown',e=>{
 if(!visibleTable())return
 if((e.metaKey||e.ctrlKey)&&!e.altKey&&!e.isComposing&&e.key.toLowerCase()==='a'){
  e.preventDefault();return
 }
 if(e.metaKey||e.ctrlKey||e.altKey||e.isComposing||root.querySelector('.atlas[open]'))return
 if(storyFrame!==null){
  if(e.key==='Escape')choose(b?'settle':'returnStory')
  return
 }
 if(e.target.closest?.('[data-do=explain]')&&(e.key==='Enter'||e.key===' '))return
 if(help||modal){if(e.key==='Escape')choose('close');return}
 if(!b)return
 if(b.result){
  if(autoPlay&&!e.repeat&&e.key==='Escape'&&outcome()==='playing')choose('pauseNext')
  return
 }
 if(autoPlay){
  if(e.key==='Escape'&&!e.repeat){e.preventDefault();choose('takeOver')}
  return
 }
 let cmd
 if(replying()&&(e.key===' '||e.key==='Escape'))cmd='pass'
 else if(playing()){
  if(e.key==='ArrowLeft'||e.key==='ArrowRight'){
   const n=b.h[0].length,step=e.key==='ArrowLeft'?-1:1
   const next=selected<0?(step===1?0:n-1):(selected+n+step)%n
   e.preventDefault();return selectHand(next)
  }
  if(e.key==='Enter'&&selected>=0)cmd='discard'
  if(e.key==='Escape')cmd='deselect'
 }
 if(cmd){e.preventDefault();if(!e.repeat)choose(cmd)}
})
if(location.hash!=='#tiles')resumeGame()
// 先還原方向再排版。預覽的縮放不會解除背景暫停或啟用輸入。
fit()
render()
if(location.hash==='#tiles')openAtlas()
