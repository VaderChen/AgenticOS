"use strict";
const $ = id => document.getElementById(id);
const host = window.webkit?.messageHandlers?.documentEditor;
const layout=JSON.parse($("layout").textContent);
const {directions,colors,views,listener,speakers,responseAxis,statusText}=layout;
const status=$("status"), route=$("route"), profile=$("profile"), signal=$("signal");
const playButton=$("play"), stopButton=$("stop"), viewButtons=document.querySelectorAll("[data-view]");
const response=$("response"), dial=$("bearing-dial");
const TAU = Math.PI * 2;
const clamp = (n,a,b) => Math.max(a,Math.min(b,n));
const dot = (a,b) => a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
const sub = (a,b) => a.map((x,i)=>x-b[i]);
const cross = (a,b) => [a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]];
const norm = a => a.map(x=>x/Math.hypot(...a));
let [yaw,pitch,distance]=views.orbit;
let selected = 0, data, playing = false;
let dirty = false, drag, selection = 0, playback = 0, pending = false;
let scene = $("scene");
const markers = [], list = [], hits = [];
const elevation=$("elevation");
let degrees=0;
// 聆聽者面朝 +Z，右手指向 -X。方位角從正前方往聆聽者右側為正。
function speakerPosition(azimuth,height){
  const bass=azimuth===null;
  const az=(azimuth??-18)*Math.PI/180, el=height*Math.PI/180;
  const radius=bass?1.08:1.49*Math.cos(el);
  return [-Math.sin(az)*radius,bass?-.65:.02+1.49*Math.sin(el),Math.cos(az)*radius];
}
const positions=directions.map(d=>speakerPosition(d[3],degrees));
const parts = [];
function setElevation(value){
  if(![-20,-10,0,10,20].includes(value))return;
  elevation.value=String(value);
  if(value===degrees)return;
  degrees=value;
  directions.forEach((d,id)=>{positions[id]=speakerPosition(d[3],degrees);});
  invalidate();
}
// 喇叭頂點保留在自身座標，調整高度只平移視點，避免重建和上傳頂點緩衝區。
function partEye(eye,id){
  return id<0?eye:sub(eye,positions[id]);
}
function mesh(mode, id, build) {
  const vertices = [];
  build((point,color)=>vertices.push(...point,...color));
  parts.push({mode,id,vertices});
}
const tone = (color,k) => color.map(x=>clamp(x*k,0,1));
function line(add,a,b,color) { add(a,color); add(b,color); }
function arc(add,fn,color,steps=48,length=TAU,start=0) {
  for(let i=0;i<steps;i++) line(add,fn(start+length*i/steps),fn(start+length*(i+1)/steps),color);
}
function ellipsoid(add, center, scale, color, rings=14, slices=24) {
  function point(lat,lon) {
    const n = [Math.cos(lat)*Math.sin(lon),Math.sin(lat),Math.cos(lat)*Math.cos(lon)];
    const lit = tone(color,.59+.46*Math.max(0,dot(n,[-.4,.61,.61])));
    add(n.map((value,i)=>center[i]+value*scale[i]),lit);
  }
  for(let i=0;i<rings;i++) {
    const a = Math.PI*(i/rings-.5), b = a+Math.PI/rings;
    for(let j=0;j<slices;j++){
      const c = TAU*j/slices, d = c+TAU/slices;
      point(a,c);point(b,c);point(a,d);point(a,d);point(b,c);point(b,d);
    }
  }
}
let head;
function buildScene(){
  mesh("lines",-1,add=>{
    for(let i=0;i<12;i++){
      const a = TAU*i/12;
      arc(add,t=>[1.61*Math.sin(a)*Math.cos(t),1.46*Math.sin(t),1.61*Math.cos(a)*Math.cos(t)],colors.grid,32,Math.PI,-Math.PI/2);
    }
    for(const y of [-.78,-.42,0,.42,.78]){
      const radius=1.61*Math.sqrt(1-(y/1.46)**2);
      arc(add,t=>[radius*Math.sin(t),y,radius*Math.cos(t)],colors.grid);
    }
  });
  head=parts.length;
  mesh("triangles",-1,add=>{
    for(const [center,scale,tint,rings,slices] of listener.head)
      ellipsoid(add,center,scale,colors[tint],rings,slices);
  });
  mesh("triangles",-1,add=>{
    for(const sign of [-1,1])
      for(const [[x,y,z],scale,tint,rings,slices] of listener.earcups)
        ellipsoid(add,[sign*x,y,z],scale,colors[tint],rings,slices);
  });
  mesh("triangles",-1,add=>{
    const [x,y,z]=listener.earcups[1][0];
    function band(t,a){
      const radius=.016*Math.cos(a);
      const normal=[Math.cos(t)*Math.cos(a),Math.sin(t)*Math.cos(a),Math.sin(a)];
      add([(x+radius)*Math.cos(t),y+(.419+radius)*Math.sin(t),z+.042*Math.sin(a)],
          tone(colors.trim,.82+.36*dot(normal,[-.4,.61,.61])));
    }
    for(let i=0;i<36;i++)for(let j=0;j<10;j++){
      const a=i*Math.PI/36,b=(i+1)*Math.PI/36,c=j*TAU/10,d=(j+1)*TAU/10;
      band(a,c);band(b,c);band(b,d);band(a,c);band(b,d);band(a,d);
    }
  });
  positions.forEach((center,id)=>{
    const toward = norm([-center[0],0,-center[2]]);
    const right = cross([0,1,0],toward);
    const local = (x,y,z)=>right.map((v,i)=>v*x+toward[i]*z+(i===1?y:0));
    const {half,drivers}=directions[id][0]==="lfe"?speakers.lfe:speakers.main;
    const corner = i=>local(i&1?half[0]:-half[0],i&2?half[1]:-half[1],i&4?half[2]:-half[2]);
    mesh("triangles",id,add=>{
      for(const [face,shade] of speakers.faces){
        const color=tone(colors.shell,shade);
        for(const j of [0,1,2,0,2,3]) add(corner(face[j]),color);
      }
      for(const [offset,radius] of drivers){
        for(let j=0;j<24;j++){
          add(local(0,offset,half[2]+.008),colors.cone);
          for(const t of [TAU*j/24,TAU*(j+1)/24])
            add(local(radius*Math.sin(t),offset+radius*Math.cos(t),half[2]+.009),tone(colors.cone,.86+.12*Math.cos(t)));
        }
      }
    });
    mesh("lines",id,add=>{
      for(const [a,b] of speakers.edges)line(add,corner(a),corner(b),colors.ring);
      for(const [offset,,radius] of drivers)
        arc(add,t=>local(radius*Math.sin(t),offset+radius*Math.cos(t),half[2]+.011),colors.ring,24);
    });
  });
}

