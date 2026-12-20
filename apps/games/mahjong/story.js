// 《八盞燈》每館兩場。對手固定坐對面，左右兩家仍參與四人牌局與結算。
const halls=[
 {name:'榕樹下',points:100},
 {name:'望海樓',points:150},
 {name:'聽雨軒',points:200},
 {name:'雲頂閣',points:250}
]
const chapters=[
 {rival:3,title:'等一個人開桌',
  scene:'每盞燈底下都寫著一個名字。你抱著第一盞燈，來到榕樹下的露天麻將館。小晴剛從球場跑回來。',
  line:'贏我一場，我就回去幫你把招牌掛起來！',
  after:'小晴擦亮第一盞燈。她指著榕樹那頭，說有人還欠阿公一張招牌。'},
 {rival:2,title:'招牌背面的地圖',
  scene:'阿凱在樹下替人畫招牌。聽見阿公的名字，他從攤車底下抽出一塊木板。你認得那行褪了色的「長明牌館」。',
  line:'牌匾可以還你，背面的祕密得靠你自己贏。',
  after:'阿凱翻過木板。背面畫著一條沿海的路，路的盡頭是望海樓。'},
 {rival:6,title:'潮聲裡的曲子',
  scene:'循著地圖來到漁港，樓上傳來阿公開桌時總愛哼的曲子。戴耳機的星星說，那是她小時候在牌館錄下的聲音。',
  line:'想聽最後一段嗎？先陪我把這桌打完吧。',
  after:'錄音裡有人笑著說「船回港，就開桌」。星星朝碼頭上那件藍背心揮手。'},
 {rival:5,title:'一張回程船票',
  scene:'海龍叔提著魚簍上樓，從口袋摸出一張泛黃的船票。當年颱風毀了漁船，是阿公讓船員在長明住了一個月。',
  line:'我一直想還他這份人情。來，先讓叔看看你的膽量！',
  after:'海龍叔答應修屋頂，還把船票塞進你手裡。背面寫著「聽雨軒，找紅玉」。'},
 {rival:0,title:'紅線上的鑰匙',
  scene:'雨落在茶樓的花窗上。紅玉姐一眼認出船票，解下腕上的紅線。線上串著長明的鑰匙，還有一把更小的銅鑰匙。',
  line:'阿公說，拿鑰匙的人得知道什麼時候該收手。',
  after:'紅玉姐把兩把鑰匙交給你。牆角忽然傳來一聲喀噠，有人把舊帳箱放上桌了。'},
 {rival:7,title:'算不清的帳',
  scene:'小鑰匙打開帳箱。每一頁都寫滿人名，金額卻全是零。俊傑推了推眼鏡，請你猜一猜，阿公究竟記了什麼。',
  line:'別急著看最後一頁。先算算這一手，值得冒險嗎？',
  after:'原來這是一冊借宿簿。最後一頁夾著雲頂閣的邀帖，落款是林教授。'},
 {rival:1,title:'第九個名字',
  scene:'山頂起霧了。林教授把借宿簿攤在燈下，八個熟悉的名字旁，還有你兒時歪歪扭扭的簽名。你終於想起那一晚。',
  line:'你說長大要當館主。今天我替老朋友考考你。',
  after:'林教授在你名字旁蓋了章。屏風後，一雙熟悉的手端來了熱騰騰的湯圓。'},
 {rival:4,title:'留一盞燈給晚歸的人',
  scene:'是阿滿嬤。那年停電，她陪你一盞盞點起小燈，讓迷路的人看見屋簷。她說，阿公留下的最後一盞燈，今天該由你點了。',
  line:'別讓嬤喔。守得住這張桌，才守得住這個家。',
  after:'八盞燈全亮了。大家趕在拆屋前修好了長明。開張那晚，門外有人怯生生地問：「一個人也能玩嗎？」你拉開椅子：「就等你了。」'}
]
// 同一種剪影陪局角色可佔兩席，兩手牌與分數仍由座次分別管理。
const guestId=-1
const guestName=p=>p===1?'阿貓':'阿狗'
const silhouette='<span class="portrait silhouette" aria-hidden="true"><svg viewBox="0 0 100 100"><path fill="#05090b" d="M-2 100 Q0 80 12 76 L33 67 Q38 64 37 56 C33 52 28 43 28 30 Q28 7 50 7 Q72 7 72 30 C72 43 67 52 63 56 Q62 64 67 67 L88 76 Q100 80 102 100Z"/></svg></span>'
function challenge(i){
 const difficulty=Math.floor(i/2)
 const seats=[guestId,chapters[i].rival,guestId]
 return {...chapters[i],hall:halls[difficulty],difficulty,seats}
}
// 舊版用相鄰章節人物陪局。接續時只替換身分、台詞與紀錄，仍由原牌山重播所有動作。
function restoreSeats(x,stage){
 const {seats,difficulty}=challenge(stage)
 if(x.level!==difficulty||x.picks[1]!==seats[1])return false
 if(!seats.every((p,i)=>p===x.picks[i])){
  for(const [seat,offset] of [[1,1],[3,-1]]){
   const old=chapters[(stage+offset+chapters.length)%chapters.length].rival
   if(x.picks[seat-1]!==old)return false
   const rename=s=>s.replaceAll(cast[old][0],guestName(seat))
   x.log=x.log.map(rename)
   for(const h of x.history)h.title=rename(h.title)
  }
 }
 x.picks=seats
 if(x.talk?.[0]!==2)x.talk=null
 return true
}
function duelOutcome(points,delta){
 const out=p=>points[p]+delta[p]<=0
 if(out(0))return out(2)?'tie':'lost'
 return out(2)?'won':'playing'
}

const interludes=[
 ['箱底的約定','長明牌館歇業的第十年，拆屋通知貼上了門。你推開阿公的牌桌，找到一箱紙燈和一封信。\n\n「把八個老朋友找回來，一人陪你打一場。八盞燈亮齊，長明就能再開張。」'],
 ['樹下的第一盞燈','她把球套掛上樹梢。「那傢伙就在樹後面。別跟他說是我帶的路。」'],
 ['木板背面的海','你沿著阿凱畫的紅線往海邊走。還沒看見船，就聽見一段熟悉的旋律。'],
 ['留在磁帶裡的夏天','浪聲蓋過了笑聲。你把錄音帶倒回去，這一次，終於聽出那是阿公的聲音。'],
 ['退潮以前','末班船離岸時，船票上的字被雨暈開。你把票藏進外套，往茶香飄來的巷子跑。'],
 ['兩把鑰匙','大鑰匙開得了牌館的門。小的那把，能打開阿公從沒讓你碰過的箱子。'],
 ['沒有欠款的帳簿','邀帖上只有一行字：「天亮之前，帶著這本簿子來山頂。還有一筆帳，該算給你聽。」'],
 ['那一碗湯圓','你咬開一顆芝麻湯圓。記憶裡那個陪你守到天亮的人，已經坐到你的對面。'],
 ['長明，再開一桌','']
]
