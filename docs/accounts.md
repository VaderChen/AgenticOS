# AgenticOS 多帳號與服務授權

這份規格涵蓋本機帳號、Google、Microsoft 與 Apple。每個本機使用者可連結同一供應商的多個帳號，並為各項服務指定預設使用的帳號。桌面、Agent 與 App 共用同一套帳號管理入口和授權服務。帳號選擇沿用現有的單一工作空間。

## 系統設定

「系統設定 → 帳號」沿用桌面的卡片和詳細內容頁。首次安裝建立本機管理員後就能離線使用桌面，線上帳號可以稍後從這裡新增。

| 卡片 | 顯示與操作 |
| --- | --- |
| 本機帳號 | 顯示目前的本機使用者與管理員身分。登入、解鎖與復原沿用 Linux 密碼和現有的管理工具。既有安裝從本機管理員設定辨認帳號。 |
| 線上帳號 | 列出每個已連結的帳號、供應商圖示與狀態。「新增帳號」可選 Google、Microsoft 或 Apple。以相同電子郵件註冊的不同帳號各自顯示。 |
| 詳細內容 | 顯示已授權服務、權限、上次同步時間與失效原因。可調整預設帳號、重新授權或移除。從清單點開詳細內容才顯示完整的服務權限。 |

新增帳號、重新授權與檢查狀態使用現有的等待動畫。帳號狀態分為「已連結」、「等待授權」、「需要重新登入」及「離線」。取消從瀏覽器返回的登入後，保留原先有效的帳號及權限。AI 模型與 API 金鑰由「AI 供應商」管理。

## 供應商與服務

登入時確認身分。第一次使用特定服務時，再請使用者授權所需範圍。以下服務是首版的串接目標，實際提供的操作由各供應商的 API 與該帳號授予的權限決定。

