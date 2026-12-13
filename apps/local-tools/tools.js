"use strict";
(()=>{
  const {app,names,groups}=document.body.dataset;
  const lang=Math.max(0,["en","zh","ja","ko"].indexOf(navigator.language.split("-")[0]));
  document.documentElement.lang=["en","zh-TW","ja","ko"][lang];
  const title=JSON.parse(names)[lang], $=s=>document.querySelector(s);
  document.title=$("h1").textContent=title;
  const [copy,clear,invalid,copied,failed,now,swap,source,target,type,entry]=[
    "Copy|Clear|Invalid input|Copied|Copy failed|Now|Swap|From|To|Type|Value",
    "複製|清除|請檢查輸入值|已複製|複製失敗|現在|對調|來源|目標|類別|輸入值",
    "コピー|クリア|入力を確認してください|コピーしました|コピー失敗|現在|入れ替え|変換元|変換先|種類|入力値",
    "복사|지우기|입력 확인|복사됨|복사 실패|현재|교환|원본|대상|유형|입력값"
  ][lang].split("|");
  const bar=$("section"), status=$("#status"), reset=$("#reset"), button=$("#copy");
  const stats=app==="office.text-stats", time=app==="development.timestamp";
  const input=document.createElement(stats?"textarea":"input");
  input.id="input";
  input.setAttribute("aria-label",entry);
  bar.after(input);
  button.textContent=copy;
  reset.textContent=time?now:clear;
  function select(label,items){
    const el=document.createElement("select");
    el.setAttribute("aria-label",label);
    items.forEach(item=>el.add(new Option(item,item)));
    bar.append(el);
    return el;
  }
  let output="";
  function show(labels,values){
    const rows=values.map((v,i)=>{
      const row=document.createElement("div"), key=document.createElement("dt"), value=document.createElement("dd");
      key.textContent=labels[i];
      value.textContent=v;
      row.append(key,value);
      return row;
    });
    $("dl").replaceChildren(...rows);
    output=values.length===1?String(values[0]):rows.map(row=>row.firstChild.textContent+"  "+row.lastChild.textContent).join("\n");
    button.disabled=!output;
  }
  let render;
  if(stats){
    bar.hidden=true;
    input.placeholder=["Paste or type text","貼上或輸入文字","テキストを入力","텍스트 입력"][lang];
    const labels=["Characters|Non-space|Words|Lines|Paragraphs|UTF-8 bytes","字元|不含空白|詞數|行數|段落|UTF-8 位元組","文字数|空白を除く|単語数|行数|段落|UTF-8 バイト","글자|공백 제외|단어|줄|단락|UTF-8 바이트"][lang].split("|");
    $("#hint").textContent=["Unicode code points · Words separated by whitespace","按 Unicode 碼位計數，詞以空白分隔","Unicode コードポイント・空白区切り","유니코드 코드 포인트 · 공백으로 단어 구분"][lang];
    render=()=>{
      const text=input.value;
      let chars=0,visible=0,words=0,lines=0,paragraphs=0,inside=false,blank=true,previous=false;
      for(const c of text){
        chars++;
        if(c==="\n"){lines++;previous=!blank;blank=true;}
        if(/\p{White_Space}/u.test(c)){inside=false;continue;}
        if(blank&&!previous)paragraphs++;
        if(!inside)words++;
        visible++;inside=true;blank=false;
      }
      if(text&&!text.endsWith("\n"))lines++;
      show(labels,[chars,visible,words,lines,paragraphs,new TextEncoder().encode(text).length]);
    };
  }else if(time){
    const labels=["UTC|Unix (s)|Unix (ms)","世界協調時間 UTC|Unix 秒|Unix 毫秒","UTC|Unix 秒|Unix ミリ秒","UTC|Unix 초|Unix 밀리초"][lang].split("|");
    const format=select(source,[labels[1],labels[2],"RFC 3339"]);
    $("#hint").textContent="RFC 3339  ·  2026-01-01T08:00:00+08:00";
    function current(){
      const ms=Date.now();
      input.value=[Math.floor(ms/1000),ms,new Date(ms).toISOString()][format.selectedIndex];
    }
    current();
    render=()=>{
      const raw=input.value.trim(), i=format.selectedIndex;
      const ms=i===2?parseDate(raw):/^[+-]?\d+$/.test(raw)?Number(raw)*(i?1:1000):NaN;
      if(!Number.isSafeInteger(ms)||ms< -62135596800000||ms>253402300799999)throw Error();
      show(labels,[new Date(ms).toISOString(),ms/1000,ms]);
    };
    function parseDate(raw){
      const parts=/^(\d{4}-\d\d-\d\d)[Tt ]([01]\d|2[0-3]):[0-5]\d:[0-5]\d(?:\.\d{1,3}0*)?(?:[Zz]|[+-](?:[01]\d|2[0-3]):[0-5]\d)$/.exec(raw);
      if(!parts||new Date(parts[1]).toISOString().slice(0,10)!==parts[1])return NaN;
      return Date.parse(raw);
    }
    reset.onclick=()=>{current();update();};
  }else{
    const sets=JSON.parse(groups);
    sets.push([["C"],["F"],["K"]]);
    const kinds=["Length|Mass|Volume|Time|Data|Area|Speed|Temperature","長度|質量|體積|時間|資料大小|面積|速度|溫度","長さ|質量|体積|時間|データ量|面積|速度|温度","길이|질량|부피|시간|데이터|면적|속도|온도"][lang].split("|");
    const kind=select(type,kinds), from=select(source,[]), flip=document.createElement("button");
    flip.textContent="⇄";flip.title=swap;flip.setAttribute("aria-label",swap);
    bar.append(flip);
    const to=select(target,[]);
    function units(){
      for(const el of [from,to]){
        el.replaceChildren();
        for(const [unit] of sets[kind.selectedIndex])el.add(new Option(unit,unit));
      }
      to.selectedIndex=1;
    }
    units();kind.onchange=units;
    flip.onclick=()=>{[from.value,to.value]=[to.value,from.value];update();};
    input.value="1";
    render=()=>{
      const n=Number(input.value), group=sets[kind.selectedIndex], a=from.selectedIndex,b=to.selectedIndex;
      if(!/^[+-]?(?:\d+\.?\d*|\.\d+)(?:e[+-]?\d+)?$/i.test(input.value.trim())||!Number.isFinite(n))throw Error();
      let result=n;
      if(a!==b){
        if(group[0][1]!==undefined)result=n*(group[a][1]/group[b][1]);
        else{
          const c=[n,(n-32)/1.8,n-273.15][a];
          result=[c,c*1.8+32,c+273.15][b];
        }
      }
      if(!Number.isFinite(result))throw Error();
      show([to.value],[Number(result.toPrecision(15))]);
    };
  }
  function update(){
    status.textContent="";
    if(!stats&&!input.value.trim())return show([],[]);
    try{render();}catch{show([],[]);status.textContent=invalid;}
  }
  input.oninput=update;bar.onchange=update;
  if(!time)reset.onclick=()=>{input.value="";update();input.focus();};
  button.onclick=async()=>{
    const host=window.webkit?.messageHandlers?.documentEditor;
    try{
      if(host){if(await host.postMessage("clip\n"+output)!=="OK")throw Error();}
      else await navigator.clipboard.writeText(output);
      status.textContent=copied;
    }catch{status.textContent=failed;}
  };
  update();
})();