function glRenderer(canvas) {
  const gl = canvas.getContext("webgl",{alpha:true,antialias:true});
  if(!gl)return null;
  function shader(type,source) {
    const s=gl.createShader(type);gl.shaderSource(s,source);gl.compileShader(s);
    if(!gl.getShaderParameter(s,gl.COMPILE_STATUS))throw Error(gl.getShaderInfoLog(s));
    return s;
  }
  const p=gl.createProgram();
  gl.attachShader(p,shader(gl.VERTEX_SHADER,$("vertex-shader").textContent));
  gl.attachShader(p,shader(gl.FRAGMENT_SHADER,$("fragment-shader").textContent));
  gl.linkProgram(p);
  if(!gl.getProgramParameter(p,gl.LINK_STATUS))throw Error(gl.getProgramInfoLog(p));
  gl.useProgram(p);
  const a=[gl.getAttribLocation(p,"position"),gl.getAttribLocation(p,"color")];
  for(const i of a)gl.enableVertexAttribArray(i);
  const uniforms=Object.fromEntries(["eye","right","up","forward","scale","highlight"].map(name=>[name,gl.getUniformLocation(p,name)]));
  const buffers=parts.map(()=>gl.createBuffer()), sources=[];
  gl.enable(gl.DEPTH_TEST);
  gl.clearColor(0,0,0,0);
  return camera=>{
    gl.viewport(0,0,canvas.width,canvas.height);
    gl.clear(gl.COLOR_BUFFER_BIT|gl.DEPTH_BUFFER_BIT);
    for(const name of ["right","up","forward"])gl.uniform3fv(uniforms[name],camera[name]);
    gl.uniform2fv(uniforms.scale,camera.scale);
    parts.forEach((part,i)=>{
      gl.bindBuffer(gl.ARRAY_BUFFER,buffers[i]);
      if(sources[i]!==part.vertices){
        sources[i]=part.vertices;
        gl.bufferData(gl.ARRAY_BUFFER,new Float32Array(part.vertices),gl.STATIC_DRAW);
      }
      gl.vertexAttribPointer(a[0],3,gl.FLOAT,false,24,0);
      gl.vertexAttribPointer(a[1],3,gl.FLOAT,false,24,12);
      gl.uniform3fv(uniforms.eye,partEye(camera.eye,part.id));
      gl.uniform1f(uniforms.highlight,light(part.id));
      gl.drawArrays(part.mode==="triangles"?gl.TRIANGLES:gl.LINES,0,part.vertices.length/6);
    });
  };
}