| 供應商 | 登入方式 | 首版服務 |
| --- | --- | --- |
| 本機 | Linux 帳號與密碼 | 本機登入、桌面解鎖、授權的系統管理操作。 |
| Google | Desktop OAuth client，以系統瀏覽器執行 Authorization Code 與 PKCE S256。需要長期連線時申請離線存取。 | Gmail、Google Calendar、Drive。先從查詢實作，授權範圍依個別功能選取。 [Google Desktop OAuth](https://developers.google.com/identity/protocols/oauth2/native-app) · [Google API 權限範圍](https://developers.google.com/identity/protocols/oauth2/scopes) |
| Microsoft | Mobile and desktop applications 類型的公開用戶端。以系統瀏覽器執行 Authorization Code 與 PKCE S256，透過 `offline_access` 取得更新權杖。註冊時啟用個人與工作／學校帳號，並遵循組織的租戶政策。 | 透過 Microsoft Graph 的委派權限查詢 Outlook 郵件、行事曆與 OneDrive。 [Microsoft 授權碼流程](https://learn.microsoft.com/en-us/entra/identity-platform/v2-oauth2-auth-code-flow) · [Microsoft Graph 註冊](https://learn.microsoft.com/en-us/graph/auth-register-app-v2) |
| Apple | Sign in with Apple 使用 Services ID 與已註冊的 HTTPS 回呼。由獨立的 Rust 後端使用 Apple 私鑰產生 client secret，完成換 token、更新及撤銷。安裝映像只帶公開的用戶端設定。 | Apple 帳號身分連結。Apple Music 的 MusicKit 和自有 CloudKit 容器各自使用服務原生的授權；介面只有在對應服務完成授權後才顯示可用。 [Apple 環境設定](https://developer.apple.com/documentation/signinwithapple/configuring-your-environment-for-sign-in-with-apple) · [Apple Token validation](https://developer.apple.com/documentation/SigninwithAppleRESTAPI/Generate-and-validate-tokens) · [MusicKit 授權](https://developer.apple.com/documentation/applemusicapi/user-authentication-for-musickit) · [CloudKit 容器授權](https://developer.apple.com/documentation/cloudkit/obtaining-an-api-token-for-an-icloud-container) |

Google 和 Microsoft 的回呼只在登入瀏覽器所在網路命名空間的 loopback 監聽。現有 Chrome 可能在獨立的網路命名空間或 P10 瀏覽器客體中，帳號服務需以受控的單次通道轉送該次回呼。這條通道只傳入授權碼和必要狀態，並在取消、成功或逾時時關閉。Apple 的 HTTPS 後端使用短效單次領取代碼，綁定此次本機流程產生的 verifier。瀏覽器只看得到結果頁，裝置透過 TLS 向後端領取結果。 [原生應用 OAuth](https://www.rfc-editor.org/rfc/rfc8252.html) · [OAuth 安全最佳實務](https://www.rfc-editor.org/rfc/rfc9700.html)

每次授權使用獨立的 state 與 nonce，並綁定本機使用者、登入工作階段、供應商及回呼位置。驗證 ID token 的簽章、issuer、audience、有效時間及 nonce 後，才用 `issuer + client_id + sub` 建立身分連結。Microsoft 另外核對租戶與簽發者。電子郵件和顯示名稱只用於辨識帳號。 [Google OpenID Connect](https://developers.google.com/identity/openid-connect/openid-connect) · [Microsoft Claims](https://learn.microsoft.com/en-us/entra/identity-platform/id-token-claims-reference)

## 權杖保存與到期

- 由獨立的 Rust 帳號服務持有權杖，服務以專用 Linux 帳號執行。每個本機帳號有獨立加密資料和隨機資料金鑰。權杖檔置於帳號服務專屬的 `0700` 目錄，採認證加密與 `0600` 檔案權限。資料金鑰由可用的系統金鑰保護機制封存，P10 等缺少該機制的裝置可用獨立保管庫密語解鎖。更新以同一檔案原子替換並同步磁碟。
- 更新權杖保存至供應商宣告到期、拒絕更新或使用者移除帳號。短效存取權杖依有效時間快取，沒有更新權杖時也可加密保存至有效期結束。快取以帳號、服務與授權範圍區分，供應商回傳新的更新權杖時立即替換舊值。
- 同一帳號同時有多個 App 呼叫服務時，只發出一次更新請求。斷網或暫時性服務故障可退避重試。供應商回報授權失效時清除失效權杖，並回報需要重新登入。鎖定或切換本機帳號時暫停該工作階段的服務存取，卸載解密金鑰及記憶體中的權杖。 [Microsoft 更新權杖](https://learn.microsoft.com/en-us/entra/identity-platform/refresh-tokens)
- 移除帳號時，先停用它的授權、取消待執行的操作及更新、清除本機的權杖與預設帳號。撤銷使用一次性的短期記憶體副本，Google 與 Apple 可使用正式的撤銷介面，執行結果另顯示。離線時本機移除仍即時生效。Microsoft 的全域工作階段撤銷會影響其他 App，因此本機移除只清除 AgenticOS 的授權，並提供管理供應商授權的入口。 [Google 撤銷授權](https://developers.google.com/identity/protocols/oauth2/native-app#tokenrevoke) · [Apple 撤銷權杖](https://developer.apple.com/documentation/signinwithapplerestapi/revoke-tokens) · [Microsoft 撤銷工作階段](https://learn.microsoft.com/en-us/graph/api/user-revokesigninsessions)

## Agent 與 App 的存取方式

桌面使用本機 Unix socket 取得帳號狀態及發起授權。帳號服務由可信任的桌面工作階段確認本機使用者。App 啟動器提供只屬於該 App 的通道，Agent 有獨立通道。服務使用對端憑證與啟動時綁定的 App 身分辨認呼叫者，避免同一個 Linux 服務 UID 下的程序互相冒用。

服務請求包含帳號識別、固定的連接器操作及該操作的參數。帳號服務以使用者已核准的權限代送至供應商 API，回傳操作結果。App 的權限綁定到「本機使用者 × 線上帳號 × App × 操作」，未選預設帳號或有歧義時請使用者選擇。發送郵件、建立事件、修改或刪除檔案等操作，還需經過桌面上的既有確認流程。OAuth 權杖只留在帳號服務及所需的供應商交換流程，供應商回覆的內容才進入 Agent 或 App。記錄只保留操作、時間及結果，詳細診斷也以同樣規則過濾憑證。

| 本機介面 | 合約 |
| --- | --- |
| `accounts.list`、`accounts.get` | 返回可見的本機帳號、線上帳號與授權狀態。 |
| `accounts.begin`、`accounts.cancel` | 由桌面開啟或取消單次登入及追加授權，透過既有的事件通知更新畫面。 |
| `accounts.set_default`、`accounts.remove` | 由目前工作階段指派服務帳號或移除連結。移除會改變版本，延遲回來的更新結果無法恢復帳號。 |
| `services.invoke` | 驗證該 App、帳號、操作與權限，代送已登錄的服務請求。以 `授權不足`、`需要重新登入`、`暫時離線` 等結果區分後續處理。 |

## 驗收順序

1. 帳號卡片、本機使用者綁定、加密保存、鎖定及切換帳號。驗證移除與更新權杖並發時的結果，並在斷網後重開機核對本機登入。
2. 使用正式註冊的測試用戶端，各連結兩個 Google 與 Microsoft 帳號。重開後核對更新、同電子郵件的供應商隔離、App 授權、撤銷及一項實際唯讀服務。
3. 部署已註冊的 Apple HTTPS 回呼，驗證單次領取、Apple 登入、權杖更新與撤銷。依各服務的官方授權獨立驗收 MusicKit 或 CloudKit。
4. 在 x64、ARM64 及 P10 驗證安裝、瀏覽器回呼與觸控操作。以測試權杖核對 App、Agent 對話、瀏覽器互傳訊息、日誌與診斷包的權限邊界。
