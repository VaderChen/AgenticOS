"use strict";
(()=>{
  const translations={
    zh:"工作日計算機|區間統計|推算到期日|起始日|結束日|增減工作日（±10000）|每週休息日|額外放假|補班|用逗號或換行分隔日期。未預設國定假日。|點日期切換休息與上班。刪除線代表休息，圓點代表例外。|工作日|休息日|日曆天數|含起始日及結束日。|不計起始日，負數往前推算。|請檢查日期、範圍與工作日設定。|同一天不能同時放假與補班。|上個月|下個月|一 二 三 四 五 六 日|至少保留一個工作日。|日期清單過長。|每月明細|選取月份可回到月曆，調整放假或補班。|月份|上一頁|下一頁|工作日明細|每週明細|週次|週一至週日。選取週次可跳到該週的第一個查詢日。",
    en:"Workday Calculator|Count days|Find due date|Start date|End date|Workday offset (±10000)|Weekly days off|Holidays|Extra workdays|Separate dates with commas or line breaks. No public holidays are preset.|Select a date to toggle its status. Crossed out days are off. Dots mark exceptions.|Workdays|Days off|Calendar days|Includes both dates.|Excludes the start date. Negative values count backwards.|Check dates, range and workdays.|A date cannot be both a holiday and an extra workday.|Previous month|Next month|Mo Tu We Th Fr Sa Su|Keep at least one workday.|Date list too long.|Monthly breakdown|Select a month to edit days off and extra workdays in the calendar.|Month|Previous|Next|Workday breakdown|Weekly breakdown|Week|Monday to Sunday. Select a week to jump to its first included date.",
    ja:"営業日計算|日数の集計|期日の計算|開始日|終了日|営業日の増減（±10000）|毎週の休業日|臨時休業日|臨時営業日|日付はカンマまたは改行で区切ります。祝日は未設定です。|日付を押すと切り替わります。取消線は休業日、点は例外です。|営業日|休業日|暦日|開始日と終了日を含みます。|開始日を除き、負の数で過去に戻ります。|日付と営業日を確認してください。|同じ日を休業日と営業日に指定できません。|前月|翌月|月 火 水 木 金 土 日|営業日を一日以上残してください。|日付リストが長すぎます。|月別集計|月を選ぶとカレンダーで休業日と振替出勤日を変更できます。|月|前のページ|次のページ|営業日明細|週別集計|週|月曜から日曜まで。週を選ぶと集計対象の最初の日に移動します。",
    ko:"영업일 계산기|기간 계산|기한 계산|시작일|종료일|영업일 증감 (±10000)|매주 쉬는 날|추가 휴일|추가 근무일|쉼표나 줄바꿈으로 구분하세요. 공휴일은 기본으로 포함되지 않습니다.|날짜를 눌러 변경하세요. 취소선은 휴일, 점은 예외입니다.|영업일|휴일|전체 일수|시작일과 종료일을 포함합니다.|시작일은 제외하며 음수는 과거로 계산합니다.|날짜와 영업일을 확인하세요.|휴일과 근무일이 겹칩니다.|이전 달|다음 달|월 화 수 목 금 토 일|영업일이 하루 이상 필요합니다.|날짜 목록이 너무 깁니다.|월별 내역|월을 선택하면 달력에서 휴일과 추가 근무일을 변경할 수 있습니다.|월|이전|다음|영업일 내역|주별 내역|주|월요일부터 일요일까지입니다. 주를 선택하면 해당 기간의 첫날로 이동합니다."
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
  const monday=d=>d-weekday(d);
  function weekLabel(d){
    // ISO 週年由週四決定，第一週包含 1 月 4 日。
    const year=iso(d+3).slice(0,4);
    const week=1+(d-monday(parse(year+"-01-04")))/7;
    return year+"-W"+String(week).padStart(2,"0");
  }
  const ordinal={
    zh:["各期工作日","只顯示統計","從頭數","從尾數","第幾個工作日","工作日不足"],
    en:["Workday per period","Totals only","From start","From end","Workday number","Not enough workdays"],
    ja:["各期間の営業日","集計のみ","最初から","最後から","何営業日目","営業日不足"],
    ko:["기간별 영업일","통계만","처음부터","끝부터","영업일 순번","영업일 부족"]
  }[locale];
  const direction=$("direction"),rank=$("rank");
  document.querySelector('label[for="direction"]').textContent=ordinal[0];
  ["0","1","-1"].forEach((v,i)=>direction.add(new Option(ordinal[i+1],v)));
  rank.setAttribute("aria-label",ordinal[4]);
  function setRanks(){
    const maxRank=$("grouping").value==="week"?7:31;
    const current=Number(rank.value)||1;
    rank.replaceChildren();
    for(let i=1;i<=maxRank;i++)rank.add(new Option(i,i));
    rank.value=String(current<=maxRank?current:1);
  }
  setRanks();
  direction.onchange=()=>{rank.hidden=direction.value==="0";renderPeriods()};
  rank.onchange=renderPeriods;
  $("grouping").onchange=()=>{page=0;setRanks();renderPeriods()};
  const focusDate=d=>{
    month=first(d);
    calendar();
    $("grid").querySelector('[data-date="'+iso(d)+'"]').focus();
  };
  const labels={
    zh:["最長連休","最長連班","天"],en:["Longest break","Longest work stretch","days"],
    ja:["最長連休","最長連続勤務","日"],ko:["최장 연휴","최장 연속 근무","일"]
  }[locale];
  const leaveText={
    zh:["連休規劃","可請假天數","建議請假日","不必請假","沒有可連休的日期"],
    en:["Plan a break","Leave days available","Dates to take off","No leave needed","No days off available"],
    ja:["連休の計画","使える休暇日数","休暇の候補日","休暇不要","休みなし"],
    ko:["연휴 계획","사용 가능한 휴가 일수","추천 휴가일","휴가 불필요","쉴 수 있는 날이 없습니다"]
  }[locale];
  const planner=$("planner"),budget=$("leave-budget");
  planner.querySelector("summary").textContent=leaveText[0];
  planner.querySelector("label span").textContent=leaveText[1];
  for(let i=0;i<=31;i++)budget.add(new Option(String(i),String(i)));
  budget.value="1";
  planner.ontoggle=()=>{if(planner.open&&!$("breakdown").hidden)planLeave()};
  function planLeave(){
    if(!planner.open)return;
    const limit=Number(budget.value),edge=(limit+2)*(rotating?pattern.length:7);
    const boundaries=[...off,...on].filter(d=>d>=from&&d<=to).sort((a,b)=>a-b);
    const leave=[];
    let cursor=from,left=from,begin=from,days=0,used=0;
    // 每個班表週期至少有一天上班。長段內重複的候選只檢查首尾。
    for(const stop of [...boundaries,to+1]){
      const skip=stop-cursor>2*edge;
      for(let d=cursor;d<=stop&&d<=to;d++){
        if(skip&&d===cursor+edge){d=left=stop-edge;leave.length=0}
        if(working(d)){
          leave.push(d);
          if(leave.length>limit)left=leave.shift()+1;
        }
        const length=d-left+1;
        if(length>days||(length===days&&leave.length<used)){
          days=length;begin=left;used=leave.length;
        }
      }
      cursor=stop+1;
    }
    const result=$("leave-result");
    if(!days){result.textContent=leaveText[4];return}
    const range=button(iso(begin)+(days>1?" – "+iso(begin+days-1):""),()=>focusDate(begin));
    const count=document.createElement("strong");
    count.textContent=days+" "+(locale==="en"&&days===1?"day":labels[2]);
    const dates=document.createElement("div");
    dates.id="leave-dates";
    dates.textContent=used?leaveText[2]:leaveText[3];
    for(let d=begin;d<begin+days;d++)if(working(d))dates.append(button(iso(d),()=>focusDate(d)));
    result.replaceChildren(count," ",range,dates);
  }
  function streaks(){
    const best=[null,null],period=rotating?pattern.length:7;
    const all=rotating?!pattern.includes("0"):!weekend.size;
    let last,run=0,cursor=from;
    function record(d,work,length=1){
      run=last===work?run+length:length;
      last=work;
      const index=Number(work);
      if(!best[index]||run>best[index].days)best[index]={start:d-run+1,end:d,days:run};
    }
    // 例外日分段，兩週期後可略過完整重複段。全勤班表則整段累加。
    const breaks=[...off,...on].filter(d=>d>=from&&d<=to).sort((a,b)=>a-b);
    for(const stop of [...breaks,to+1]){
      if(all&&stop>cursor)record(stop-1,true,stop-cursor);
      else{
        const limit=Math.min(stop,cursor+period*2);
        for(let d=cursor;d<limit;d++)record(d,regular(d));
        for(let d=stop-(stop-limit)%period;d<stop;d++)record(d,regular(d));
      }
      if(stop<=to)record(stop,on.has(stop));
      cursor=stop+1;
    }
    $("streaks").replaceChildren(...[1,0].map(i=>{
      const r=best[i],el=button("",()=>focusDate(r.start));
      el.disabled=!r;
      const title=document.createElement("strong");
      const unit=locale==="en"&&r?.days===1?"day":labels[2];
      title.textContent=labels[i]+" · "+(r?r.days+" "+unit:"—");
      el.append(title,r?iso(r.start)+(r.days>1?" – "+iso(r.end):""):"");
      return el;
    }));
  }
  function renderPeriods(){
    const rows=$("months");
    rows.replaceChildren();
    if(!$("monthly").open||$("breakdown").hidden)return;
    const weekly=$("grouping").value==="week";
    $("period-heading").textContent=t[weekly?30:25];
    $("period-note").textContent=t[weekly?31:24];
    const base=weekly?0:monthIndex(from);
    const last=weekly?(monday(to)-monday(from))/7:monthIndex(to);
    const pages=Math.ceil((last-base+1)/12);
    page=Math.min(page,pages-1);
    $("pages").hidden=pages===1;
    $("earlier").disabled=page===0;
    $("later").disabled=page===pages-1;
    $("position").textContent=(page+1)+" / "+pages;
    for(let i=base+page*12;i<=Math.min(last,base+page*12+11);i++){
      let m,next;
      if(weekly){
        m=monday(from)+7*i;
        next=m+7;
      }else{
        const date=new Date(0);
        date.setUTCFullYear(Math.floor(i/12),i%12,1);
        m=date.getTime()/day;
        date.setUTCMonth(date.getUTCMonth()+1);
        next=date.getTime()/day;
      }
      const a=Math.max(m,from),b=Math.min(next-1,to);
      const workingDates=[];
      for(let d=a;d<=b;d++)if(working(d))workingDates.push(d);
      const count=workingDates.length;
      const row=rows.insertRow(),heading=document.createElement("th");
      heading.scope="row";
      const open=button(weekly?weekLabel(m):iso(m).slice(0,7),()=>focusDate(a));
      open.title=iso(a)+" – "+iso(b);
      heading.append(open);
      const n=Number(direction.value)*Number(rank.value);
      if(n){
        const date=workingDates[n>0?n-1:count+n];
        const due=date===undefined?document.createElement("span"):button(iso(date),()=>focusDate(date));
        if(date===undefined){due.textContent="—";due.title=ordinal[5];due.setAttribute("aria-label",ordinal[5])}
        due.className="due";
        heading.append(due);
      }
      row.append(heading);
      for(const n of [count,b-a+1-count,b-a+1])row.insertCell().textContent=n;
    }
  }
  $("monthly").ontoggle=renderPeriods;
  $("earlier").onclick=()=>{page--;renderPeriods()};
  $("later").onclick=()=>{page++;renderPeriods()};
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
      if(days){streaks();planLeave()}
      renderPeriods();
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