function project(point,camera,w,h) {
  const v=sub(point,camera.eye), d=dot(v,camera.forward);
  return [w*(.5+.5*dot(v,camera.right)*camera.scale[0]/d),
          h*(.5-.5*dot(v,camera.up)*camera.scale[1]/d),d];
}
function fallback(canvas) {
  const ctx=canvas.getContext("2d");
  return camera=>{
    const w=canvas.width,h=canvas.height;
    ctx.clearRect(0,0,w,h);
    const faces=[];
    for(const part of parts){
      const local=part.id<0?camera:{...camera,eye:partEye(camera.eye,part.id)};
      const count=part.mode==="lines"?2:3;
      for(let i=0;i<part.vertices.length;i+=6*count){
        const points=[];
        for(let j=0;j<count;j++)points.push(project(part.vertices.slice(i+j*6,i+j*6+3),local,w,h));
        if(points.some(p=>p[2]<.12))continue;
        const glow=light(part.id);
        const color=part.vertices.slice(i+3,i+6).map((v,j)=>v+([.54,.88,1][j]-v)*glow);
        faces.push({points,color,depth:points.reduce((n,p)=>n+p[2],0)/count});
      }
    }
    faces.sort((a,b)=>b.depth-a.depth);
    for(const {points,color} of faces){
      ctx.beginPath();
      ctx.moveTo(points[0][0],points[0][1]);
      for(const [x,y] of points.slice(1))ctx.lineTo(x,y);
      ctx.fillStyle=ctx.strokeStyle="rgb("+color.map(x=>Math.round(x*255)).join(",")+")";
      if(points.length===3){ctx.closePath();ctx.fill();}else ctx.stroke();
    }
  };
}
let renderer;
function useFallback(){
  const replacement=scene.cloneNode();
  scene.replaceWith(replacement);
  scene=replacement;renderer=fallback(scene);scene.dataset.renderer="canvas";
}
function setup(){
  try { renderer=glRenderer(scene); } catch { renderer=null; }
  if(renderer){
    scene.dataset.renderer="webgl";
    scene.addEventListener("webglcontextlost",()=>{
      useFallback();bindScene();invalidate();
    },{once:true});
  } else useFallback();
}
function size(canvas) {
  const ratio=Math.min(devicePixelRatio||1,2);
  const w=Math.max(1,Math.round(canvas.clientWidth*ratio)), h=Math.max(1,Math.round(canvas.clientHeight*ratio));
  if(canvas.width!==w || canvas.height!==h){canvas.width=w;canvas.height=h;}
  return [w,h,ratio];
}
function drawScene(){
  dirty=false;
  if(!renderer)return;
  const [w,h]=size(scene);
  const eye=[distance*Math.cos(pitch)*Math.sin(yaw),distance*Math.sin(pitch),distance*Math.cos(pitch)*Math.cos(yaw)];
  const forward=norm(sub([0,-.05,0],eye));
  const right=norm(cross(forward,[0,1,0])), up=cross(right,forward);
  const aspect=w/h, scale=Math.min(2.28,2.60*aspect);
  const camera={eye,forward,right,up,scale:[scale/aspect,scale]};
  renderer(camera);
  positions.forEach((position,i)=>{
    hits[i]=project(position,camera,scene.clientWidth,scene.clientHeight);
    const below=[position[0],position[1]-(i===3?.18:.22),position[2]];
    const [x,y,d]=project(below,camera,scene.clientWidth,scene.clientHeight);
    markers[i].hidden=d<.12;
    markers[i].style.left=x+"px";markers[i].style.top=y+"px";
  });
}
function invalidate(){if(!dirty){dirty=true;requestAnimationFrame(drawScene);}}
function markView(view) {
  for(const button of viewButtons)
    button.setAttribute("aria-pressed",String(button.dataset.view===view));
  invalidate();
}
function setView(view) {
  [yaw,pitch,distance]=views[view];
  markView(view);
}
function turn(dx,dy){
  yaw+=dx*.011;pitch=clamp(pitch+dy*.009,-1.25,1.545);
  markView("orbit");
}
function zoom(factor){
  distance=clamp(distance*factor,2.45,8);
  invalidate();
}
function bindScene(){
  const on=scene.addEventListener.bind(scene);
  on("pointerdown",e=>{
    if(!e.isPrimary||e.button!==0)return;
    drag={id:e.pointerId,x:e.clientX,y:e.clientY};
    if(e.isTrusted)scene.setPointerCapture(e.pointerId);
  });
  on("pointermove",e=>{
    if(drag?.id!==e.pointerId)return;
    if(e.clientX!==drag.x||e.clientY!==drag.y)drag.moved=true;
    turn(e.clientX-drag.x,e.clientY-drag.y);
    drag.x=e.clientX;drag.y=e.clientY;
  });
  on("pointerup",e=>{
    if(!drag||drag.moved){drag=null;return;}
    drag=null;
    const rect=scene.getBoundingClientRect();
    const nearest=hits.map(([x,y],i)=>[Math.hypot(x+rect.left-e.clientX,y+rect.top-e.clientY),i])
      .sort((a,b)=>a[0]-b[0])[0];
    if(nearest?.[0]<16)choose(nearest[1],true);
  });
  for(const kind of ["pointercancel","lostpointercapture"])on(kind,()=>{drag=null;});
  on("wheel",e=>{
    e.preventDefault();zoom(Math.exp(e.deltaY*.0015));
  },{passive:false});
  on("keydown",e=>{
    if(Object.hasOwn(layout.arrowKeys,e.key))turn(...layout.arrowKeys[e.key]);
    else if(Object.hasOwn(layout.zoomKeys,e.key))zoom(layout.zoomKeys[e.key]);
    else if(e.key==="Home")setView("orbit");
    else return;
    e.preventDefault();
  });
}

