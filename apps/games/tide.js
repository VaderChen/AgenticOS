"use strict";
(() => {
  const $=id=>document.getElementById(id);
  const lang=["zh","ja","ko"].indexOf(navigator.language.slice(0,2))+1;
  const t=(...labels)=>labels[lang];
  document.documentElement.lang=["en","zh-TW","ja","ko"][lang];
  const names={
    title:t("Tide Crystals","潮汐方晶","潮の結晶","파도 결정"),
    points:t("Score","得分","スコア","점수"), lines:t("Rows","消行","消去行","줄"),
    speed:t("Level","等級","レベル","레벨"),nextTitle:t("Next","下一個","次","다음"),
    help:t("Fill rows to trigger cascades. ↑ rotate · ↓ descend · Space drop · P pause",
      "填滿一行，讓浮空方晶沉降連消。↑ 旋轉，↓ 加速，空白鍵直落，P 暫停。",
      "行を埋めて連鎖。↑ 回転、↓ 加速、スペースで落下、P で停止。",
      "줄을 채우면 연쇄 낙하합니다. ↑ 회전 ↓ 가속 스페이스 낙하 P 일시 정지")
  };
  for(const [key,label] of Object.entries(names)) $(key).textContent=label;
  const actions={left:t("Left","左移","左","왼쪽"),right:t("Right","右移","右","오른쪽"),
    turn:t("Rotate","旋轉","回転","회전"),down:t("Down","下降","下","아래"),drop:t("Drop","直落","落下","낙하")};
  const shapes=JSON.parse($("shapes").content.textContent).map(s=>s.split("/").map(r=>Array.from(r,Number)));
  const colors=["","#42ddce","#ffb864","#b7a0ff","#ff7b94","#7dd8ff","#d0eb72","#ffa184","#7cafff","#ff99de"];
  const sea=$("sea").getContext("2d"), preview=$("next").getContext("2d");
  $("sea").setAttribute("aria-label",names.title);
  let audio,enabled=true;
  const tones={start:[330,494,659],pause:[494,330],left:[245],right:[277],turn:[440,554],
    down:[196],drop:[294,147],lock:[110],wall:[98],clear:[523,659,784],level:[659,784,988,1318],end:[392,330,247,165]};
  function unlock(){
    if(!enabled)return;
    try{
      if(!audio)audio=new (window.AudioContext||window.webkitAudioContext)();
      if(audio.state==="suspended")audio.resume().catch(()=>{});
    }catch{audio=null}
  }
  function play(event,chain=1){
    if(!enabled||!audio)return;
    const short=["left","right","wall","down","lock"].includes(event);
    tones[event].forEach((hz,i)=>{
      const a=audio.currentTime+i*.065,b=a+(short ? .065:.19);
      const wave=audio.createOscillator(),gain=audio.createGain();
      wave.type=short?"triangle":"sine";
      wave.frequency.value=hz*Math.pow(2,(chain-1)/6);
      gain.gain.setValueAtTime(0,a);
      gain.gain.linearRampToValueAtTime(short ? .035:.075,a+.008);
      gain.gain.exponentialRampToValueAtTime(.0001,b);
      wave.connect(gain).connect(audio.destination);
      wave.start(a);wave.stop(b);
    });
  }
  function soundLabel(){
    $("sound").textContent=enabled?t("Sound on","音效開","音あり","소리 켬"):t("Muted","靜音","消音","음소거");
    $("sound").setAttribute("aria-pressed",String(enabled));
  }
  $("sound").onclick=()=>{
    enabled=!enabled;
    if(enabled){unlock();play("turn")}else if(audio)audio.suspend().catch(()=>{});
    soundLabel();
  };
  soundLabel();
  const blank=()=>Array(9).fill(0);
  let board=Array.from({length:15},blank),bag=[],piece,next,score=0,lines=0,state="ready";
  let particles=[],timer,frame,deadline=0,remaining=0,phase=0,chain=0;
  const level=()=>1+Math.floor(lines/6);
  function drawId(){
    if(!bag.length)bag=shapes.map((_,i)=>i+1);
    return bag.splice(Math.floor(Math.random()*bag.length),1)[0];
  }
  function each(matrix,fn){
    matrix.forEach((row,y)=>row.forEach((v,x)=>{if(v)fn(x,y)}));
  }
  function fits({x,y,m}){
    let ok=true;
    each(m,(i,j)=>{if(board[y+j]?.[x+i]!==0)ok=false});
    return ok;
  }
  function landing(){
    let y=piece.y;
    while(fits({...piece,y:y+1}))y++;
    return y;
  }
  // 兩種尺寸共用一張小型材質圖。只有移動中的落點提示需要另外描邊。
  const gems=document.createElement("canvas");
  gems.width=50*(colors.length-1);gems.height=50;
  const art=gems.getContext("2d");
  function facet(tint,...coords){
    art.fillStyle=tint;
    art.beginPath();
    art.moveTo(coords[0],coords[1]);
    for(let i=2;i<coords.length;i+=2)art.lineTo(coords[i],coords[i+1]);
    art.closePath();
    art.fill();
  }
  for(const color of colors.slice(1)){
    art.fillStyle=color;
    art.beginPath();art.roundRect(2,2,46,46,8);art.fill();
    facet("#fff9",5,5,10,2,40,2,45,5,36,13,14,13);
    facet("#fffa",4,7,14,14,14,34,2,40,2,10);
    facet("#20255d48",46,6,48,10,48,40,36,34,36,14);
    facet("#0d1d5770",3,41,14,35,36,35,47,41,40,48,10,48);
    facet("#11568030",14,13,36,13,14,35);
    facet("#fff9",22,22,25,15,28,22,35,25,28,28,25,35,22,28,15,25);
    art.translate(50,0);
  }
  function gem(c,x,y,s,id,ghost=false){
    if(ghost){
      c.strokeStyle=colors[id];c.lineWidth=2;c.strokeRect(x+5,y+5,s-10,s-10);return;
    }
    c.drawImage(gems,(id-1)*50,0,50,50,x,y,s,s);
  }
  function paint(){
    sea.clearRect(0,0,450,750);
    board.forEach((row,y)=>row.forEach((v,x)=>{
      if(v)gem(sea,x*50,y*50,50,v);
    }));
    if(piece&&state==="run"){
      const target=landing();
      each(piece.m,(i,j)=>{
        const x=(piece.x+i)*50;
        gem(sea,x,(target+j)*50,50,piece.id,true);
        gem(sea,x,(piece.y+j)*50,50,piece.id);
      });
    }
    if(state!=="run"){
      sea.fillStyle="#071c36ae";sea.fillRect(0,0,450,750);
      if(state==="ready"){
        const reef=[4,3,3,2,1,2,3,4,5];
        reef.forEach((h,x)=>{
          for(let i=0;i<h;i++)gem(sea,x*50,700-i*50,50,1+(x+i*2)%9);
        });
        each(shapes[2],(x,y)=>gem(sea,150+x*50,110+y*50,50,1));
      }
      sea.fillStyle="#ffffff";sea.font="bold 36px system-ui";sea.textAlign="center";
      sea.fillText(state==="ready"?names.title:state==="paused"?t("Paused","已暫停","一時停止","일시 정지"):t("Game over","遊戲結束","ゲーム終了","게임 종료"),225,380);
    }
  }
  const copyTitle=t("Copy board","複製盤面","盤面をコピー","보드 복사");
  const share=$("share"),snapshot=$("snapshot");
  snapshot.setAttribute("aria-label",copyTitle);
  share.onclick=async()=>{
    if(state!=="paused"||!piece)return;
    const data=JSON.stringify({
      board:board.map(row=>row.join("")).join("/"),
      placement:[piece.id,piece.turns,piece.x+1,piece.y+1].join(" ")
    });
    const current=piece;
    try{
      await navigator.clipboard.writeText(data);
      if(state==="paused"&&piece===current)share.textContent=t("Copied","已複製","コピー済み","복사됨");
    }catch{
      if(state!=="paused"||piece!==current)return;
      snapshot.value=data;snapshot.hidden=false;snapshot.focus();snapshot.select();
    }
  };
  snapshot.onblur=()=>{snapshot.hidden=true};
  function hud(){
    share.hidden=state!=="paused"||!piece;
    share.textContent=copyTitle;
    snapshot.hidden=true;
    $("score").textContent=score;$("count").textContent=lines;$("level").textContent=level();
    $("go").textContent=state==="ready"?t("Start","開始","開始","시작"):state==="paused"?t("Resume","繼續","再開","계속"):
      state==="end"?t("Retry","再玩一次","もう一度","다시"):t("Pause","暫停","一時停止","정지");
    preview.clearRect(0,0,196,128);
    const m=shapes[next-1];
    each(m,(x,y)=>gem(preview,98+(x-m[0].length/2)*40,64+(y-m.length/2)*40,40,next));
  }
  function spawn(){
    const id=next,m=shapes[id-1];
    piece={id,m,turns:0,x:Math.floor((9-m[0].length)/2),y:0};
    next=drawId();chain=0;
    if(!fits(piece)){state="end";play("end")}
    hud();paint();schedule();
  }
  function schedule(delay=Math.max(115,780*Math.pow(.86,level()-1))){
    clearTimeout(timer);
    if(state!=="run")return;
    deadline=performance.now()+delay;
    timer=setTimeout(()=>{move("down",true);if(piece)schedule()},delay);
  }
  // 只在消行期間繪製粒子。每輪結束後分欄沉降，再檢查連消。
  function settle(){
    const full=[];
    board.forEach((row,y)=>{if(row.every(Boolean))full.push(y)});
    if(!full.length){spawn();return}
    const before=level();
    chain++;lines+=full.length;score+=100*full.length**2*chain*before;
    play("clear",chain);if(level()>before)play("level");
    const reduced=window.matchMedia("(prefers-reduced-motion: reduce)").matches;
    for(const y of full){
      board[y].forEach((id,x)=>{
        for(let n=0;n<(reduced?0:7);n++)particles.push({
          x:x*50+25,y:y*50+25,vx:Math.random()*116-58,vy:-Math.random()*110,
          size:4+Math.random()*9,color:colors[id]
        });
      });
      board[y]=blank();
    }
    phase=0;hud();animate(reduced?90:420);
  }
  function animate(duration){
    const start=performance.now()-phase*duration;
    function draw(now){
      phase=Math.max(0,Math.min(1,(now-start)/duration));
      paint();sea.save();sea.globalAlpha=1-phase;
      for(const p of particles){
        sea.fillStyle=p.color;
        sea.fillRect(p.x+p.vx*phase,p.y+p.vy*phase+96*phase*phase,p.size,p.size);
      }
      sea.restore();
      if(phase<1){frame=requestAnimationFrame(draw);return}
      particles=[];
      for(let x=0;x<9;x++){
        let dst=15;
        for(let y=14;y>=0;y--)if(board[y][x])board[--dst][x]=board[y][x];
        while(dst)board[--dst][x]=0;
      }
      settle();
    }
    frame=requestAnimationFrame(draw);
  }
  function move(action,auto=false){
    if(state!=="run"||!piece)return;
    const p={...piece};
    if(action==="turn"){
      p.turns=(p.turns+1)%4;
      p.m=p.m[0].map((_,x)=>p.m.map(row=>row[x]).reverse());
      for(const shift of [0,-1,1,-2,2]){
        p.x=piece.x+shift;
        if(fits(p))break;
      }
    }else if(action==="drop"){
      p.y=landing();score+=(p.y-piece.y)*2;play("drop");
    }else if(action==="down")p.y++;
    else p.x+=action==="left"?-1:1;
    if(action==="drop"||!fits(p)){
      if(action!=="drop"&&action!=="down"){play("wall");return}
      clearTimeout(timer);
      const locked=action==="drop"?p:piece;
      each(locked.m,(x,y)=>board[locked.y+y][locked.x+x]=locked.id);
      piece=null;play("lock");settle();return;
    }
    piece=p;
    if(!auto){
      play(action);
      if(action==="down"){score++;hud();schedule()}
    }
    paint();
  }
  function toggle(){
    if(state==="run"){
      state="paused";remaining=Math.max(0,deadline-performance.now());
      clearTimeout(timer);cancelAnimationFrame(frame);play("pause");hud();paint();return;
    }
    unlock();play("start");
    if(state==="paused"){
      state="run";hud();paint();
      if(piece)schedule(remaining);else animate(particles.length?420:90);
    }else{
      board=Array.from({length:15},blank);score=lines=0;state="run";spawn();
    }
  }
  $("go").onclick=toggle;
  for(const [key,label] of Object.entries(actions)){
    const button=$(key);
    button.title=label;button.setAttribute("aria-label",label);
    button.onclick=()=>move(key);
  }
  const keys={ArrowLeft:"left",ArrowRight:"right",ArrowUp:"turn",ArrowDown:"down",Space:"drop"};
  document.addEventListener("keydown",e=>{
    if(e.altKey||e.ctrlKey||e.metaKey)return;
    if(e.code==="KeyP"||(e.code==="Space"&&state!=="run"&&e.target.tagName!=="BUTTON")){
      e.preventDefault();if(!e.repeat)toggle();return;
    }
    const action=keys[e.code];
    if(!action||state!=="run")return;
    e.preventDefault();
    if(!e.repeat||action==="left"||action==="right"||action==="down")move(action);
  });
  function autoPause(){if(state==="run")toggle()}
  window.addEventListener("blur",autoPause);
  document.addEventListener("visibilitychange",()=>{if(document.hidden)autoPause()});
  next=drawId();hud();paint();
})();
