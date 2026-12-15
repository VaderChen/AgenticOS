"use strict";
(()=>{
  const lang=navigator.language.split("-")[0];
  const t=({
    en:"Timesheet|Copy table|Elapsed|Breaks|Worked|Date|Start|End|Break (min)|Worked|Remove shift|+ Add shift|Duplicate next day|Earlier end times roll into the next day. Times use the local clock without daylight saving adjustments.|Check the date, times and break.|Overlapping rows|Next day|Copied|Select and copy the table below.|End date",
    zh:"工時計算機|複製表格|班次總長|休息合計|實際工時|日期|開始|結束|休息（分）|工時|刪除班次|＋ 新增班次|複製到隔日|結束早於開始會自動跨日。依鐘面時間計算，不調整日光節約時間。|請檢查日期、起訖時間和休息分鐘。|班次重疊，請檢查列號|隔日|已複製|請選取下方表格並複製。|結束日期",
    ja:"勤務時間計算|表をコピー|拘束時間|休憩合計|実働時間|日付|開始|終了|休憩（分）|実働|勤務を削除|＋ 勤務を追加|翌日に複製|終了が開始より早い場合は翌日扱いです。夏時間の補正は行いません。|日付、開始・終了時刻と休憩を確認してください。|重複している行|翌日|コピーしました|下の表を選択してコピーしてください。|終了日",
    ko:"근무 시간 계산기|표 복사|전체 시간|휴식 합계|근무 시간|날짜|시작|종료|휴식(분)|근무|근무 삭제|＋ 근무 추가|다음 날로 복제|종료가 시작보다 이르면 다음 날로 계산합니다. 일광 절약 시간은 반영하지 않습니다.|날짜, 시간 및 휴식 시간을 확인하세요.|겹치는 행|다음 날|복사됨|아래 표를 선택해 복사하세요.|종료일"
  });
  document.documentElement.lang=Object.hasOwn(t,lang)?lang:"en";
  const words=t[document.documentElement.lang].split("|");
  const $=selector=>document.querySelector(selector);
  const rows=$("#rows"),copy=$("#copy"),status=$("#status"),fallback=$("textarea[readonly]");
  $("h1").textContent=document.title=words[0];
  copy.textContent=words[1];
  document.querySelectorAll("#summary span").forEach((el,i)=>el.textContent=words[i+2]);
  $("#add").textContent=words[11];
  $("#next").textContent=words[12];
  $("main>p").textContent=words[13];
  const period=$("#period"), labels=({
    en:["Report","Shifts","Daily","Weekly","Monthly","Period start","Shifts","By shift start date. Weeks start on Monday."],
    zh:["報表","班次明細","日報","週報","月報","期間起日","班次數","按班次開始日彙總，每週從週一開始。"],
    ja:["レポート","勤務明細","日報","週報","月報","期間開始日","勤務数","勤務開始日で集計します。週は月曜始まりです。"],
    ko:["보고서","근무 내역","일별","주별","월별","시작일","근무 수","근무 시작일 기준이며 주는 월요일에 시작합니다."]
  })[document.documentElement.lang];
  period.setAttribute("aria-label",labels[0]);
  ["shifts","day","week","month"].forEach((v,i)=>period.add(new Option(labels[i+1],v)));
  $("#note").textContent=labels[7];
  period.onchange=update;
  const pad=n=>String(n).padStart(2,"0");
  const duration=n=>Math.floor(n/60)+":"+pad(n%60);
  const now=new Date();
  const today=now.getFullYear()+"-"+pad(now.getMonth()+1)+"-"+pad(now.getDate());
  const tomorrow=date=>new Date(Date.parse(date+"T00:00:00Z")+86400000).toISOString().split("T")[0];
  const minutes=time=>Number(time.slice(0,2))*60+Number(time.slice(3));
  function grouped(list,rest,net){
    const totals=new Map();
    for(const {line:[date,,,,pause],worked} of list){
      let key=date;
      if(period.value==="month")key=date.slice(0,8)+"01";
      if(period.value==="week"){
        const d=new Date(date+"T00:00:00Z");
        d.setUTCDate(d.getUTCDate()-(d.getUTCDay()+6)%7);
        key=d.toISOString().slice(0,10);
      }
      const g=totals.get(key)||{count:0,rest:0,work:0};
      g.count++;g.rest+=pause;g.work+=worked;
      totals.set(key,g);
    }
    const header=[labels[5],labels[6],words[8],words[9]];
    const lines=Array.from(totals,([date,g])=>[date,g.count,g.rest,duration(g.work)]);
    function row(values,tag){
      const tr=document.createElement("tr");
      for(const value of values){
        const cell=document.createElement(tag);
        cell.textContent=value;tr.append(cell);
      }
      return tr;
    }
    $("thead").replaceChildren(row(header,"th"));
    $("tbody").replaceChildren(...lines.map(line=>row(line,"td")));
    $("#groups").hidden=false;
    return [header,...lines,[words[4],list.length,rest,duration(net)]];
  }
  let report="";
  function update(){
    report="";
    $("#groups").hidden=true;
    fallback.hidden=true;
    fallback.value="";
    let gross=0,rest=0,error="";
    const list=[];
    [...rows.children].forEach((row,i)=>{
      const [day,from,to,pause]=row.querySelectorAll("input");
      const start=from.value,end=to.value,date=day.value,b=pause.valueAsNumber;
      const span=(1440+minutes(end)-minutes(start))%1440;
      const valid=[day,from,to,pause].every(el=>el.validity.valid) && span>b && !(date==="9999-12-31" && end<start);
      row.classList.toggle("invalid",!valid);
      row.querySelector("button").disabled=rows.children.length===1;
      row.querySelector("small").textContent=valid && end<start?words[16]:"";
      row.querySelector("output").textContent=valid?duration(span-b):"—";
      if(!valid){error=words[14];return;}
      gross+=span;rest+=b;
      const finish=end<start?tomorrow(date):date;
      list.push({row,i,worked:span-b,begin:date+start,finish:finish+end,line:[date,start,finish,end,b,duration(span-b)]});
    });
    list.sort((a,b)=>a.begin<b.begin?-1:a.begin>b.begin?1:0);
    let last;
    for(const item of list){
      if(last && item.begin<last.finish){
        last.row.classList.add("invalid");
        item.row.classList.add("invalid");
        if(!error)error=words[15]+" "+(last.i+1)+" / "+(item.i+1);
      }
      if(!last || item.finish>last.finish)last=item;
    }
    status.className=error?"error":"";
    status.textContent=error;
    [gross,rest,gross-rest].forEach((n,i)=>document.querySelectorAll("strong")[i].textContent=error?"—":duration(n));
    $("#next").disabled=$("#add").disabled=rows.children.length>=62;
    const date=rows.lastElementChild.querySelector("input");
    if(!date.validity.valid || date.value==="9999-12-31")$("#next").disabled=true;
    copy.disabled=!!error;
    if(!error)report=(period.value==="shifts"?[[5,6,19,7,8,9].map(i=>words[i]),...list.map(item=>item.line),[words[4],"","","",rest,duration(gross-rest)]]:grouped(list,rest,gross-rest)).map(line=>line.join("\t")).join("\n");
  }
  function makeRow(values){
    const row=document.createElement("div");
    row.className="row";
    ["date","time","time","number"].forEach((type,i)=>{
      const label=document.createElement("label"),input=document.createElement("input");
      label.textContent=words[i+5];
      input.type=type;input.required=true;
      if(type==="date"){input.min="0001-01-01";input.max="9999-12-31";}
      if(type==="number"){input.min="0";input.max="1439";}
      input.value=values[i];
      if(type==="time")input.step="60";
      label.append(input);row.append(label);
    });
    const summary=document.createElement("div"),remove=document.createElement("button");
    summary.textContent=words[9];
    summary.append(document.createElement("small"),document.createElement("output"));
    remove.className="remove";remove.textContent="×";remove.title=words[10];remove.setAttribute("aria-label",words[10]);
    remove.onclick=()=>{row.remove();update();};
    row.append(summary,remove);return row;
  }
  function append(values){
    const row=makeRow(values);
    rows.append(row);update();
    if(rows.children.length>1)row.querySelector("input").focus();
  }
  const paste=$("#paste"),box=$("#pasteBox"),data=$("#data"),alert=$("#pasteBox [role=alert]");
  const hints=({
    zh:["貼上班次","從試算表貼上日期、開始、結束、休息分鐘（選填），或貼上班次明細。","取消","取代全部","追加","請檢查貼上的第","筆資料","請保留 1 至 62 筆班次。"],
    en:["Paste shifts","Paste date, start, end and optional break minutes from a spreadsheet, or paste a copied shift table.","Cancel","Replace all","Append","Check pasted row","","Use 1 to 62 shifts."],
    ja:["勤務を貼り付け","表から日付、開始、終了、休憩分（任意）、または勤務明細を貼り付けます。","キャンセル","すべて置換","追加","貼り付けた","行目を確認してください","勤務は1～62件です。"],
    ko:["근무 붙여넣기","스프레드시트에서 날짜, 시작, 종료, 휴식 분(선택) 또는 근무 내역을 붙여넣으세요.","취소","모두 교체","추가","붙여넣은","번째 행을 확인하세요","근무 내역은 1~62개여야 합니다."]
  })[document.documentElement.lang];
  [paste,$("#pasteBox label"),$("#cancel"),$("#replace"),$("#merge")].forEach((el,i)=>el.textContent=hints[i]);
  data.placeholder="2026-12-15\t09:00\t18:00\t60";
  function toggle(open){
    box.hidden=!open;paste.setAttribute("aria-expanded",String(open));
    alert.textContent="";
    if(open)data.focus();else{data.value="";paste.focus();}
  }
  paste.onclick=()=>toggle(box.hidden);
  $("#cancel").onclick=()=>toggle(false);
  box.onkeydown=e=>{if(e.key==="Escape")toggle(false);};
  data.oninput=()=>alert.textContent="";
  function importRows(merge){
    const previous=[...rows.children],added=[];
    const lines=data.value.replace(/^\uFEFF/,"").split(/\r?\n/).map((line,i)=>[line,i+1]).filter(([s])=>s.trim());
    if(!lines.length || lines.length>64){alert.textContent=hints[7];return;}
    for(const [line,n] of lines){
      const fields=line.split("\t").map(x=>x.trim());
      if(n===lines[0][1] && ["日期","Date","date","日付","날짜"].includes(fields[0]))continue;
      if(n===lines.at(-1)[1] && fields.length===6 && ["實際工時","Worked","実働時間","근무 시간"].includes(fields[0]) && fields.slice(1,4).every(x=>!x))break;
      const [day,start,end,rest=""]=fields.length===6?[fields[0],fields[1],fields[3],fields[4]]:fields;
      const invalid=()=>{alert.textContent=hints[5]+" "+n+" "+hints[6];};
      if(![3,4,6].includes(fields.length) || !/^\d{4}-\d{2}-\d{2}$/.test(day) ||
         ![start,end].every(x=>/^\d\d:\d\d$/.test(x)) || !/^\d*$/.test(rest))return invalid();
      const row=makeRow([day,start,end,rest||0]);
      if(![...row.querySelectorAll("input")].every(x=>x.validity.valid) ||
         (1440+minutes(end)-minutes(start))%1440<=Number(rest) || (end<start && day==="9999-12-31") ||
         (fields.length===6 && fields[2]!== (end<start?tomorrow(day):day)))return invalid();
      added.push(row);
    }
    if(!added.length || added.length+(merge?previous.length:0)>62){alert.textContent=hints[7];return;}
    if(merge)rows.append(...added);else rows.replaceChildren(...added);
    update();
    if(copy.disabled){
      alert.textContent=status.textContent;
      rows.replaceChildren(...previous);update();return;
    }
    toggle(false);
  }
  $("#merge").onclick=()=>importRows(true);
  $("#replace").onclick=()=>importRows(false);
  rows.oninput=update;
  $("#add").onclick=()=>append([today,"09:00","18:00",60]);
  $("#next").onclick=()=>{
    const [date,...other]=[...rows.lastElementChild.querySelectorAll("input")].map(el=>el.value);
    append([tomorrow(date),...other]);
  };
  copy.onclick=async()=>{
    const text=report,host=window.webkit?.messageHandlers?.documentEditor;
    if(!text)return;
    try{
      if(host){if(await host.postMessage("clip\n"+text)!=="OK")throw Error();}
      else await navigator.clipboard.writeText(text);
      if(report===text)status.textContent=words[17];
    }catch{
      if(report!==text)return;
      status.textContent=words[18];fallback.hidden=false;fallback.value=text;fallback.select();
    }
  };
  append([today,"09:00","18:00",60]);
})();
