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
  let render,transferMode,resetTransfer;
  if(stats){
    const modes=[
      "Summary|Character frequency|Word frequency|Line frequency|Total|Distinct|Top 10",
      "摘要|字元頻率|詞頻|整行頻率|總數|相異項目|前 10 名",
      "概要|文字の出現頻度|単語の出現頻度|行の出現頻度|総数|種類|上位 10 件",
      "요약|문자 빈도|단어 빈도|줄 빈도|전체|고유 항목|상위 10개"
    ][lang].split("|");
    const actions=[
      "Natural sort ↑|Natural sort ↓|Remove duplicates|Repeated lines only|Reverse lines|Trim lines|Remove blank lines|Result|Use result",
      "自然排序 ↑|自然排序 ↓|移除重複行|只列重複行|反轉行序|移除行首尾空白|移除空白行|結果|套用結果",
      "自然順に並べ替え ↑|自然順に並べ替え ↓|重複行を削除|重複行のみ|行を逆順に|各行の前後の空白を削除|空行を削除|結果|結果を適用",
      "자연 정렬 ↑|자연 정렬 ↓|중복 줄 제거|중복 줄만 보기|줄 순서 뒤집기|각 줄 양끝 공백 제거|빈 줄 제거|결과|결과 적용"
    ][lang].split("|");
    const preview=document.createElement("textarea"), apply=document.createElement("button");
    preview.readOnly=true;
    preview.style.marginTop="1em";
    preview.setAttribute("aria-label",actions[7]);
    input.after(preview);
    apply.textContent=actions[8];
    apply.onclick=()=>{
      input.select();
      input.setRangeText(output,0,input.value.length,"end");
      update();
      input.focus();
    };
    function natural(a,b){
      let i=0,j=0;
      while(i<a.length && j<b.length){
        const x=a.codePointAt(i), y=b.codePointAt(j);
        if(x>=48 && x<=57 && y>=48 && y<=57){
          const start=i, other=j;
          while(i<a.length && a.charCodeAt(i)>=48 && a.charCodeAt(i)<=57)i++;
          while(j<b.length && b.charCodeAt(j)>=48 && b.charCodeAt(j)<=57)j++;
          const l=a.slice(start,i).replace(/^0+/,""), r=b.slice(other,j).replace(/^0+/,"");
          if(l!==r)return l.length-r.length || (l<r?-1:1);
        }else{
          if(x!==y)return x-y;
          i+=x>65535?2:1;
          j+=y>65535?2:1;
        }
      }
      return (a.length-i)-(b.length-j);
    }
    function arrange(text,op){
      const end=text.endsWith("\n");
      let rows=text?text.split("\n"):[];
      if(end)rows.pop();
      const count=rows.length;
      if(op<2)rows.sort((a,b)=>op?natural(b,a):natural(a,b));
      else if(op===2 || op===3){
        const seen=new Map();
        for(const row of rows)seen.set(row,seen.has(row));
        rows=Array.from(seen.keys()).filter(row=>op===2 || seen.get(row));
      }else if(op===4)rows.reverse();
      else if(op===5)rows=rows.map(row=>{
        let left=0,right=row.length;
        while(left<right && /\p{White_Space}/u.test(row[left]))left++;
        while(right>left && /\p{White_Space}/u.test(row[right-1]))right--;
        return row.slice(left,right);
      });
      else rows=rows.filter(row=>/\P{White_Space}/u.test(row));
      summary.textContent=labels[3]+" "+count+" → "+rows.length;
      output=preview.value=rows.join("\n")+(rows.length && (end || rows.at(-1)==="")?"\n":"");
      apply.disabled=output===text || !rows.length;
      button.disabled=!output;
      $("#hint").textContent=actions[7]+" · "+actions[op];
    }
    const mode=select(type,modes.slice(0,4).concat(actions.slice(0,7))), summary=document.createElement("span");
    summary.id="summary";
    bar.append(summary,apply);
    function frequency(text,index){
      const counts=new Map();
      let total=0;
      function add(key){
        counts.set(key,(counts.get(key)||0)+1);
        total++;
      }
      if(index===1){
        for(const c of text)if(!/\p{White_Space}/u.test(c))add(c);
      }else if(index===2){
        for(const [word] of text.matchAll(/\P{White_Space}+/gu))add(word);
      }else{
        for(const line of text.split(/[\r\n]/)){
          let start=0,end=line.length;
          while(start<end&&/\p{White_Space}/u.test(line[start]))start++;
          while(end>start&&/\p{White_Space}/u.test(line[end-1]))end--;
          if(start<end)add(line.slice(start,end));
        }
      }
      // 同次數保留首次出現順序，僅保存前十名的排序結果。
      const top=[];
      for(const pair of counts){
        if(top.length===10&&top[9][1]>=pair[1])continue;
        const i=top.findIndex(row=>row[1]<pair[1]);
        top.splice(i<0?top.length:i,0,pair);
        if(top.length>10)top.pop();
      }
      summary.textContent=modes[4]+" "+total+" · "+modes[5]+" "+counts.size+(counts.size>10?" · "+modes[6]:"");
      const names=top.map(([key])=>{
        let n=0,preview="";
        for(const c of key){
          if(n++===80)return preview+"…";
          preview+=c;
        }
        return preview;
      });
      show(names,top.map(row=>row[1]));
      $("dl").childNodes.forEach((row,i)=>{
        row.style.setProperty("--share",100*top[i][1]/top[0][1]+"%");
        row.firstChild.dir="auto";
        row.firstChild.title=top[i][0];
      });
      if(top.length)output=modes[index]+" · "+summary.textContent+"\n"+output;
    }
    input.placeholder=["Paste or type text","貼上或輸入文字","テキストを入力","텍스트 입력"][lang];
    const labels=["Characters|Non-space|Words|Lines|Paragraphs|UTF-8 bytes","字元|不含空白|詞數|行數|段落|UTF-8 位元組","文字数|空白を除く|単語数|行数|段落|UTF-8 バイト","글자|공백 제외|단어|줄|단락|UTF-8 바이트"][lang].split("|");
    const baseHint=["Unicode code points · Words separated by whitespace","按 Unicode 碼位計數，詞以空白分隔","Unicode コードポイント・空白区切り","유니코드 코드 포인트 · 공백으로 단어 구분"][lang];
    render=()=>{
      const text=input.value, index=mode.selectedIndex;
      $("dl").classList.toggle("ranking",index!==0);
      $("#hint").textContent=index===3?[
        "Blank lines and surrounding whitespace are ignored",
        "略過空白行並移除每行首尾空白",
        "空行と行頭・行末の空白を除く",
        "빈 줄과 줄 양쪽 공백 제외"
      ][lang]:baseHint;
      summary.textContent="";
      preview.hidden=apply.hidden=index<4;
      $("dl").hidden=index>=4;
      if(index>=4){
        $("dl").replaceChildren();
        return arrange(text,index-4);
      }
      preview.value="";
      if(index)return frequency(text,index);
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
    const labels=[
      "UTC|Unix (s)|Unix (ms)|ISO week date|Ordinal date|Unix (µs)|Unix (ns)",
      "世界協調時間 UTC|Unix 秒|Unix 毫秒|ISO 週日期|年序日|Unix 微秒|Unix 奈秒",
      "UTC|Unix 秒|Unix ミリ秒|ISO 週日付|年間通算日|Unix マイクロ秒|Unix ナノ秒",
      "UTC|Unix 초|Unix 밀리초|ISO 주차 날짜|연중 일자|Unix 마이크로초|Unix 나노초"
    ][lang].split("|");
    const format=select(source,[labels[1],labels[2],"RFC 3339",labels[3],labels[4],labels[5],labels[6]]);
    const zone=document.createElement("select");
    zone.id="zone";
    zone.setAttribute("aria-label",["Time zone","時區","タイムゾーン","시간대"][lang]);
    zone.add(new Option(["UTC only","僅顯示 UTC","UTC のみ","UTC만 표시"][lang],""));
    const local=Intl.DateTimeFormat().resolvedOptions().timeZone;
    if(local)zone.add(new Option(["System","系統","システム","시스템"][lang]+" · "+local,local));
    for(const [id,city] of JSON.parse(groups)){
      zone.add(new Option(city[lang]+" · "+id,id));
    }
    bar.append(zone);
    let formatter;
    zone.onchange=()=>{formatter=null};
    function zoned(ms,utc){
      formatter??=new Intl.DateTimeFormat("en-US",{
        timeZone:zone.value,year:"numeric",month:"2-digit",day:"2-digit",era:"short",
        hour:"2-digit",minute:"2-digit",second:"2-digit",hourCycle:"h23"
      });
      const p=Object.fromEntries(formatter.formatToParts(ms).map(x=>[x.type,x.value]));
      if(p.era!=="AD"||Number(p.year)>9999)throw Error();
      const wall=p.year.padStart(4,"0")+"-"+p.month+"-"+p.day+"T"+p.hour+":"+p.minute+":"+p.second;
      const seconds=Date.parse(wall+"Z")/1000-Math.floor(ms/1000);
      if(!Number.isFinite(seconds))throw Error();
      const n=Math.abs(seconds),pad=x=>String(x).padStart(2,"0");
      return wall+utc.slice(19,-1)+(seconds<0?"-":"+")+pad(Math.floor(n/3600))+":"+pad(Math.floor(n/60)%60)+(n%60?":"+pad(n%60):"");
    }
    const day=86400000;
    const weekday=ms=>new Date(ms).getUTCDay()||7;
    const yearStart=year=>Date.parse(year+"-01-01T00:00:00Z");
    function weekStart(year){
      const jan4=yearStart(year)+3*day;
      return jan4-(weekday(jan4)-1)*day;
    }
    function calendar(ms){
      const midnight=Math.floor(ms/day)*day, dow=weekday(midnight);
      const year=new Date(ms).toISOString().slice(0,4);
      // 當週星期四所在的年份決定 ISO 週年。
      const weekYear=new Date(midnight+(4-dow)*day).toISOString().slice(0,4);
      const week=1+Math.floor((midnight-weekStart(weekYear))/(7*day));
      const ordinal=1+(midnight-yearStart(year))/day;
      return [weekYear+"-W"+String(week).padStart(2,"0")+"-"+dow,year+"-"+String(ordinal).padStart(3,"0")];
    }
    function parseCalendar(raw,i){
      const match=(i===3?/^(\d{4})-W(\d\d)-([1-7])$/:/^(\d{4})-(\d{3})$/).exec(raw);
      if(!match||match[1]==="0000")throw Error();
      const [,year,n,dow]=match;
      return i===3?weekStart(year)+((n-1)*7+Number(dow)-1)*day:yearStart(year)+(n-1)*day;
    }
    function current(){
      const ms=Date.now();
      input.value=[Math.floor(ms/1000),ms,new Date(ms).toISOString(),...calendar(ms),
        BigInt(ms)*1000n,BigInt(ms)*1000000n][format.selectedIndex];
    }
    function decimal(ns,digits){
      const s=String(ns<0n?-ns:ns).padStart(digits+1,"0");
      return (ns<0n?"-":"")+s.slice(0,-digits)+("."+s.slice(-digits)).replace(/\.?0+$/,"");
    }
    function parseDate(raw){
      const parts=/^(\d{4}-\d\d-\d\d)[Tt ]((?:[01]\d|2[0-3]):[0-5]\d:[0-5]\d)(?:\.(\d{1,9})0*)?([Zz]|[+-](?:[01]\d|2[0-3]):[0-5]\d)$/.exec(raw);
      if(!parts||new Date(parts[1]).toISOString().slice(0,10)!==parts[1])throw Error();
      const ms=Date.parse(parts[1]+"T"+parts[2]+parts[4].toUpperCase());
      return BigInt(ms)*1000000n+BigInt((parts[3]||"").padEnd(9,"0"));
    }
    current();
    render=()=>{
      const raw=input.value.trim(), i=format.selectedIndex;
      const dateOnly=i===3||i===4;
      let ns;
      if(dateOnly)ns=BigInt(parseCalendar(raw,i))*1000000n;
      else if(i===2)ns=parseDate(raw);
      else{
        if(!/^[+-]?\d+$/.test(raw))throw Error();
        const digits=raw.replace(/^[+-]?0*/,"");
        if(digits.length>21)throw Error();
        ns=BigInt(digits||"0")*(raw[0]==="-"?-1n:1n)*[1000000000n,1000000n,null,null,null,1000n,1n][i];
      }
      // 1970 年以前也要取前一個完整毫秒，再拼回剩餘的奈秒。
      const tail=(ns%1000000n+1000000n)%1000000n;
      const ms=Number((ns-tail)/1000000n);
      if(ms< -62135596800000||ms>253402300799999)throw Error();
      const dates=calendar(ms),utc=new Date(ms).toISOString();
      if(dateOnly&&dates[i-3]!==raw)throw Error();
      const precise=i>=5||tail;
      const keys=precise?[0,1,2,5,6,3,4].map(index=>labels[index]):labels.slice();
      const values=precise?[utc.slice(0,-1)+String(tail).padStart(6,"0")+"Z",
          decimal(ns,9),decimal(ns,6),decimal(ns,3),String(ns),...dates]:[utc,ms/1000,ms,...dates];
      if(zone.value){
        keys.splice(1,0,zone.value);
        values.splice(1,0,zoned(ms,values[0]));
      }
      show(keys,values);
    };
    function hint(){
      const i=format.selectedIndex;
      $("#hint").textContent=["Unix · 1767225600","Unix · 1767225600000",
        "RFC 3339 · 2026-01-01T08:00:00.123456789+08:00",labels[3]+" · 2020-W53-5 · 00:00 UTC",
        labels[4]+" · 2021-001 · 00:00 UTC","Unix · 1767225600123456 µs","Unix · 1767225600123456789 ns"][i];
    }
    format.onchange=hint;
    hint();
    reset.onclick=()=>{current();update();};
  }else{
    const sets=JSON.parse(groups);
    sets.splice(7,0,[["C"],["F"],["K"]]);
    const kinds=["Length|Mass|Volume|Time|Data|Area|Speed|Temperature|Data rate|Frequency|Power|Energy|Pressure|Angle|Fuel economy|EV efficiency","長度|質量|體積|時間|資料大小|面積|速度|溫度|傳輸速率|頻率|功率|能量|壓力|角度|油耗|電耗","長さ|質量|体積|時間|データ量|面積|速度|温度|転送速度|周波数|電力|エネルギー|圧力|角度|燃費|電費","길이|질량|부피|시간|데이터|면적|속도|온도|전송 속도|주파수|전력|에너지|압력|각도|연비|전비"][lang].split("|");
    const kind=select(type,kinds), from=select(source,[]), flip=document.createElement("button");
    flip.textContent="⇄";flip.title=swap;flip.setAttribute("aria-label",swap);
    bar.append(flip);
    const to=select(target,[]), all=document.createElement("button");
    all.id="all-units";
    all.textContent=["All units","全部單位","すべての単位","모든 단위"][lang];
    all.setAttribute("aria-pressed","false");
    all.onclick=()=>{
      const enabled=!to.disabled;
      to.disabled=flip.disabled=enabled;
      all.setAttribute("aria-pressed",String(enabled));
      all.style.background=enabled?"var(--accent)":"";
      all.style.color=enabled?"white":"";
      update();
    };
    bar.append(all);
    const [estimate,solve,size,rate,duration,efficiency,effective,note]=[
      "Transfer estimate|Calculate|File size|Link speed|Duration|Bandwidth available (%)|Effective speed|Fixed speed estimate, not a network test.",
      "傳輸估算|推算項目|檔案大小|標稱速率|傳輸時間|可用頻寬比例 (%)|實際可用速率|依固定速率估算，未測量網路。",
      "転送の見積もり|計算対象|ファイルサイズ|回線速度|転送時間|利用可能な帯域幅 (%)|実効速度|固定速度での見積もりです。通信速度は測定しません。",
      "전송 예상|계산 항목|파일 크기|회선 속도|전송 시간|가용 대역폭 (%)|유효 속도|고정 속도 기준이며 네트워크를 측정하지 않습니다."
    ][lang].split("|");
    kind.add(new Option(estimate,"transfer"));
    const panel=document.createElement("div");
    panel.id="transfer";panel.hidden=true;
    input.after(panel);
    function field(name,control){
      const row=document.createElement("section"),label=document.createElement("label");
      label.htmlFor=control.id;label.textContent=name;
      label.style.flex="1 0 100%";
      control.style.flex="1 1 6em";control.style.minWidth="0";
      row.append(label,control);panel.append(row);
      return row;
    }
    const values=[size,rate,duration,efficiency];
    const solveFor=document.createElement("select");
    solveFor.id="solve-for";
    for(const i of [2,1,0])solveFor.add(new Option(values[i],String(i)));
    field(solve,solveFor);
    const scales=["B","bps","s"].map(base=>sets.find(group=>group.some(([id])=>id===base)));
    const fields=values.map((name,i)=>{
      const entry=document.createElement("input");
      entry.inputMode="decimal";entry.id=["transfer-size","transfer-rate","transfer-time","transfer-percent"][i];
      entry.value=["1","100","60","100"][i];
      const row=field(name,entry);
      if(i===3)return {entry};
      const unit=document.createElement("select");
      unit.id=entry.id+"-unit";unit.setAttribute("aria-label",name+" · "+type);
      for(const [id] of scales[i])unit.add(new Option(id,id));
      unit.value=["GiB","Mbps","s"][i];
      row.append(unit);
      return {entry,unit};
    });
    function selectUnknown(){
      fields.forEach(({entry},i)=>entry.disabled=i===Number(solveFor.value));
    }
    selectUnknown();solveFor.onchange=selectUnknown;
    panel.oninput=event=>{if(event.target.tagName==="INPUT")update();};
    panel.onchange=event=>{if(event.target.tagName==="SELECT")update();};
    function transfer(){
      const missing=Number(solveFor.value);
      const factors=fields.slice(0,3).map(({unit},i)=>scales[i][unit.selectedIndex][1]);
      const data=fields.map(({entry},i)=>{
        if(i===missing)return 0;
        const raw=entry.value.trim(),n=Number(raw);
        if(!/^\+?(?:\d+\.?\d*|\.\d+)(?:e[+-]?\d+)?$/i.test(raw)||!Number.isFinite(n)||n<=0)throw Error();
        return n*(factors[i]??1);
      });
      const fraction=data[3]/100;
      if(fraction>1)throw Error();
      if(missing===0)data[0]=data[1]*fraction*data[2]/8;
      if(missing===1)data[1]=data[0]*8/data[2]/fraction;
      if(missing===2)data[2]=data[0]*8/(data[1]*fraction);
      const speed=data[1]*fraction;
      const result=data[missing]/factors[missing];
      if(![...data,data[0]*8,speed,result].every(x=>x>0&&Number.isFinite(x)))throw Error();
      const format=n=>Number(n.toPrecision(15));
      fields[missing].entry.value=String(format(result));
      const seconds=Math.ceil(data[2]),pad=n=>String(n).padStart(2,"0");
      const clock=Number.isSafeInteger(seconds)?
        [Math.floor(seconds/3600),Math.floor(seconds/60)%60,seconds%60].map(pad).join(":"):format(data[2])+" s";
      show([values[missing],effective,duration+" ≈"],
        [format(result)+" "+fields[missing].unit.value,format(speed/8e6)+" MB/s",clock]);
    }
    function showTransfer(active){
      panel.hidden=!active;
      for(const control of [from,to,flip,all,input])control.hidden=active;
      $("#hint").textContent=active?note:"";
    }
    transferMode=()=>kind.value==="transfer";
    resetTransfer=()=>{
      fields.forEach(({entry},i)=>entry.value=i===3?"100":"");
      fields.find(({entry})=>!entry.disabled).entry.focus();
      update();
    };
    const measures={
      tsp5:["Teaspoon","茶匙","小さじ","작은술"],
      tbsp15:["Tablespoon","大匙","大さじ","큰술"],
      cup180:["Rice cup","量米杯","米用カップ","쌀 계량컵"],
      cupUS:["US cup","美制杯","米国カップ","미국 컵"],
      flozUS:["US fl oz","美制液量盎司","米液量オンス","미국 액량 온스"]
    };
    function volumeName(unit){
      const name=measures[unit]?.[lang] || ["Cup","量杯","カップ","계량컵"][lang];
      const ml=unit.match(/^(?:cup|tsp|tbsp)([0-9]+)$/);
      return ml ? name+" · "+ml[1]+" mL" : measures[unit]?.[lang] || unit;
    }
    function units(){
      showTransfer(transferMode());
      if(transferMode())return;
      for(const el of [from,to]){
        el.replaceChildren();
        for(const [unit] of sets[kind.selectedIndex])el.add(new Option(volumeName(unit),unit));
      }
      to.selectedIndex=1;
    }
    units();kind.onchange=units;
    flip.onclick=()=>{[from.value,to.value]=[to.value,from.value];update();};
    input.value="1";
    render=()=>{
      if(transferMode()){
        fields[Number(solveFor.value)].entry.value="";
        return transfer();
      }
      const n=Number(input.value), group=sets[kind.selectedIndex], a=from.selectedIndex,b=to.selectedIndex;
      if(!/^[+-]?(?:\d+\.?\d*|\.\d+)(?:e[+-]?\d+)?$/i.test(input.value.trim())||!Number.isFinite(n))throw Error();
      if(group[0][2]!==undefined&&n<0)throw Error();
      function convert(b){
        let result=n;
        if(a!==b){
          if(group[0][2]!==undefined){
            const [,x,inv]=group[a], [,y,targetInv]=group[b];
            const ratio=targetInv ? y/x : x/y;
            result=inv===targetInv ? n*ratio : ratio/n;
          }else if(group[0][1]!==undefined)result=n*(group[a][1]/group[b][1]);
          else{
            const c=[n,(n-32)/1.8,n-273.15][a];
            result=[c,c*1.8+32,c+273.15][b];
          }
        }
        return result;
      }
      if(to.disabled){
        const values=group.map((_,i)=>convert(i));
        return show(group.map(([unit])=>volumeName(unit)),values.map(v=>Number.isFinite(v)?Number(v.toPrecision(15)):"—"));
      }
      const result=convert(b);
      if(!Number.isFinite(result))throw Error();
      show([volumeName(to.value)],[Number(result.toPrecision(15))]);
    };
  }
  function update(){
    status.textContent="";
    if(!stats&&!transferMode?.()&&!input.value.trim())return show([],[]);
    try{render();}catch{show([],[]);status.textContent=invalid;}
  }
  input.oninput=update;bar.onchange=update;
  if(!time)reset.onclick=()=>{if(transferMode?.())return resetTransfer();input.value="";update();input.focus();};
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
