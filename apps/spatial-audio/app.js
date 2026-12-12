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
const positions = directions.map(([, , ,degrees])=>{
  const angle = (degrees ?? -18)*Math.PI/180;
  const radius = degrees === null ? 1.08 : 1.49;
  return [Math.sin(angle)*radius,degrees === null ? -.65 : .02,Math.cos(angle)*radius];
});

const parts = [];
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
  mesh("lines",-1,add=>{
    arc(add,t=>[.334*Math.cos(t),.17+.51*Math.sin(t),-.044],colors.trim,32,Math.PI);
  });
  positions.forEach((center,id)=>{
    const toward = norm([-center[0],0,-center[2]]);
    const right = cross([0,1,0],toward);
    const local = (x,y,z)=>center.map((v,i)=>v+right[i]*x+toward[i]*z+(i===1?y:0));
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
    for(const name of ["eye","right","up","forward"])gl.uniform3fv(uniforms[name],camera[name]);
    gl.uniform2fv(uniforms.scale,camera.scale);
    parts.forEach((part,i)=>{
      gl.bindBuffer(gl.ARRAY_BUFFER,buffers[i]);
      if(sources[i]!==part.vertices){
        sources[i]=part.vertices;
        gl.bufferData(gl.ARRAY_BUFFER,new Float32Array(part.vertices),gl.STATIC_DRAW);
      }
      gl.vertexAttribPointer(a[0],3,gl.FLOAT,false,24,0);
      gl.vertexAttribPointer(a[1],3,gl.FLOAT,false,24,12);
      gl.uniform1f(uniforms.highlight,part.id===selected ? (playing?.86:.60) : 0);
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
      const count=part.mode==="lines"?2:3;
      for(let i=0;i<part.vertices.length;i+=6*count){
        const points=[];
        for(let j=0;j<count;j++)points.push(project(part.vertices.slice(i+j*6,i+j*6+3),camera,w,h));
        if(points.some(p=>p[2]<.12))continue;
        const color=part.id===selected?[.54,.88,1]:part.vertices.slice(i+3,i+6);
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
    scene.setPointerCapture(e.pointerId);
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
  if(!data)return;
  for(const [ear,color] of Object.entries(responseAxis.ears)){
    ctx.beginPath();
    data[ear].forEach((db,i)=>{if(!i)ctx.moveTo(X(i),Y(db));else ctx.lineTo(X(i),Y(db));});
    ctx.strokeStyle=color;ctx.lineWidth=1.5*r;ctx.stroke();
  }
}
async function request(op){
  const reply=await host.postMessage(JSON.stringify({op,speaker:directions[selected][0],route:route.value,profile:profile.value,signal:signal.value}));
  return JSON.parse(reply);
}
function showStatus(key){status.textContent=statusText[key]??"";}
function applySystemProfile({system_profile:systemProfile}){
  if(systemProfile==="off"||systemProfile==="unsupported"){
    data=null;
    showStatus(systemProfile);
    return false;
  }
  if(systemProfile)profile.value=systemProfile;
  return true;
}
function update(){
  const [,short,name,angle]=directions[selected];
  $("selected").textContent=short+" · "+name;
  $("bearing").textContent=angle===null?"120 Hz 低通":"方位 "+angle+"°";
  dial.toggleAttribute("data-lfe",angle===null);
  dial.style.setProperty("--bearing",`${angle??0}deg`);
  $("playing").hidden=!playing;playButton.disabled=pending||playing;stopButton.disabled=!playing;
  profile.disabled=route.value==="system";
  for(let i=0;i<list.length;i++)for(const b of [list[i],markers[i]])
    b.setAttribute("aria-pressed",String(i===selected));
  $("itd").textContent=data?`${data.itdUs} µs`:"—";
  $("ild").textContent=data?`${data.ildDb} dB`:"—";
  $("itd-meter").value=Math.abs(data?.itdUs||0);$("ild-meter").value=Math.abs(data?.ildDb||0);
  chart();invalidate();
}
async function stop(){
  if(!playing)return;
  ++playback;
  try {await host?.postMessage("stop");showStatus("stopped");}catch{showStatus("stopError");}
  playing=false;update();
}
async function play(){
  if(playing||pending)return;
  const token=++playback;
  playing=true;update();showStatus("playing");
  try{
    const result=await request("play");
    if(token!==playback||!applySystemProfile(result))return;
    if(result.system_profile&&data?.system_profile!==result.system_profile){
      const response=await request("measure");
      if(token!==playback||!applySystemProfile(response))return;
      data=response;
    }
    showStatus("done");
  }
  catch{if(token===playback)showStatus("playError");}
  finally{if(token===playback){playing=false;update();}}
}
let queue=Promise.resolve();
async function loadHead(){
  const {mesh}=await request("head");
  const bytes=Uint8Array.from(atob(mesh),c=>c.charCodeAt(0));
  parts[head].vertices=Float32Array.from(new Int16Array(bytes.buffer),v=>v/16384);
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
