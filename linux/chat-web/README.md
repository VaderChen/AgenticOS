# AgenticOS 對話網頁

這個 x86-64 Linux 附加服務透過設備內建的 Agent 接收提問、讀取對話與處理圖片。兩個服務預設均未加入 OpenRC 的開機項目。使用管理帳號執行下列指令，變更會立即生效並跨重開機保留。

```sh
sudo /usr/local/sbin/agenticos-chat-web status
sudo /usr/local/sbin/agenticos-chat-web https on
sudo /usr/local/sbin/agenticos-chat-web https off
sudo /usr/local/sbin/agenticos-chat-web http on
sudo /usr/local/sbin/agenticos-chat-web http off
```

以狀態指令顯示的完整網址登入。HTTP 使用 8080，HTTPS 使用 8443。HTTP 會明文傳送密碼、工作階段識別碼、圖片與訊息，僅適用於可信任的隔離網路。HTTPS 初次安裝產生設備專屬、自簽且有效期一年的憑證，請經可信管道核對憑證後再信任。管理員也可以在服務關閉時替換 `/etc/agenticos/chat-web/cert.pem` 和 `key.pem`。私鑰須限制為 root 讀取。建議為設備保留 DHCP 位址。若位址變動，請先停用服務，更新同一目錄下的 `address` 及對應憑證，再啟用。服務不會自動修改防火牆規則。

登入使用本機桌面擁有者帳號，沿用 `/etc/agenticos/local-admin` 指定的使用者及系統密碼。其他帳號不能讀取共用桌面。預設 30 分鐘到期，重新載入頁面須重新登入。勾選「記住我」會使用 HttpOnly、SameSite Strict 的 Cookie，HTTP 最多維持 30 分鐘，HTTPS 最多 7 天。伺服器只在記憶體保留工作階段，登出或服務重新啟動後失效。請勿在共用設備上勾選。連續登入失敗五次後該來源須等候。桌面鎖定時不接受對話及圖片操作。授權登入者可透過 Agent 執行桌面任務，請勿將此服務轉送至網際網路。

「對談」支援新建與接續既有對話。送出時桌面會切換到該對話，其他前景工作執行中須等候。每列右側的「⋯」可重新命名或確認刪除，變更直接寫入桌面 Agent。刪除對話後無法還原，獨立圖片檔案會保留。思維強度會隨設備上的模型更新。下載時會在 `/var/lib/agenticos-local-ai/profiles/<模型識別碼>.json` 建立對應版本的設定，舊安裝可使用內建設定。可用 `agenticos --reply-profile --json` 檢視目前選項。切換模型或對話時恢復自動。Qwen3 可啟用或停用，Qwen4 另有低、高和極高，Inkling 也有中。送出前會再次檢查目前模型。

「生成」可直接輸入描述生圖。修改時勾選「使用上一張」，或上傳 8 MiB 以內的 PNG、JPEG 或 WebP。上傳的原圖與輸出存放在桌面帳號的 `Pictures/AgenticOS`。對話中會顯示最長邊 128 px 的縮圖，點選才會載入原圖，可在原圖視窗下載。輸入按 Enter 送出，Shift + Enter 換行。重新整理按鈕會更新桌面對話列表和選取對話。

## 建置與安裝

設備須搭配支援 `--conversation-edit` 及 `--reply-send --effort` 的桌面和 Agent。從專案根目錄執行 `sh linux/chat-web/build.sh`。把 `build/chat-web/server`、`build/chat-web/verify` 與本目錄的 `install`、`control`、`service.openrc` 放在同一個只允許管理者寫入的目錄，在目標設備以 root 執行 `sh install 設備的區網IPv4位址`。安裝程式只適用於標準 AgenticOS 桌面與全新安裝，不會覆寫舊服務。HTTP 與 HTTPS 各有獨立網路程序及驗證狀態。網路程序以 nobody 執行。管理程序透過私有管道核對登入並分派固定操作，傳送提問和讀寫圖片一律降為桌面使用者。

## 回覆與進度

網頁用隨附的 Marked 17.0.5 解析 Markdown，再依允許的元素建立內容。支援標題、粗體、清單、引用、表格和程式碼，原始 HTML 以文字呈現。送出後會顯示等待動畫，並依目前對話的即時工具名稱、等待輸入狀態和模型提供的公開摘要更新。模型只有推理事件時，網頁會顯示推理狀態和本次回覆已用秒數。開始輸出後顯示撰寫回覆的進度。公開摘要暫存在設備的 `/run`，不寫入對話紀錄。完成時以正式回覆取代等待區。

## 遠端使用設備

登入後側欄會顯示連線站台。介面預設依瀏覽器偏好自動選擇繁體中文、英文、日文或韓文，也可以在登入頁或對話頁右上角的「重新整理」左側切換。瀏覽器只在本機儲存語言偏好，既有訊息與設備語言不變。每個訊息氣泡右下方的複製按鈕會複製該則正文，保留 Markdown 與換行。圖片回覆只複製說明文字。對話列右方的「⋯」開啟選單，方向鍵切換項目，Esc 收起。

網頁和設備共用前景 Agent、應用程式、檔案權限及工具。模型服務的執行位置不決定工具在哪裡執行。前景 Agent 使用一般追問時，網頁只會顯示同一對話中的問題，送出前會再次比對對話、執行及提問識別碼。設備上的鎖定、授權與其他權限限制仍然有效。

本機推論遇到目前設備的顯示卡、主記憶體或負載查詢時，可以先用既有唯讀工具取樣。需要核對個別回答時，可在設備上以 `agenticos --tool-log --thread 對話識別碼 --latest-question --json` 檢查該輪實際工具紀錄。