function chart(){
  const [w,h,r]=size(response),ctx=response.getContext("2d");
  ctx.clearRect(0,0,w,h);
  const left=25*r,top=4*r,bottom=h-17*r,right=w-5*r;
  const X=i=>left+i/95*(right-left),Y=db=>top+(18-clamp(db,-42,18))/60*(bottom-top);
  ctx.font=`${9*r}px system-ui`;ctx.fillStyle="#536b78";ctx.strokeStyle="#b0c4cf";
  for(const db of responseAxis.levels){
    const y=Y(db);ctx.fillText(db,0,y+3*r);
    ctx.beginPath();ctx.moveTo(left,y);ctx.lineTo(right,y);ctx.stroke();
  }
  for(const [i,txt] of responseAxis.frequencies){
    const x=X(i);ctx.fillText(txt,clamp(x-6*r,left,w-21*r),h-3*r);
  }
  const plot=live?live.response:data;
  if(!plot)return;
  for(const [ear,color] of Object.entries(responseAxis.ears)){
    ctx.beginPath();
    plot[ear].forEach((db,i)=>{if(!i)ctx.moveTo(X(i),Y(db));else ctx.lineTo(X(i),Y(db));});
    ctx.strokeStyle=color;ctx.lineWidth=1.5*r;ctx.stroke();
  }
}
async function request(op){
  const reply=await host.postMessage(JSON.stringify({op,speaker:directions[selected][0],route:route.value,profile:profile.value,signal:signal.value}));
  return JSON.parse(reply);
}
function showStatus(key){status.textContent=statusText[key]??"";}
function applySystemProfile({system_profile:systemProfile,elevation}){
  setElevation(elevation);
  if(systemProfile==="off"||systemProfile==="unsupported"){
    data=null;
    showStatus(systemProfile);
    return false;
  }
  if(systemProfile)profile.value=systemProfile;
  return true;
}
function update(){
  const index=live?live.id:selected;
  const measurement=live?live.response:data;
  const [,short,name,angle]=directions[index]||[];
  $("selected").textContent=index<0?"靜音":short+" · "+name;
  $("bearing").textContent=index<0?"":angle===null?"120 Hz 低通":"方位 "+angle+"° · 高度 "+elevation.selectedOptions[0].textContent;
  $("direction-title").textContent=live?"目前最強聲道":"選定喇叭方向";
  $("explain").textContent=live?"亮度依各聲道峰值變化。曲線與數值顯示最強聲道的 HRIR。":"曲線與數值取自選定的 HRIR。";
  dial.toggleAttribute("data-silent",index<0);
  dial.toggleAttribute("data-lfe",angle===null);
  dial.style.setProperty("--bearing",String(angle??0)+"deg");
  $("playing").hidden=!playing||starting;playButton.disabled=pending||playing;stopButton.disabled=!playing;
  elevation.disabled=playing||pending;
  profile.disabled=playing||route.value==="system";
  route.disabled=signal.disabled=playing;
  for(let i=0;i<list.length;i++)for(const b of [list[i],markers[i]]){
    b.setAttribute("aria-pressed",String(i===index));
    b.toggleAttribute("data-live",!!live&&live.levels[i]>0);
    b.style.setProperty("--level",Math.round(100*light(i))+"%");
  }
  $("itd").textContent=measurement?measurement.itdUs+" µs":"—";
  $("ild").textContent=measurement?measurement.ildDb+" dB":"—";
  $("itd-meter").value=Math.abs(measurement?.itdUs||0);$("ild-meter").value=Math.abs(measurement?.ildDb||0);
  chart();invalidate();
}
let live=null, audio=null, cancelled=null, starting=false;
function light(id){
  if(id<0)return 0;
  return live ? live.levels[id] : id===selected ? (playing?.86:.6) : 0;
}
function follow(info,clock){
  let last=-1;
  const tick=()=>{
    if(!playing || !live)return;
    const frame=Math.floor(clock()*20);
    if(frame===last)return;
    last=frame;
    const row=info.peaks[frame]||[];
    live.levels=directions.map((_,i)=>clamp((20*Math.log10((row[i]||0)/32768)+58)/52,0,1));
    const peak=Math.max(...live.levels);
    live.id=peak>0?live.levels.indexOf(peak):-1;
    live.response=live.id<0?null:info.responses?.[live.id]||data;
    update();
  };
  live={levels:[],id:-1};
  const timer=setInterval(tick,40);
  tick();
  return ()=>{clearInterval(timer);live=null;};
}
const decode=text=>Uint8Array.from(atob(text),c=>c.charCodeAt(0));
async function webPlay(info,token){
  const ctx=audio??=new AudioContext({sampleRate:info.rate});
  const raw=info.deflate?await new Response(new Blob([decode(info.deflate)]).stream()
    .pipeThrough(new DecompressionStream("deflate"))).arrayBuffer():decode(info.mono).buffer;
  if(token!==playback)return;
  const pcm=new Int16Array(raw), count=info.deflate?8:1, frames=pcm.length/count;
  const filters=new Float32Array(decode(info.filters).buffer);
  const step=info.rate/20;
  info.peaks=Array.from({length:Math.ceil(frames/step)},()=>Array(8).fill(0));
  const gain=ctx.createGain();
  gain.gain.value=1;
  const limiter=ctx.createDynamicsCompressor();
  limiter.threshold.value=-2;limiter.knee.value=0;limiter.ratio.value=16;
  limiter.attack.value=.002;limiter.release.value=.2;
  gain.connect(limiter);limiter.connect(ctx.destination);
  const sources=[];
  let offset=0;
  try{
    for(let i=0;i<8;i++){
      const size=info.sizes[i], start=offset;
      offset+=size*2;
      if(count===1&&i!==info.channel)continue;
      const sample=ctx.createBuffer(1,frames,info.rate), dst=sample.getChannelData(0);
      let active=false;
      for(let n=0,k=count===1?0:i;n<frames;n++,k+=count){
        const v=pcm[k];
        if(!v)continue;
        active=true;dst[n]=v/32768;
        const row=info.peaks[Math.floor(n/step)];
        row[i]=Math.max(row[i],Math.abs(v));
      }
      if(!active)continue;
      const impulse=ctx.createBuffer(2,size,info.rate);
      for(let ear=0;ear<2;ear++)impulse.copyToChannel(filters.subarray(start+ear*size,start+(ear+1)*size),ear);
      const filter=ctx.createConvolver(), source=ctx.createBufferSource();
      filter.normalize=false;filter.buffer=impulse;source.buffer=sample;
      source.connect(filter);filter.connect(gain);sources.push(source);
    }
    if(!sources.length)throw Error("silent");
    await Promise.race([ctx.resume(),new Promise((_,reject)=>setTimeout(()=>reject(Error("audio")),3000))]);
    if(token!==playback || ctx.state!=="running")throw Error("audio");
    const when=ctx.currentTime+.03;
    const ended=new Promise(resolve=>{sources[0].onended=resolve;cancelled=resolve;});
    for(const node of sources)node.start(when);
    starting=false;showStatus("playing");
    const clear=follow(info,()=>ctx.currentTime-when);
    try{await ended;}finally{clear();}
  }finally{
    gain.disconnect();limiter.disconnect();
    for(const node of sources){try{node.stop();}catch{}node.disconnect();}
  }
}
async function nativePlay(info,token){
  starting=false;showStatus("playing");
  const origin=performance.now();
  const clear=follow(info,()=>(performance.now()-origin)/1000);
  try{
    while(token===playback){
      await new Promise(resolve=>setTimeout(resolve,120));
      if(token!==playback)break;
      const state=JSON.parse(await host.postMessage("progress"));
      if(!state.active){
        if(!state.ok)throw Error("audio");
        break;
      }
    }
  }finally{clear();}
}
let running;
async function stop(){
  if(!playing)return;
  ++playback;
  cancelled?.();
  await running;
  showStatus("stopped");
}
function play(){
  if(playing||pending)return;
  const token=++playback;
  starting=playing=true;update();showStatus("preparing");
  running=(async()=>{
    try{
      const result=await request(window.aosWebAudition?"web-audition":"audition");
      if(!applySystemProfile(result))return;
      if(token!==playback)return;
      if(result.filters)await webPlay(result,token);
      else await nativePlay(result,token);
      if(token===playback)showStatus("done");
    }catch{if(token===playback)showStatus("playError");}
    finally{
      if(token!==playback&&!audio)try{await host.postMessage("stop");}catch{showStatus("stopError");}
      if(audio){const old=audio;audio=null;await old.close().catch(()=>{});}
      cancelled=null;starting=playing=false;update();
    }
  })();
  return running;
}
window.addEventListener("blur",()=>{drag=null;});
let queue=Promise.resolve();
async function loadHead(){
  const {mesh}=await request("head");
  const bytes=Uint8Array.from(atob(mesh),c=>c.charCodeAt(0));
  // 掃描模型兩耳最外側的中點位於 x = -0.016。
  parts[head].vertices=Float32Array.from(new Int16Array(bytes.buffer),(v,i)=>v/16384+(i%6===0?.016:0));
  scene.dataset.head="scan";
  invalidate();
}
function choose(index,autoplay=false){
  const token=++selection;
  queue=queue.then(()=>loadSelection(index,autoplay,token));
}
async function loadSelection(index,autoplay,token){
  if(playing)await stop();
  if(token!==selection)return;
  selected=index;pending=true;data=null;update();
  try{
    const result=await request("measure");
    if(token!==selection)return;
    if(applySystemProfile(result)){data=result;showStatus();}
  }catch{
    if(token!==selection)return;
    showStatus(host?"measureError":"waiting");
  }
  if(token!==selection)return;
  pending=false;update();
  if(autoplay&&data){
    if(signal.value.startsWith("sample-"))signal.value="noise";
    play();
  }
}
for(const [parent,collection,cls] of [[$("speakers"),list,""],[$("labels"),markers,"label"]]){
  directions.forEach(([,short,name],i)=>{
    const b=document.createElement("button");
    b.type="button";b.className=cls;b.textContent=short;b.title=name;b.ariaLabel=name+" "+short;
    b.addEventListener("click",()=>choose(i,Boolean(cls)));
    parent.append(b);collection.push(b);
  });
}
// 先讓控制項完成一幀，再建立模型和 WebGL，讓音訊查詢不必等待頭部掃描資料。
requestAnimationFrame(()=>requestAnimationFrame(()=>{
  buildScene();
  setup();bindScene();invalidate();
  if(host)queue=queue.then(loadHead).catch(()=>{});
}));
for(const button of viewButtons)
  button.addEventListener("click",()=>setView(button.dataset.view));
elevation.onchange=()=>{
  const choice=elevation.value;
  pending=true;update();
  queue=queue.then(async()=>{
    try{
      const reply=JSON.parse(await host.postMessage(JSON.stringify({op:"elevation",degrees:choice})));
      if(reply.elevation!==Number(choice))throw Error("height");
      setElevation(reply.elevation);
      choose(selected);
    }catch{
      elevation.value=String(degrees);
      pending=false;update();status.textContent="無法儲存聲場高度";
    }
  });
};
let previewProfile=profile.value;
profile.onchange=()=>{previewProfile=profile.value;choose(selected);};
route.onchange=()=>{
  if(route.value==="preview")profile.value=previewProfile;
  choose(selected);
};
playButton.onclick=play;stopButton.onclick=stop;
const observer=new ResizeObserver(()=>{invalidate();chart();});
observer.observe(scene.parentElement);
observer.observe(response);
window.addEventListener("agenticos-editor-close",async()=>{await stop();host?.postMessage("close");});
choose(0);
