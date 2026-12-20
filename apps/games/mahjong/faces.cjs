// 打包時以同一個 100 × 136 座標系繪製牌面。遊戲中每張牌只需套用對應背景。
'use strict'
const ink={b:'#171c27',g:'#115335',r:'#b41e2b'}
const series=(n,draw)=>Array.from({length:n},(_,i)=>draw(i)).join('')
const repeat=(n,shape)=>series(n,i=>'<g transform="rotate('+360*i/n+')">'+shape+'</g>')
const paint=(key,body)=>{
 const svg='<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 136" stroke-linejoin="round" stroke-linecap="round">'+body+'</svg>'
 return '#mj .p'+key+'{background-image:url(data:image/svg+xml;base64,'+Buffer.from(svg).toString('base64')+')}'
}

// 竹節由兩段與三個節點組成。斜竹亦依端點畫出，讓八索的轉角相接。
function bamboo(x,y,hue,length,angle=0){
 const d=length/2, r=Math.min(7,length*.158)
 return '<g class="stick" transform="translate('+x+' '+y+') rotate('+angle+')" fill="'+ink[hue]+'">'+
  '<path stroke="'+ink[hue]+'" stroke-width="'+r*1.6+'" d="M0 '+(-d)+'V'+d+'"/>'+
  [-d,0,d].map(cy=>'<circle cy="'+cy+'" r="'+r+'"/>').join('')+
  '<path fill="none" stroke="#fff8df" stroke-width="'+r*.4+'" d="M0 '+(-d)+'v'+d*.72+'M0 '+d+'v'+(-d*.72)+'"/></g>'
}
function reeds(rows,length,step,gap){
 return rows.map((row,j)=>[...row].map((c,i)=>bamboo(50+(i-(row.length-1)/2)*gap,68+(j-(rows.length-1)/2)*step,c,length)).join('')).join('')
}
const eight=[-1,1].map(side=>{
 const hue=side<0?'b':'g'
 // 每半張由兩根外側直竹和兩根內側斜竹組成，上 W、下 M。
 return [-1,1].map(k=>bamboo(50+k*31,68+side*31,hue,42)).join('')+
  [-1,1].map(k=>bamboo(50+k*15.5,68+side*25.5,hue,Math.hypot(31,31),45*k*side)).join('')
}).join('')
const sticks=[null,reeds(['g','g'],41,59,0),reeds(['b','gg'],41,59,45),reeds(['gb','gb'],41,59,44),
 reeds(['gb','r','gb'],41,29.5,51),reeds(['bbb','ggg'],41,59,30),
 reeds(['r','gbg','gbg'],28,40,30),eight,reeds(['grb','grb','grb'],28,40,30)]

// 筒子的花心共用同一個圓形底稿。直徑只由等比縮放決定。
function pip(x,y,color,d){
 return '<g class="pip" transform="translate('+x+' '+y+') scale('+d/40+')" fill="'+ink[color]+'"><circle r="20"/>'+
  '<path fill="#fff9e9" d="M-3 -15Q0 -17 3 -15L1 -4H-1ZM-3 15Q0 17 3 15L1 4H-1ZM-15 -3Q-17 0 -15 3L-4 1V-1ZM15 -3Q17 0 15 3L4 1V-1Z"/>'+
  repeat(4,'<path fill="#fff9e9" d="M4 4L14 5Q12 12 5 14Z"/>')+'</g>'
}
const line=(colors,y,d,step)=>[...colors].map((color,i)=>pip(50+(i-(colors.length-1)/2)*step,y,color,d)).join('')
const rosette='<g transform="translate(50 68)" stroke="'+ink.g+'" fill="none" stroke-width="4"><circle r="43"/><circle r="36" stroke-width="2.6"/>'+
 repeat(10,'<path d="M0 -15C-16 -38 16 -38 0 -15Z"/>')+'</g>'+pip(50,68,'r',28)
const lower=line('rr',78,31,35)+line('rr',113,31,35)
const dots=[rosette,pip(50,36,'b',48)+pip(50,100,'g',48),
 pip(26,27,'b',40)+pip(50,68,'r',40)+pip(74,109,'g',40),
 line('gb',39,36,42)+line('bg',97,36,42),
 line('gb',29,34,45)+pip(50,68,'r',34)+line('bg',107,34,45),
 line('gg',26,31,35)+lower,pip(19,18,'g',28)+pip(50,33,'g',28)+pip(81,48,'g',28)+lower,
 series(4,j=>line('bb',20+j*32,28,32)),['bbb','rrr','ggg'].map((s,j)=>line(s,29+j*39,28,31)).join('')]
const white='<g stroke="'+ink.b+'" fill="none"><rect x="16" y="10" width="68" height="116" stroke-width="5"/><rect x="26" y="20" width="48" height="96" stroke-width="3.5"/><rect x="21" y="15" width="58" height="106" stroke-width="6" stroke-dasharray="1 9"/></g>'
module.exports=dots.concat(sticks).map((body,i)=>body?paint(i+9,body):'').join('\n')+paint(33,white)
