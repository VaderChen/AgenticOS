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
  const weekCopy=$("#weekCopy");
  weekCopy.textContent=({zh:"複製最近 7 天到下週",en:"Repeat last 7 days",ja:"直近7日間を翌週に複製",ko:"최근 7일을 다음 주에 복사"})[document.documentElement.lang];
  $("#next").textContent=words[12];
  $("main>p").textContent=words[13];
  const period=$("#period"), labels=({
    en:["Report","Shifts","Daily","Weekly","Monthly","Period start","Shifts","By shift start date."],
    zh:["報表","班次明細","日報","週報","月報","期間起日","班次數","按班次開始日彙總。"],
    ja:["レポート","勤務明細","日報","週報","月報","期間開始日","勤務数","勤務開始日で集計します。"],
    ko:["보고서","근무 내역","일별","주별","월별","시작일","근무 수","근무 시작일 기준입니다."]
  })[document.documentElement.lang];
  period.setAttribute("aria-label",labels[0]);
  ["shifts","day","week","month"].forEach((v,i)=>period.add(new Option(labels[i+1],v)));
  const [quarter,year]=({
    zh:["季報","年報"],en:["Quarterly","Yearly"],ja:["四半期報","年報"],ko:["분기별","연별"]
  })[document.documentElement.lang];
  period.add(new Option(quarter,"quarter"));
  period.add(new Option(year,"year"));
  const [custom,firstDay,anchorLabel,lengthLabel,invalidPeriod]=({
    en:["Custom cycle","Week starts on","Cycle start","Days per cycle","Check the period start and cycle length (1–31 days)."],
    zh:["自訂週期","每週首日","週期起日","每期天數","請確認期間起日及週期天數（1 至 31 天）。"],
    ja:["カスタム期間","週の開始日","基準日","期間の日数","開始日と日数（1～31日）を確認してください。"],
    ko:["사용자 지정 주기","주 시작 요일","주기 시작일","주기 일수","시작일과 일수(1~31일)를 확인하세요."]
  })[document.documentElement.lang];
  const settings=$("#periodSettings"),weekStart=$("#weekStart"),anchor=$("#cycleStart"),length=$("#cycleDays");
  period.add(new Option(custom,"cycle"));
  const gapLabels=({
    zh:["班間休息","最低間隔","前班結束","下一班開始","間隔","不足","最短","不足次數","加入第二筆班次後即可比較。"],
    en:["Between shifts","Minimum gap","Previous end","Next start","Gap","Shortfall","Shortest","Below minimum","Add a second shift to compare."],
    ja:["勤務間隔","最低間隔","前の勤務終了","次の勤務開始","間隔","不足","最短","不足回数","勤務をもう一件追加してください。"],
    ko:["근무 간 휴식","최소 간격","이전 근무 종료","다음 근무 시작","간격","부족","최단","미달 횟수","비교하려면 근무를 하나 더 추가하세요."]
  })[document.documentElement.lang];
  period.add(new Option(gapLabels[0],"gaps"));
  const streakLabels=({
    zh:["連續出勤","天數","間休天數","最長連續出勤天數","跨午夜的兩天都計出勤，班數只計一次。"],
    en:["Work streaks","Days","Days off before","Longest streak","Overnight shifts count toward both days but only one shift."],
    ja:["連続勤務","日数","直前の休日数","最長連続勤務","夜勤は両日に含め、勤務回数は1回と数えます。"],
    ko:["연속 근무","일수","직전 휴무일","최장 연속 근무","야간 근무는 양일에 포함하고 근무 횟수는 한 번만 셉니다."]
  })[document.documentElement.lang];
  period.add(new Option(streakLabels[0],"streaks"));
  const weekdays=new Intl.DateTimeFormat(document.documentElement.lang,{weekday:"long",timeZone:"UTC"});
  for(let day=1;day<=7;day++)weekStart.add(new Option(weekdays.format(Date.UTC(2024,0,day)),day));
  for(const [input,label] of [[weekStart,firstDay],[anchor,anchorLabel],[length,lengthLabel]]){
    input.previousElementSibling.textContent=label;
    input.oninput=update;
  }
  $("#note").textContent=labels[7];
  const target=$("#target"),balance=$("#balance"),targets=new Map();
  const goal=({
    zh:["每期目標","小時:分鐘（選填）","差額","請輸入有效的目標工時，最多"],
    en:["Target per period","Hours:minutes (optional)","Balance","Enter a valid duration up to"],
    ja:["期間ごとの目標","時間:分（任意）","差分","有効な目標時間を入力してください。上限"],
    ko:["기간별 목표","시간:분 (선택)","차이","목표 시간을 확인하세요. 최대"]
  })[document.documentElement.lang];
  const breakdown=$("#breakdown"),breakdownBox=$("#breakdownBox"),detailLabels=({
    zh:["分列超出與不足","超出目標","未達目標"],
    en:["Separate over and under","Over target","Shortfall"],
    ja:["超過と不足を分ける","目標超過","目標不足"],
    ko:["초과 및 미달 구분","목표 초과","목표 미달"]
  })[document.documentElement.lang];
  breakdownBox.querySelector("span").textContent=detailLabels[0];
  breakdown.onchange=update;
  $("#targetBox label").textContent=goal[0];
  $("#targetHint").textContent=goal[1];
  target.oninput=()=>{targets.set(period.value,target.value);update()};
  const night=$("#nightMode");
  const [beforeLabel,estimate]=({
    zh:["午夜前休息（分）","按比例估算"],
    en:["Break before midnight (min)","Proportional"],
    ja:["午前0時前の休憩（分）","比例配分"],
    ko:["자정 전 휴식(분)","비례 배분"]
  })[document.documentElement.lang];
  const nightLabels=({
    zh:["夜班歸屬","按上班日","按午夜拆分","跨期班次在兩期各計一次，合計只算一班。未填午夜前休息時，按兩段時長比例估算。"],
    en:["Overnight shifts","By start date","Split at midnight","A shift spanning periods counts in each, once overall. Leave the pre-midnight break blank for a proportional estimate."],
    ja:["夜勤の集計","開始日で集計","午前0時で分割","期間をまたぐ勤務は各期間に1回、合計では1回と数えます。空欄の場合、休憩は時間に比例して按分します。"],
    ko:["야간 근무","시작일 기준","자정에 분할","기간을 넘는 근무는 각 기간에 한 번, 합계에서는 한 번만 계산합니다. 빈칸이면 휴식을 시간에 비례해 추정합니다."]
  })[document.documentElement.lang];
  night.setAttribute("aria-label",nightLabels[0]);
  night.add(new Option(nightLabels[1],"start"));
  night.add(new Option(nightLabels[2],"split"));
  night.onchange=update;
  period.onchange=()=>{
    night.hidden=["shifts","gaps"].includes(period.value);
    const cycle=period.value==="cycle";
    settings.hidden=!cycle && period.value!=="week";
    weekStart.parentElement.hidden=cycle;
    length.parentElement.hidden=anchor.parentElement.hidden=!cycle;
    if(cycle && !anchor.value){
      const dates=[...rows.querySelectorAll('input[type="date"]')].map(el=>el.value).filter(Boolean);
      anchor.value=dates.sort()[0] || today;
    }
    $("#targetBox").hidden=period.value==="shifts";
    for(const el of $("#targetBox").children) if(el!==night) el.hidden=period.value==="streaks";
    $("#targetBox label").textContent=period.value==="gaps"?gapLabels[1]:goal[0];
    target.value=targets.get(period.value)||"";
    target.placeholder=({day:"8:00",week:"40:00",month:"160:00",quarter:"480:00",year:"1920:00"})[period.value]||"";
    update();
  };
  const maxShifts=366;
  const pad=n=>String(n).padStart(2,"0");
  const duration=n=>Math.floor(n/60)+":"+pad(n%60);
  const now=new Date();
  const today=now.getFullYear()+"-"+pad(now.getMonth()+1)+"-"+pad(now.getDate());
  const tomorrow=date=>new Date(Date.parse(date+"T00:00:00Z")+86400000).toISOString().split("T")[0];
  const minutes=time=>Number(time.slice(0,2))*60+Number(time.slice(3));
  const signed=n=>(n>0?"+":n<0?"-":"")+duration(Math.abs(n));
  function periodStart(date){
    if(period.value==="year")return date.slice(0,5)+"01-01";
    if(period.value==="quarter"){
      const month=Number(date.slice(5,7));
      return date.slice(0,5)+pad(Math.floor((month-1)/3)*3+1)+"-01";
    }
    if(period.value==="month")return date.slice(0,8)+"01";
    if(period.value!=="week" && period.value!=="cycle")return date;
    const d=new Date(date+"T00:00:00Z");
    let offset;
    if(period.value==="week")offset=(d.getUTCDay()+7-Number(weekStart.value))%7;
    else{
      const days=length.valueAsNumber;
      const n=(d.getTime()-Date.parse(anchor.value+"T00:00:00Z"))/86400000;
      offset=((n%days)+days)%days;
    }
    d.setUTCDate(d.getUTCDate()-offset);
    return d.getUTCFullYear()>0?d.toISOString().slice(0,10):null;
  }
  function grouped(list,rest,net,plan){
    const totals=new Map();
    function add(key,pause,worked,count=1){
      const g=totals.get(key)||{count:0,rest:0,work:0};
      g.count+=count;g.rest+=pause;g.work+=worked;
      totals.set(key,g);
    }
    const split=night.value==="split";
    for(const {line:[date,start,finish,end,pause],worked,early} of list){
      const first=periodStart(date);
      const last=split && date!==finish && end!=="00:00"?periodStart(finish):first;
      if(first===last){
        add(first,pause,worked);
      }else{
        const before=1440-minutes(start);
        const restBefore=early??Math.round(before*pause/(worked+pause));
        add(first,restBefore,before-restBefore);
        add(last,pause-restBefore,worked-before+restBefore,period.value==="streaks"?0:1);
      }
    }
    if(period.value==="streaks")return streaks(totals,list.length,rest,net,split);
    const header=[labels[5],labels[6],words[8],words[9]];
    const lines=Array.from(totals,([date,g])=>[date,g.count,g.rest,duration(g.work)]);
    const total=[words[4],list.length,rest,duration(net)];
    if(plan){
      const planned=plan*lines.length;
      header.push(goal[0],goal[2]);
      for(const line of lines)line.push(duration(plan),signed(totals.get(line[0]).work-plan));
      total.push(duration(planned),signed(net-planned));
      balance.textContent=goal[2]+" "+signed(net-planned);
      breakdownBox.hidden=false;
      if(breakdown.checked){
        let over=0,under=0;
        header.push(...detailLabels.slice(1));
        for(const line of lines){
          const delta=totals.get(line[0]).work-plan;
          const extra=Math.max(0,delta),missing=Math.max(0,-delta);
          over+=extra;under+=missing;
          line.push(duration(extra),duration(missing));
        }
        total.push(duration(over),duration(under));
        breakdownBox.querySelector("output").textContent=detailLabels[1]+" "+duration(over)+" · "+detailLabels[2]+" "+duration(under);
      }
    }
    $("#note").textContent=split?nightLabels[3]:labels[7];
    drawTable(header,lines,(tr,index)=>{
      if(!plan)return;
      const values=lines[index],bar=document.createElement("progress");
      bar.max=plan;bar.value=Math.min(plan,totals.get(values[0]).work);
      bar.setAttribute("aria-label",values[0]+" · "+words[9]+" "+values[3]+" / "+values[4]);
      tr.cells[3].append(bar);
      if(breakdown.checked){
        const work=totals.get(values[0]).work;
        tr.cells[6].className=work>plan?"over":"zero";
        tr.cells[7].className=work<plan?"under":"zero";
      }
    });
    return [header,...lines,total];
  }
  function streaks(totals,count,rest,net,split){
    const runs=[];
    for(const [date,g] of totals){
      const last=runs.at(-1);
      const gap=last?(Date.parse(date)-Date.parse(last.end))/86400000-1:null;
      if(gap!==0)runs.push({start:date,days:0,count:0,rest:0,work:0,gap});
      const run=runs.at(-1);
      run.end=date;run.days++;run.count+=g.count;run.rest+=g.rest;run.work+=g.work;
    }
    const longest=Math.max(...runs.map(r=>r.days));
    const header=[labels[5],words[19],streakLabels[1],labels[6],streakLabels[2],words[8],words[9]];
    const lines=runs.map(r=>[r.start,r.end,r.days,r.count,r.gap??"—",r.rest,duration(r.work)]);
    $("#note").textContent=streakLabels[3]+" · "+longest+"　"+(split?streakLabels[4]:labels[7]);
    drawTable(header,lines,(tr,i)=>{if(runs[i].days===longest)tr.cells[2].style.fontWeight="bold";});
    return [header,...lines,[words[4],"",totals.size,count,"",rest,duration(net)]];
  }
  function gaps(list,minimum){
    const header=gapLabels.slice(2,5),lines=[];
    if(minimum)header.push(gapLabels[1],gapLabels[5]);
    let shortest=Infinity,below=0;
    for(let i=1;i<list.length;i++){
      const [,,finish,end]=list[i-1].line,[date,start]=list[i].line;
      const gap=(Date.parse(date+"T"+start+"Z")-Date.parse(finish+"T"+end+"Z"))/60000;
      shortest=Math.min(shortest,gap);
      const line=[finish+" "+end,date+" "+start,duration(gap)];
      if(minimum){
        if(gap<minimum)below++;
        line.push(duration(minimum),duration(Math.max(0,minimum-gap)));
      }
      lines.push(line);
    }
    $("#note").textContent=lines.length?gapLabels[6]+" "+duration(shortest):gapLabels[8];
    if(minimum && lines.length)balance.textContent=gapLabels[7]+" "+below+" / "+lines.length;
    drawTable(header,lines,(tr,index)=>{
      if(minimum && lines[index][4]!=="0:00")tr.classList.add("shortfall");
    });
    return [header,...lines];
  }
  function drawTable(header,lines,decorate){
    function row(values,tag){
      const tr=document.createElement("tr");
      for(const value of values){
        const cell=document.createElement(tag);
        cell.textContent=value;tr.append(cell);
      }
      return tr;
    }
    $("thead").replaceChildren(row(header,"th"));
    $("tbody").replaceChildren(...lines.map((line,i)=>{const tr=row(line,"td");decorate(tr,i);return tr}));
    $("#groups").hidden=false;
  }
  const format=$("#format");
  format.setAttribute("aria-label",({zh:"複製格式",en:"Copy format",ja:"コピー形式",ko:"복사 형식"})[document.documentElement.lang]);
  format.onchange=()=>update();
  function csvField(value){
    const s=String(value??"");
    return /[,"\r\n]/.test(s)?'"'+s.replaceAll('"','""')+'"':s;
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
      const [day,from,to,pause,part]=row.querySelectorAll("input");
      const start=from.value,end=to.value,date=day.value,b=pause.valueAsNumber;
      const span=(1440+minutes(end)-minutes(start))%1440;
      const overnight=end && end<start && end!=="00:00";
      const early=part.value===""?null:part.valueAsNumber;
      part.parentElement.hidden=!(overnight && b>0) && early===null && !part.validity.badInput;
      part.min=String(Math.max(0,b-minutes(end))||0);
      part.max=String(Math.min(b,1440-minutes(start))||0);
      const valid=(early===null || overnight) && [day,from,to,pause,part].every(el=>el.validity.valid) && span>b && !(date==="9999-12-31" && end<start);
      row.classList.toggle("invalid",!valid);
      row.querySelector("button").disabled=rows.children.length===1;
      row.querySelector("small").textContent=valid && end<start?words[16]:"";
      row.querySelector("output").textContent=valid?duration(span-b):"—";
      if(!valid){error=words[14];return;}
      gross+=span;rest+=b;
      const finish=end<start?tomorrow(date):date;
      list.push({row,i,early,worked:span-b,begin:date+start,finish:finish+end,line:[date,start,finish,end,b,duration(span-b)]});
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
    $("#next").disabled=$("#add").disabled=rows.children.length>=maxShifts;
    const date=rows.lastElementChild.querySelector("input");
    if(!date.validity.valid || date.value==="9999-12-31")$("#next").disabled=true;
    weekCopy.disabled=!!error || !list.length || rows.children.length>=maxShifts;
    weekCopy.onclick=()=>{
      const last=list[list.length-1], latest=Date.parse(last.line[0]);
      const copies=list.filter(item=>latest-Date.parse(item.line[0])<7*86400000);
      if(list.length+copies.length>maxShifts || last.line[2]>"9999-12-24"){
        status.className="error";
        status.textContent=({zh:"複製後超過 366 筆或日期範圍。",en:"Copy exceeds 366 shifts or date range.",ja:"複製後に366件または日付範囲を超えます。",ko:"복사 시 366개 또는 날짜 범위를 초과합니다."})[document.documentElement.lang];
        return;
      }
      const batch=copies.map(({row})=>{
        const [day,...rest]=[...row.querySelectorAll("input")].map(el=>el.value);
        return makeRow([new Date(Date.parse(day)+7*86400000).toISOString().slice(0,10),...rest]);
      });
      const first=batch[0].querySelectorAll("input");
      if(first[0].value+first[1].value<last.finish){
        status.className="error";
        status.textContent=words[15]+" "+(last.i+1)+" / "+(list.length+1);
        return;
      }
      rows.append(...batch);update();first[0].focus();
    };
    balance.textContent="";
    breakdownBox.hidden=true;breakdownBox.querySelector("output").textContent="";
    const cycle=period.value==="cycle";
    const invalidCycle=cycle && !(anchor.validity.valid && length.validity.valid);
    if(!error && (invalidCycle || !periodStart(list[0].line[0]))){
      status.className="error";
      status.textContent=error=invalidPeriod;
    }
    const value=target.value.trim(),limit=({gaps:10080,day:1440,week:10080,month:44640,quarter:92*1440,year:366*1440,cycle:invalidCycle?0:1440*length.valueAsNumber})[period.value];
    const plan=/^[0-9]{1,4}:[0-5][0-9]$/.test(value)?Number(value.split(":")[0])*60+Number(value.slice(-2)):0;
    const bad=!!(limit && value && (!plan || plan>limit));
    target.setAttribute("aria-invalid",String(bad));
    if(bad&&!error){
      status.className="error";
      status.textContent=error=goal[3]+" "+duration(limit);
    }
    copy.disabled=!!error;
    if(error)return;
    let table;
    if(period.value==="shifts"){
      const exact=list.some(item=>item.early!==null);
      const detail=(line,extra)=>exact?[...line,extra]:line;
      table=[detail([5,6,19,7,8,9].map(i=>words[i]),beforeLabel),
        ...list.map(item=>detail(item.line,item.early)),
        detail([words[4],"","","",rest,duration(gross-rest)],"")];
    }else table=period.value==="gaps"?gaps(list,plan):grouped(list,rest,gross-rest,plan);
    report=table.map(line=>format.value==="CSV"?line.map(csvField).join(","):line.join("\t")).join("\n");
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
    const extra=document.createElement("label"),part=document.createElement("input");
    extra.className="earlyBreak";extra.textContent=beforeLabel;
    part.type="number";part.placeholder=estimate;part.value=values[4]??"";
    extra.append(part);
    row.append(summary,remove,extra);return row;
  }
  function append(values){
    const row=makeRow(values);
    rows.append(row);update();
    if(rows.children.length>1)row.querySelector("input").focus();
  }
  const paste=$("#paste"),box=$("#pasteBox"),data=$("#data"),alert=$("#pasteBox [role=alert]");
  const hints=({
    zh:["貼上班次","從試算表貼上日期、開始、結束、休息分鐘（選填），或貼上班次明細。","取消","取代全部","追加","請檢查貼上的第","筆資料","請保留 1 至 366 筆班次。"],
    en:["Paste shifts","Paste date, start, end and optional break minutes from a spreadsheet, or paste a copied shift table.","Cancel","Replace all","Append","Check pasted row","","Use 1 to 366 shifts."],
    ja:["勤務を貼り付け","表から日付、開始、終了、休憩分（任意）、または勤務明細を貼り付けます。","キャンセル","すべて置換","追加","貼り付けた","行目を確認してください","勤務は1～366件です。"],
    ko:["근무 붙여넣기","스프레드시트에서 날짜, 시작, 종료, 휴식 분(선택) 또는 근무 내역을 붙여넣으세요.","취소","모두 교체","추가","붙여넣은","번째 행을 확인하세요","근무 내역은 1~366개여야 합니다."]
  })[document.documentElement.lang];
  [paste,$("#pasteBox label"),$("#cancel"),$("#replace"),$("#merge")].forEach((el,i)=>el.textContent=hints[i]);
  $("#pasteBox label").textContent+=" (TSV / CSV)";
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
  // 單行 CSV，支援雙引號欄位、逗號、連續兩個雙引號及末尾空欄。
  function csvFields(line){
    if(line.includes("\t"))return null;
    const cells=[],field=/(?:"((?:[^"]|"")*)"|([^",]*))(,|$)/y;
    for(;;){
      const match=field.exec(line);
      if(!match || cells.length===7)return null;
      cells.push((match[2]??match[1].replaceAll('""','"')).trim());
      if(!match[3])return cells;
    }
  }
  function importRows(merge){
    const previous=[...rows.children],added=[];
    const lines=data.value.replace(/^\uFEFF/,"").split(/\r?\n/).map((line,i)=>[line,i+1]).filter(([s])=>s.trim());
    if(!lines.length || lines.length>maxShifts+2){alert.textContent=hints[7];return;}
    const csv=!lines[0][0].includes("\t")&&lines[0][0].includes(",");
    for(const [line,n] of lines){
      const fields=csv?csvFields(line):line.split("\t").map(x=>x.trim());
      if(!fields){alert.textContent=hints[5]+" "+n+" "+hints[6];return;}
      if(n===lines[0][1] && ["日期","Date","date","日付","날짜"].includes(fields[0]))continue;
      const early=[5,7].includes(fields.length)?fields.pop():"";
      if(!early && n===lines.at(-1)[1] && fields.length===6 && ["實際工時","Worked","実働時間","근무 시간"].includes(fields[0]) && fields.slice(1,4).every(x=>!x))break;
      const [day,start,end,rest=""]=fields.length===6?[fields[0],fields[1],fields[3],fields[4]]:fields;
      const invalid=()=>{alert.textContent=hints[5]+" "+n+" "+hints[6];};
      if(![3,4,6].includes(fields.length) || !/^\d{4}-\d{2}-\d{2}$/.test(day) ||
         ![start,end].every(x=>/^\d\d:\d\d$/.test(x)) || !/^\d*$/.test(rest) || !/^\d*$/.test(early) || early.length>0 && Number(early)>1439)return invalid();
      const row=makeRow([day,start,end,rest||0,early]);
      if(![...row.querySelectorAll("input")].every(x=>x.validity.valid) ||
         (1440+minutes(end)-minutes(start))%1440<=Number(rest) || (end<start && day==="9999-12-31") ||
         (fields.length===6 && fields[2]!== (end<start?tomorrow(day):day)))return invalid();
      added.push(row);
    }
    if(!added.length || added.length+(merge?previous.length:0)>maxShifts){alert.textContent=hints[7];return;}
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
