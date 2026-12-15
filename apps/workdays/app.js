"use strict";
(()=>{
  const translations={
    zh:"工作日計算機|區間統計|推算到期日|起始日|結束日|增減工作日（±10000）|每週休息日|額外放假|補班|用逗號或換行分隔日期。未預設國定假日。|點日期切換休息與上班。刪除線代表休息，圓點代表例外。|工作日|休息日|日曆天數|含起始日及結束日。|不計起始日，負數往前推算。|請檢查日期、範圍與工作日設定。|同一天不能同時放假與補班。|上個月|下個月|一 二 三 四 五 六 日|至少保留一個工作日。|日期清單過長。|每月明細|選取月份可回到月曆，調整放假或補班。|月份|上一頁|下一頁",
    en:"Workday Calculator|Count days|Find due date|Start date|End date|Workday offset (±10000)|Weekly days off|Holidays|Extra workdays|Separate dates with commas or line breaks. No public holidays are preset.|Select a date to toggle its status. Crossed out days are off. Dots mark exceptions.|Workdays|Days off|Calendar days|Includes both dates.|Excludes the start date. Negative values count backwards.|Check dates, range and workdays.|A date cannot be both a holiday and an extra workday.|Previous month|Next month|Mo Tu We Th Fr Sa Su|Keep at least one workday.|Date list too long.|Monthly breakdown|Select a month to edit days off and extra workdays in the calendar.|Month|Previous|Next",
    ja:"営業日計算|日数の集計|期日の計算|開始日|終了日|営業日の増減（±10000）|毎週の休業日|臨時休業日|臨時営業日|日付はカンマまたは改行で区切ります。祝日は未設定です。|日付を押すと切り替わります。取消線は休業日、点は例外です。|営業日|休業日|暦日|開始日と終了日を含みます。|開始日を除き、負の数で過去に戻ります。|日付と営業日を確認してください。|同じ日を休業日と営業日に指定できません。|前月|翌月|月 火 水 木 金 土 日|営業日を一日以上残してください。|日付リストが長すぎます。|月別集計|月を選ぶとカレンダーで休業日と振替出勤日を変更できます。|月|前のページ|次のページ",
    ko:"영업일 계산기|기간 계산|기한 계산|시작일|종료일|영업일 증감 (±10000)|매주 쉬는 날|추가 휴일|추가 근무일|쉼표나 줄바꿈으로 구분하세요. 공휴일은 기본으로 포함되지 않습니다.|날짜를 눌러 변경하세요. 취소선은 휴일, 점은 예외입니다.|영업일|휴일|전체 일수|시작일과 종료일을 포함합니다.|시작일은 제외하며 음수는 과거로 계산합니다.|날짜와 영업일을 확인하세요.|휴일과 근무일이 겹칩니다.|이전 달|다음 달|월 화 수 목 금 토 일|영업일이 하루 이상 필요합니다.|날짜 목록이 너무 깁니다.|월별 내역|월을 선택하면 달력에서 휴일과 추가 근무일을 변경할 수 있습니다.|월|이전|다음"
  };
  const lang=navigator.language.split("-")[0], locale=Object.hasOwn(translations,lang)?lang:"en";
  const t=translations[locale].split("|"), $=id=>document.getElementById(id);
  document.documentElement.lang=locale;
  document.title=t[0];
  document.querySelectorAll("[data-t]").forEach(el=>el.textContent=t[el.dataset.t]);
  ["prev","next","mode"].forEach((id,i)=>$(id).setAttribute("aria-label",t[[18,19,0][i]]));
  const day=86400000, iso=d=>new Date(d*day).toISOString().slice(0,10);
  const min=Date.parse("0001-01-01T00:00:00Z")/day,max=Date.parse("9999-12-31T00:00:00Z")/day;
  const parse=s=>{
    const n=Date.parse(s+"T00:00:00Z")/day;
    if(!(n>=min && n<=max && iso(n)===s))throw 16;
    return n;
  };
  const today=new Date();
  const now=Date.UTC(today.getFullYear(),today.getMonth(),today.getDate())/day;
  const first=d=>d-new Date(d*day).getUTCDate()+1;
  let month=first(now), start=now, end=now, off, on;
  $("start").value=iso(now);
  $("end").value=iso(now+6);
  const weekend=new Set([5,6]), weekday=d=>((d+3)%7+7)%7;
  const shifts={
    zh:"排班方式|每週固定|循環輪班|週期第一天|班表|做二休二|做四休二|做四休四|做一休一|自訂|週期天數|點選週期中的天數切換班別。藍底為上班，刪除線為休息。",
    en:"Schedule|Weekly|Rotating shifts|First day of cycle|Pattern|2 on, 2 off|4 on, 2 off|4 on, 4 off|1 on, 1 off|Custom|Cycle days|Toggle each day. Highlighted days are workdays. Crossed-out days are days off.",
    ja:"勤務形態|毎週固定|交替勤務|周期の初日|勤務パターン|2勤2休|4勤2休|4勤4休|1勤1休|カスタム|周期の日数|日を押して切り替えます。強調表示は勤務日、取消線は休業日です。",
    ko:"근무 방식|매주 고정|교대 근무|주기 시작일|근무 유형|2일 근무 2일 휴무|4일 근무 2일 휴무|4일 근무 4일 휴무|1일 근무 1일 휴무|사용자 지정|주기 일수|날짜를 눌러 전환하세요. 강조된 날은 근무일이며 취소선은 휴일입니다."
  }[locale].split("|");
  document.querySelectorAll("[data-shift]").forEach(el=>el.textContent=shifts[el.dataset.shift]);
  for(let i=2;i<=31;i++)$("period").add(new Option(i,i));
  let pattern=$("preset").value,anchor,rotating=false;
  const regular=d=>rotating?pattern[((d-anchor)%pattern.length+pattern.length)%pattern.length]==="1":!weekend.has(weekday(d));
  const working=d=>on.has(d)||(regular(d)&&!off.has(d));
  const button=(label,fn)=>{
    const b=document.createElement("button");
    b.textContent=label;
    b.onclick=fn;
    return b;
  };
  function renderCycle(){
    $("pattern").replaceChildren();
    $("period").value=String(pattern.length);
    $("preset").value=[...$("preset").options].some(o=>o.value===pattern)?pattern:"";
    [...pattern].forEach((value,i)=>{
      const b=button(String(i+1),()=>{
        if(value==="1"&&pattern.indexOf("1")===pattern.lastIndexOf("1")){
          $("message").textContent=t[21];return;
        }
        pattern=pattern.slice(0,i)+(value==="1"?"0":"1")+pattern.slice(i+1);
        renderCycle();update();$("pattern").children[i].focus();
      });
      b.setAttribute("aria-pressed",String(value==="1"));
      b.setAttribute("aria-label",(i+1)+" · "+t[value==="1"?11:12]);
      $("pattern").append(b);
    });
  }
  renderCycle();
  $("schedule").oninput=()=>{
    rotating=$("schedule").value==="cycle";
    $("weekly").hidden=rotating;
    $("rotation").hidden=!rotating;
    if(rotating&&!$("anchor").value)$("anchor").value=$("start").value;
  };
  $("preset").oninput=()=>{
    if($("preset").value){pattern=$("preset").value;renderCycle()}
  };
  $("period").oninput=()=>{
    const length=Number($("period").value);
    pattern=pattern.slice(0,length).padEnd(length,"0");
    if(!pattern.includes("1"))pattern="1"+pattern.slice(1);
    renderCycle();
  };
  t[20].split(" ").forEach((name,i)=>{
    const span=document.createElement("span");
    span.textContent=name;
    document.querySelector(".names").append(span);
    const b=button(name,()=>{
      if(weekend.has(i))weekend.delete(i);
      else if(weekend.size<6)weekend.add(i);
      else { $("message").textContent=t[21];return; }
      b.setAttribute("aria-pressed",String(weekend.has(i)));
      update();
    });
    b.setAttribute("aria-pressed",String(weekend.has(i)));
    $("week").append(b);
  });
  function toggle(d){
    const was=working(d);
    off.delete(d);on.delete(d);
    if(was===regular(d))(was?off:on).add(d);
    for(const [id,set] of [["holidays",off],["workdays",on]])$(id).value=[...set].sort((a,b)=>a-b).map(iso).join(", ");
    update();
    $("grid").querySelector('[data-date="'+iso(d)+'"]')?.focus();
  }
  function calendar(){
    const date=new Date(month*day), grid=$("grid");
    document.querySelector("h2").textContent=date.toLocaleDateString(locale,{year:"numeric",month:"long",timeZone:"UTC"});
    date.setUTCMonth(date.getUTCMonth()+1);
    const next=date.getTime()/day;
    $("prev").disabled=month===min;
    $("next").disabled=next>max;
    $("prev").onclick=()=>{month=first(month-1);calendar()};
    $("next").onclick=()=>{month=next;calendar()};
    grid.replaceChildren();
    for(let d=month;d<next;d++){
      const b=button(String(1+d-month),()=>toggle(d));
      if(d===month)b.style.gridColumnStart=String(weekday(d)+1);
      b.dataset.date=iso(d);
      b.setAttribute("aria-label",iso(d)+" · "+t[working(d)?11:12]);
      b.classList.toggle("off",!working(d));
      b.classList.toggle("changed",on.has(d)||off.has(d));
      b.classList.toggle("inside",d>=Math.min(start,end)&&d<=Math.max(start,end));
      b.classList.toggle("edge",d===start||d===end);
      grid.append(b);
    }
  }
  const list=id=>new Set($(id).value.split(/[,，\s]+/).filter(Boolean).map(parse));
  let page=0,from,to;
  const monthIndex=d=>{
    const date=new Date(d*day);
    return date.getUTCFullYear()*12+date.getUTCMonth();
  };
  function renderMonths(){
    const rows=$("months");
    rows.replaceChildren();
    if(!$("monthly").open||$("breakdown").hidden)return;
    const base=monthIndex(from),last=monthIndex(to),pages=Math.ceil((last-base+1)/12);
    page=Math.min(page,pages-1);
    $("pages").hidden=pages===1;
    $("earlier").disabled=page===0;
    $("later").disabled=page===pages-1;
    $("position").textContent=(page+1)+" / "+pages;
    for(let i=base+page*12;i<=Math.min(last,base+page*12+11);i++){
      const date=new Date(0);
      date.setUTCFullYear(Math.floor(i/12),i%12,1);
      const m=date.getTime()/day;
      date.setUTCMonth(date.getUTCMonth()+1);
      const a=Math.max(m,from),b=Math.min(date.getTime()/day-1,to);
      let count=0;
      for(let d=a;d<=b;d++)if(working(d))count++;
      const row=rows.insertRow(),heading=document.createElement("th");
      heading.scope="row";
      const open=button(iso(m).slice(0,7),()=>{
        month=m;
        calendar();
        $("grid").querySelector('[data-date="'+iso(a)+'"]').focus();
      });
      open.title=iso(a)+" – "+iso(b);
      heading.append(open);
      row.append(heading);
      for(const n of [count,b-a+1-count,b-a+1])row.insertCell().textContent=n;
    }
  }
  $("monthly").ontoggle=renderMonths;
  $("earlier").onclick=()=>{page--;renderMonths()};
  $("later").onclick=()=>{page++;renderMonths()};
  function update(reset=false){
    const shift=$("mode").value==="offset";
    $("range").hidden=shift;
    $("offset").hidden=!shift;
    $("rule").textContent=t[shift?15:14];
    try{
      start=parse($("start").value);
      if(reset)month=first(start);
      if(rotating)anchor=parse($("anchor").value);
      if($("holidays").value.length+$("workdays").value.length>14000)throw 22;
      off=list("holidays"); on=list("workdays");
      for(const d of on)if(off.has(d))throw 17;
      let count,days;
      if(shift){
        const n=$("delta").valueAsNumber;
        if(!Number.isInteger(n)||Math.abs(n)>10000)throw 16;
        count=Math.abs(n);
        end=start;
        for(let left=count;left;){
          end+=Math.sign(n);
          if(end<min||end>max)throw 16;
          if(working(end))left--;
        }
        days=Math.abs(end-start);
      }else{
        end=parse($("end").value);
        if(end<start)throw 16;
        days=end-start+1;
        const period=rotating?pattern.length:7;
        const perCycle=rotating?pattern.split("1").length-1:7-weekend.size;
        count=Math.floor(days/period)*perCycle;
        for(let i=0;i<days%period;i++)if(regular(start+i))count++;
        for(const d of off)if(d>=start&&d<=end&&regular(d))count--;
        for(const d of on)if(d>=start&&d<=end&&!regular(d))count++;
      }
      const lower=Math.min(start,end)+(shift&&end>start?1:0);
      if(lower!==from)page=0;
      from=lower;
      to=Math.max(start,end)-(shift&&end<start?1:0);
      $("breakdown").hidden=days===0;
      renderMonths();
      $("message").textContent="";
      $("total").textContent=count;
      $("rest").textContent=days-count;
      $("days").textContent=days;
      $("jump").textContent=t[4]+" · "+iso(end);
      $("back").onclick=()=>{month=first(start);calendar()};
      $("jump").onclick=()=>{month=first(end);calendar()};
      $("back").disabled=$("jump").disabled=false;
      calendar();
    }catch(e){
      if(typeof e!=="number")throw e;
      $("breakdown").hidden=true;
      $("months").replaceChildren();
      $("message").textContent=t[e];
      $("total").textContent=$("rest").textContent=$("days").textContent="—";
      $("grid").replaceChildren();
      $("jump").textContent=t[4];
      for(const id of ["prev","next","back","jump"])$(id).disabled=true;
    }
  }
  document.querySelector("main").oninput=e=>update(e.target===$("start"));
  update();
})();
