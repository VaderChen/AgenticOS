"use strict";
const lang=navigator.language || "en",$=id=>document.getElementById(id);
const words={
 zh:["天氣","搜尋城市","搜尋","重新整理","今日概況","逐時預報","七日預報","體感","濕度","最高","最低","降雨機率","空氣品質","美國 AQI","紫外線指數","當日最高","日出與日落","風速與氣壓","日出","日落","查詢中…","目前無法取得天氣，請重新整理或搜尋其他城市。","找不到城市","選擇地點","上次更新","離線快取","現在","晴朗","晴時多雲","多雲","有霧","細雨","下雨","降雪","陣雨","雷雨","天況未知","尚無資料"],
 en:["Weather","Search city","Search","Refresh","Today","Hourly forecast","7-day forecast","Feels like","Humidity","High","Low","Chance of rain","Air quality","US AQI","UV index","Daily maximum","Sunrise & sunset","Wind & pressure","Sunrise","Sunset","Loading…","Weather unavailable. Refresh or search for another city.","No matching city","Select a location","Updated","Cached forecast","Now","Clear","Partly cloudy","Cloudy","Fog","Drizzle","Rain","Snow","Showers","Thunderstorm","Unknown conditions","Unavailable"],
 ja:["天気","都市を検索","検索","更新","今日の概要","時間別予報","週間予報","体感","湿度","最高","最低","降水確率","空気質","米国 AQI","紫外線指数","日最大","日の出・日の入","風速・気圧","日の出","日の入","取得中…","天気を取得できません。再試行するか都市を検索してください。","都市が見つかりません","場所を選択","更新時刻","キャッシュ","現在","晴れ","晴れ時々曇り","曇り","霧","霧雨","雨","雪","にわか雨","雷雨","不明","データなし"],
 ko:["날씨","도시 검색","검색","새로 고침","오늘","시간별 예보","주간 예보","체감","습도","최고","최저","강수 확률","대기질","미국 AQI","자외선 지수","일 최고","일출과 일몰","바람과 기압","일출","일몰","불러오는 중…","날씨를 불러올 수 없습니다. 새로 고치거나 도시를 검색하세요.","도시를 찾을 수 없습니다","위치 선택","갱신","캐시 예보","지금","맑음","구름 조금","흐림","안개","이슬비","비","눈","소나기","뇌우","알 수 없음","자료 없음"]
};
const t=words[lang.split("-")[0]]||words.en;
document.documentElement.lang=lang;
const host=window.webkit?.messageHandlers?.documentEditor;
let report=null,fahrenheit=false,busy=false;
const weekday=new Intl.DateTimeFormat(lang,{weekday:"short"});
const regions=typeof Intl.DisplayNames==="function"?new Intl.DisplayNames([lang],{type:"region"}):null;
const regionName=code=>/^[A-Z]{2}$/.test(code)?regions?.of(code)||code:"";
function node(tag,text,css){const n=document.createElement(tag);if(text!==undefined)n.textContent=text;if(css)n.className=css;return n;}
const valid=v=>typeof v==="number" && Number.isFinite(v);
function number(v,suffix=""){return valid(v)?Math.round(v)+suffix:"—";}
const temp=v=>valid(v)?number(fahrenheit?v*9/5+32:v,"°"):"—";
const time=v=>typeof v==="string" && v.includes("T")?v.slice(11,16):"—";
function sky(code,day=1){
  if(!valid(code))return ["—",36];
  if(code===0)return [day?"☀️":"🌙",27];
  if(code<3)return [day?"🌤️":"☁️",28];
  if(code===3)return ["☁️",29];
  if(code===45 || code===48)return ["🌫️",30];
  if(code<60)return ["🌦️",31];if(code<70)return ["🌧️",32];
  if(code<80 || code>=85 && code<90)return ["🌨️",33];if(code<95)return ["🌦️",34];return ["⛈️",35];
}
function track(value,min,max){
  const bar=node("div",undefined,"track"), fill=node("span");bar.setAttribute("aria-hidden","true");
  fill.style.width=(valid(value)&&max>min?Math.max(0,Math.min(100,100*(value-min)/(max-min))):0)+"%";bar.append(fill);return bar;
}
function card(title,reading,detail,value,limit){
  const c=node("section",undefined,"card metric");c.append(node("h3",title),node("strong",reading));
  if(limit && valid(value))c.append(track(value,0,limit));if(detail)c.append(node("small",detail));return c;
}
function draw(){
  $("c").setAttribute("aria-pressed",String(!fahrenheit));$("f").setAttribute("aria-pressed",String(fahrenheit));
  if(!report)return;
  const {data:d,updated,stale}=report,cur=d.current,day=d.daily,h=d.hourly||{};
  const first=field=>day[field]?.[0], condition=sky(cur.weather_code,cur.is_day);
  $("current").hidden=$("outlook").hidden=false;
  $("location").textContent=[d.place.name,regionName(d.place.country_code)].filter((v,i,a)=>v && a.indexOf(v)===i).join(" · ");
  $("temp").textContent=temp(cur.temperature_2m);$("icon").textContent=condition[0];$("condition").textContent=t[condition[1]];
  $("feels").textContent=t[7]+" "+temp(cur.apparent_temperature)+" · "+t[8]+" "+number(cur.relative_humidity_2m,"%");
  $("highlow").textContent=t[9]+" "+temp(first("temperature_2m_max"))+"　"+t[10]+" "+temp(first("temperature_2m_min"));
  $("rain").textContent=t[11]+" "+number(first("precipitation_probability_max"),"%");
  $("hours").replaceChildren();
  const times=h.time||[], start=times.findIndex(s=>s>=cur.time.slice(0,13)+":00");
  $("hourly").hidden=start<0;
  for(let i=start;start>=0 && i<Math.min(times.length,start+12);i++){
    const item=node("div",undefined,"hour"), [icon,description]=sky(h.weather_code?.[i],h.is_day?.[i]);
    const symbol=node("span",icon,"symbol");symbol.setAttribute("role","img");symbol.setAttribute("aria-label",t[description]);
    item.append(node("small",i===start?t[26]:time(times[i])),symbol,node("strong",temp(h.temperature_2m?.[i])));$("hours").append(item);
  }
  $("days").replaceChildren();
  const lo=Math.min(...(day.temperature_2m_min||[]).filter(valid)),hi=Math.max(...(day.temperature_2m_max||[]).filter(valid));
  (day.time||[]).slice(0,7).forEach((date,i)=>{
    const item=node("li"), [icon,desc]=sky(day.weather_code?.[i]);const sym=node("span",icon,"symbol");sym.title=t[desc];sym.setAttribute("aria-label",t[desc]);
    const low=day.temperature_2m_min?.[i], high=day.temperature_2m_max?.[i];
    const bar=track(high,lo,hi);if(valid(low)&&hi>lo)bar.firstChild.style.marginInlineStart=((low-lo)*100/(hi-lo))+"%";
    if(valid(high)&&valid(low)&&hi>lo)bar.firstChild.style.width=((high-low)*100/(hi-lo))+"%";
    item.append(node("span",i===0?t[4]:weekday.format(new Date(date+"T12:00:00"))),sym,node("span",temp(low)),bar,node("strong",temp(high)));
    $("days").append(item);
  });
  $("metrics").replaceChildren(card(t[12],number(d.aqi),t[13],d.aqi,200),card(t[14],number(first("uv_index_max")),t[15],first("uv_index_max"),12),
    card(t[16],time(first("sunrise"))+" / "+time(first("sunset")),t[18]+" / "+t[19]),
    card(t[17],number(cur.wind_speed_10m," km/h"),number(cur.surface_pressure," hPa")));
  const localUpdate=new Intl.DateTimeFormat(lang,{dateStyle:"short",timeStyle:"short",timeZone:d.timezone||"UTC"}).format(updated*1000);
  $("source").textContent="Open-Meteo · CAMS · "+t[24]+" "+localUpdate+" ("+d.timezone+")"+(stale?" · "+t[25]:"");
}
async function load(location="",refresh=false){
  if(busy)return;busy=true;$("search").disabled=$("refresh").disabled=true;
  $("candidates").replaceChildren();$("notice").hidden=false;$("notice").textContent=t[20];
  try{
    if(!host)throw Error();
    const result=JSON.parse(await host.postMessage(JSON.stringify({op:"forecast",location,refresh,locale:lang})));
    const data=result.data;
    if(data.status==="choose_location"){
      $("notice").textContent=t[23];
      for(const p of data.candidates){
        const label=[p.name,p.admin1,regionName(p.country_code)].filter((v,i,a)=>v && a.indexOf(v)===i).join(" · ");
        const b=node("button",label);b.onclick=()=>load("id:"+p.id);$("candidates").append(b);
      }
    } else if(data.status==="location_not_found")$("notice").textContent=t[22];
    else if(data.status==="ok"){report=result;$("notice").hidden=true;draw();}
    else throw Error();
  }catch{$("notice").textContent=t[21];}
  finally{busy=false;$("search").disabled=$("refresh").disabled=false;}
}
$("title").textContent=t[0];$("city").placeholder=t[1];$("city").ariaLabel=t[1];$("search").textContent=t[2];$("refresh").title=$("refresh").ariaLabel=t[3];
$("overview-title").textContent=t[4];$("hours-title").textContent=t[5];$("days-title").textContent=t[6];$("hours").ariaLabel=t[5];
$("find").onsubmit=e=>{e.preventDefault();load($("city").value.trim());};$("refresh").onclick=()=>load(report?"id:"+report.data.place.id:"",true);
$("c").onclick=()=>{fahrenheit=false;draw();};$("f").onclick=()=>{fahrenheit=true;draw();};
window.addEventListener("agenticos-editor-close",()=>host?.postMessage(busy?"stay":"close"));
draw();load();
