"use strict";
// 順序為繁體中文、英文、日文、韓文。僅翻譯介面，不修改訊息或使用者命名。
const translations=new Map(`提問已結束，請重新整理。|Question closed. Refresh the chat.|質問は終了しました。更新してください。|질문이 종료되었습니다. 새로 고침하세요.
這則提問尚未收到回覆，請確認執行結果後再試。|No reply yet. Check the results before trying again.|まだ回答がありません。実行結果を確認してから再試行してください。|아직 답변이 없습니다. 실행 결과를 확인한 후 다시 시도하세요.
比較驗收|Compare verification|確認結果を比較|검증 비교
查看計畫|List plans|計画一覧|계획 목록
交接摘要|Handoff summary|引き継ぎ概要|인수인계 요약
維持臉部|Keep face|顔を維持|얼굴 유지
維持姿勢|Keep pose|ポーズを維持|자세 유지
框選臉部|Select face|顔の範囲を選択|얼굴 영역 선택
已框選臉部|Face selected|顔の範囲を選択済み|얼굴 영역 선택됨
拖曳框選要保留的原圖區域。框內會沿用原圖，請避免改變人物位置。|Drag to keep the original pixels inside the box. Avoid moving the subject.|ドラッグして元画像を残す範囲を選択します。人物の位置は変えないでください。|드래그하여 원본을 유지할 영역을 선택하세요. 인물 위치는 바꾸지 마세요.
清除範圍|Clear area|範囲を解除|영역 지우기
套用|Apply|適用|적용
模型|Model|モデル|모델
本地對話已關閉，請在設備的 AI 供應商設定中開啟。|Local chat is off. Enable it in AI provider settings on the device.|ローカルチャットはオフです。端末の AI プロバイダー設定で有効にしてください。|로컬 대화가 꺼져 있습니다. 기기의 AI 공급자 설정에서 켜세요.
本地圖片生成已關閉，請在設備的 AI 供應商設定中開啟。|Local image generation is off. Enable it in AI provider settings on the device.|ローカル画像生成はオフです。端末の AI プロバイダー設定で有効にしてください。|로컬 이미지 생성이 꺼져 있습니다. 기기의 AI 공급자 설정에서 켜세요.
所選模型無法使用，請重新整理。|Selected model unavailable. Refresh the page.|選択したモデルを利用できません。再読み込みしてください。|선택한 모델을 사용할 수 없습니다. 새로 고침하세요.
新增附件|Add attachment|添付ファイルを追加|첨부 파일 추가
一次只能加入一個附件。|Attach one file at a time.|添付できるのは一度に1件です。|한 번에 파일 하나만 첨부하세요.
附件不可為空，大小上限為 8 MiB。|Choose a nonempty file up to 8 MiB.|空でない 8 MiB 以下のファイルを選択してください。|비어 있지 않은 8 MiB 이하의 파일을 선택하세요.
無法儲存附件。|Could not save attachment.|添付ファイルを保存できません。|첨부 파일을 저장할 수 없습니다.
複製訊息|Copy message|メッセージをコピー|메시지 복사
已複製|Copied|コピーしました|복사됨
複製失敗，請手動選取文字|Copy failed. Select the text manually.|コピーできません。テキストを選択してください。|복사할 수 없습니다. 텍스트를 직접 선택하세요.
回答|Reply|回答|답변
輸入回答|Your reply|回答を入力|답변 입력
自動偵測|Auto-detect|自動検出|자동 감지
語言|Language|言語|언어
AgenticOS · 對話|AgenticOS · Chat|AgenticOS · チャット|AgenticOS · 채팅
登入本機 Agent|Sign in to this Agent|この Agent にログイン|이 Agent에 로그인
設備使用者名稱|Device username|デバイスのユーザー名|기기 사용자 이름
密碼|Password|パスワード|비밀번호
HTTP 連線未加密。請僅在可信任的區域網路登入。|HTTP is unencrypted. Sign in only on a trusted local network.|HTTP は暗号化されません。信頼できる LAN でのみログインしてください。|HTTP는 암호화되지 않습니다. 신뢰할 수 있는 로컬 네트워크에서만 로그인하세요.
登入|Sign in|ログイン|로그인
記住我|Remember me|ログイン状態を保持|로그인 유지
7 天|7 days|7 日間|7일
8 小時|8 hours|8 時間|8시간
＋ 新對話|＋ New chat|＋ 新規チャット|＋ 새 채팅
桌面對話|Desktop chats|デスクトップの会話|데스크톱 채팅
登出|Sign out|ログアウト|로그아웃
對話列表|Chat list|チャット一覧|채팅 목록
新對話|New chat|新規チャット|새 채팅
重新整理|Refresh|更新|새로 고침
對話模式|Mode|モード|모드
對談|Chat|チャット|채팅
圖片生成|Image generation|画像生成|이미지 생성
上傳原圖以修改，或直接輸入描述生圖|Upload an image to edit, or describe a new one.|編集する画像を選ぶか、生成する画像を説明してください。|수정할 이미지를 올리거나 새 이미지에 대한 설명을 입력하세요.
移除|Remove|取り消す|제거
標準|Standard|標準|표준
高解析|High resolution|高解像度|고해상도
正方形|Square|正方形|정사각형
橫向|Landscape|横長|가로
直向|Portrait|縦長|세로
解析度|Resolution|解像度|해상도
尚未安裝本地對話模型。|No local chat model installed.|ローカルチャットモデルがインストールされていません。|로컬 대화 모델이 설치되어 있지 않습니다.
尚未設定生圖模型|No image model configured|画像モデル未設定|이미지 모델 미설정
原圖預覽|Source preview|元画像のプレビュー|원본 미리보기
輸入訊息|Message|メッセージ|메시지
輸入訊息…|Write a message…|メッセージを入力…|메시지 입력…
描述要生成的畫面或希望修改的地方…|Describe the image or changes…|画像や変更内容を説明…|이미지 또는 수정 사항 설명…
思維強度|Reasoning|思考の強さ|추론 강도
自動|Auto|自動|자동
關閉|Close|閉じる|닫기
停用|Off|オフ|끔
啟用|On|オン|켜기
極高|Extra high|最高|매우 높음
正在推理|Reasoning|推論中|추론 중
正在撰寫回覆|Writing reply|回答を作成中|답변 작성 중
已完成推理|Reasoning complete|推論完了|추론 완료
目前模型不支援此強度，請重新選擇。|This model does not support that effort. Select another level.|現在のモデルでは使えないため、強度を選び直してください。|현재 모델에서 지원하지 않는 강도입니다. 다시 선택하세요.
低|Low|低|낮음
中|Medium|中|중간
高|High|高|높음
送出 ↑|Send ↑|送信 ↑|전송 ↑
管理對話|Chat options|チャットの操作|채팅 옵션
重新命名|Rename|名前を変更|이름 변경
刪除|Delete|削除|삭제
對話名稱|Chat name|チャット名|채팅 이름
這會同步刪除設備上的對話及專屬生成圖片，無法復原。原圖與其他對話引用的圖片會保留。|This permanently deletes the chat and its generated images from the device. Originals and images used in other chats are kept.|デバイスの会話と専用の生成画像を削除します。元に戻せません。元画像と他の会話で使用中の画像は残ります。|기기의 대화와 해당 대화에서만 쓰는 생성 이미지를 영구 삭제합니다. 원본과 다른 대화의 이미지는 유지됩니다.
取消|Cancel|キャンセル|취소
儲存|Save|保存|저장
原圖|Original image|元の画像|원본
Agent 生成的原圖|Original Agent image|Agent が生成した元画像|Agent가 생성한 원본
下載原圖|Download original|元の画像をダウンロード|원본 다운로드
登入狀態已變更|Session changed|ログイン状態が変わりました|로그인 상태가 변경되었습니다
連線失敗，請稍後再試。|Connection failed. Try again later.|接続できません。後でもう一度お試しください。|연결에 실패했습니다. 나중에 다시 시도하세요.
未命名對話|Untitled chat|無題のチャット|제목 없는 채팅
更多對話|More chats|さらに表示|채팅 더 보기
你|You|あなた|나
想一起完成什麼？|What shall we work on?|何をお手伝いしましょうか？|무엇을 도와드릴까요?
和設備上的 Agent 對談、生成圖片或修改原圖。|Chat with the device’s Agent, create images or edit them.|デバイスの Agent と会話し、画像を生成・編集できます。|기기의 Agent와 대화하고 이미지를 생성하거나 수정하세요.
已產生改圖預覽，請點選縮圖確認效果。|Image preview ready. Select the thumbnail to check the edit.|編集プレビューです。サムネイルを選択して結果を確認してください。|편집 미리 보기입니다. 썸네일을 선택해 결과를 확인하세요.
未偵測到明顯改色。請指定要改色的部位，並試用指令編輯模型。|No clear color change detected. Specify the area and try an instruction editing model.|明確な色の変化を検出できませんでした。変更する部分を指定し、指示編集モデルをお試しください。|뚜렷한 색상 변화가 감지되지 않았습니다. 바꿀 부분을 지정하고 지시 기반 편집 모델을 사용해 보세요.
圖片已經生成好了，點選縮圖就能查看原圖。|Your image is ready. Select the thumbnail to see it full size.|画像ができました。サムネイルから原寸で確認できます。|이미지를 생성했어요. 미리보기를 누르면 원본이 열려요.
載入圖片…|Loading image…|画像を読み込み中…|이미지 로딩 중…
查看原圖|View full image|原寸で表示|원본 보기
無法載入圖片|Image unavailable|画像を読み込めません|이미지 로딩 실패
較早的訊息|Earlier messages|以前のメッセージ|이전 메시지
Agent 正在處理…|Agent is working…|Agent が処理中…|Agent 처리 중…
已與桌面同步|Synced with desktop|デスクトップと同期済み|데스크톱과 동기화됨
圖片上限為 8 MiB。|Image limit is 8 MiB.|画像の上限は 8 MiB です。|이미지는 최대 8 MiB입니다.
讀取原圖失敗|Cannot read image|元画像を読み込めません|원본을 읽을 수 없습니다
正在送出…|Sending…|送信中…|전송 중…
Agent 已接收|Received by Agent|Agent が受信しました|Agent가 수신했습니다
正在載入原圖…|Loading original…|元画像を読み込み中…|원본 로딩 중…
刪除對話？|Delete chat?|会話を削除しますか？|채팅을 삭제할까요?
確認刪除|Delete chat|削除する|삭제 확인
請輸入名稱，最多 128 位元組。|Enter a name up to 128 bytes.|128 バイト以内で名前を入力してください。|이름을 128바이트 이내로 입력하세요.
等待你在設備上回應|Waiting for your reply|回答を待っています|응답 대기 중
正在停止|Stopping|停止中|중지 중
正在使用|Using|使用中|사용 중
正在送出|Sending|送信中|전송 중
正在處理|Working|処理中|처리 중
找不到對話，請重新整理。|Chat not found. Refresh the list.|会話が見つかりません。更新してください。|채팅을 찾을 수 없습니다. 새로 고침하세요.
桌面正在處理其他工作，請稍後再試。|Desktop busy. Try again later.|デスクトップが処理中です。後で再試行してください。|데스크톱이 작업 중입니다. 나중에 다시 시도하세요.
無法取得桌面回應。請確認已解鎖並設定 AI 供應商，再查閱對話紀錄。|No desktop response. Check unlock status and AI provider settings, then check chat history.|応答がありません。ロック解除と AI 設定を確認し、履歴を開いてください。|데스크톱 응답이 없습니다. 잠금 해제 및 AI 설정을 확인한 후 채팅 기록을 확인하세요.
請先在設備上解鎖桌面。|Unlock the device first.|先にデバイスのロックを解除してください。|먼저 기기 잠금을 해제하세요.
請檢查輸入內容。|Check your input.|入力を確認してください。|입력 내용을 확인하세요.
名稱不得空白、換行或超過 128 位元組。|Enter one line of 1–128 bytes.|名前は 1〜128 バイトの 1 行にしてください。|이름은 1~128바이트 한 줄로 입력하세요.
圖片不存在|Image not found|画像が見つかりません|이미지를 찾을 수 없습니다
訊息超過 2048 位元組。|Message exceeds 2048 bytes.|メッセージが 2048 バイトを超えています。|메시지가 2048바이트를 초과했습니다.
請選擇 8 MiB 以內的 PNG、JPEG 或 WebP。|Choose a PNG, JPEG or WebP up to 8 MiB.|8 MiB 以下の PNG、JPEG、WebP を選んでください。|8 MiB 이하의 PNG, JPEG 또는 WebP를 선택하세요.
請選擇原圖，或先在這個對話生圖。|Choose an image or generate one here first.|元画像を選ぶか、先に画像を生成してください。|원본을 선택하거나 먼저 이미지를 생성하세요.
含指令的訊息超過 2048 位元組。|Request exceeds 2048 bytes.|指示が 2048 バイトを超えています。|요청이 2048바이트를 초과했습니다.
登入次數過多，請稍後再試。|Too many attempts. Try again later.|試行回数が多すぎます。後で再試行してください。|로그인 시도가 너무 많습니다. 나중에 다시 시도하세요.
帳號或密碼不正確。|Incorrect username or password.|ユーザー名またはパスワードが違います。|사용자 이름 또는 비밀번호가 잘못되었습니다.
請重新登入。|Sign in again.|再度ログインしてください。|다시 로그인하세요.`.split("\n").map(line=>{const cols=line.split("|");return [cols[0],cols]}));
let preference="auto";
try{preference=localStorage.getItem("agent-language")||"auto"}catch{}
if(!["zh","en","ja","ko","auto"].includes(preference))preference="auto";
let locale;
function t(key){return translations.get(key)?.[locale]??key}
const staticLabels=[];
const walker=document.createTreeWalker(document,NodeFilter.SHOW_TEXT);
while(walker.nextNode()){
 const n=walker.currentNode,key=n.data.trim();
 if(translations.has(key))staticLabels.push(()=>{n.data=t(key)+(n.parentElement?.tagName==="LABEL"?" ":"")});
}
for(const el of document.querySelectorAll("[aria-label],[alt],[placeholder]")){
 for(const attr of ["aria-label","alt","placeholder"]){
  const key=el.getAttribute(attr);
  if(translations.has(key))staticLabels.push(()=>el.setAttribute(attr,t(key)));
 }
}
for(const group of document.querySelectorAll("#resolution optgroup")){
 staticLabels.push(()=>group.label=t(group.dataset.group));
 for(const option of group.children){
  const [shape,...details]=option.textContent.split(" · ");
  staticLabels.push(()=>option.textContent=[t(shape),...details].join(" · "));
 }
}
function translateUI(){
 const codes=["zh","en","ja","ko"];
 const detected=(navigator.languages||[navigator.language]).map(s=>s.split("-")[0]).find(s=>codes.includes(s))||"en";
 locale=codes.indexOf(preference==="auto"?detected:preference);
 document.documentElement.lang=["zh-Hant","en","ja","ko"][locale];
 for(const update of staticLabels)update();
 for(const select of document.querySelectorAll(".language"))select.value=preference;
}
translateUI();
