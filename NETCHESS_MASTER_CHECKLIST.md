# NetChess Arena — 總開發與驗收清單

基準日期：2026-11-29。版本 1.1（跨聊天室核對，繁體中文版）。目標是完整功能，而非 MVP。本清單取代早期交接文件的分工與固定介面假設，不取代已確認的功能目標。

**分工：** 你（專案負責人）= Server + 共用棋規；B = Client Logic + Stockfish；C = Database + GUI。Stockfish 由 B 開發，但最終在 Server 端執行。GUI 與 Client Logic 需共同整合；全員協助系統整合。

## 使用方式

- 每項需求分別標記實作（I）與測試驗收（T）。只有程式碼存在／實際測試或可觀察的驗收通過才勾選。未勾選僅表示本清單尚未確認，不一定代表完全沒有程式碼。
- 每次完成 Function/Feature 後更新 Repository 中的本文件；在勾選項目旁記錄測試指令、結果或 PR 連結。待決策事項經團隊確認後再計入正式範圍，並以固定 ID 引用需求。
- 具體 Interface 保留彈性；先前已同意的行為與數值基準，除非團隊明確修訂，仍然有效。早期交接文件僅供參考，不要求預先設計全部程式碼。
- 所有正式需求都必須實作及測試，或由團隊明確修訂，不得默默刪除功能。待決策事項另外追蹤，避免將暫時的 Brainstorming 當作已確認承諾。

## 目前狀態

先前曾檢視 Server Transport/Session 程式碼，也曾有 Echo 測試通過的回報。本清單不代表最新分支或測試結果已通過驗證。原始 v1.1 整理時未變更原始碼、遠端 Repository、Branch 或 PR；本次翻譯上傳僅新增追蹤文件，不修改程式碼。

## Server 網路層 — 你

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| S-NET-01 | 使用 POSIX TCP Socket，bind/listen/accept，位址與 Port 可設定；Nonblocking Descriptor；SO_REUSEADDR。 | ☐ | ☐ |
| S-NET-02 | 單一 Server 進程、單一 select 網路 Event Loop；不採用 fork-per-client；各連線有獨立 RX/TX Buffer，fd 被重複使用時仍有穩定的 connid。 | ☐ | ☐ |
| S-NET-03 | 處理 TCP Byte Stream 的 Framing：訊息分段、黏包、Partial Write 與待傳送訊息緩衝。 | ☐ | ☐ |
| S-NET-04 | 處理 EOF、EINTR、EAGAIN、錯誤、SIGPIPE 與 Descriptor 清理，不影響其他 Client。 | ☐ | ☐ |
| S-NET-05 | 限制 Frame/RX/TX 大小，防止超出 FD_SETSIZE，公平且有限度地處理各連線，對過慢或格式異常的 Client 斷線。 | ☐ | ☐ |
| S-NET-06 | 即使沒有收到資料，select 也能透過定時喚醒處理 Heartbeat、棋鐘超時、重連期限、DB 結果及 Engine I/O。 | ☐ | ☐ |
| S-NET-07 | 支援多個並行 Client 及獨立房間，廣播限於對應房間；網路 Event Loop 不執行會阻塞的 DB 或 Engine 呼叫。 | ☐ | ☐ |

## Application Protocol 與共用資料表示 — 你 + B

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| S-PRO-01 | 統一 TCP/UTF-8 Framing 與訊息序列化；原基準為 NDJSON、每筆訊息上限 256 KiB、歷史資料分頁；實際 Wire Format 可再修改。 | ☐ | ☐ |
| S-PRO-02 | 支援 Request、對應的 Response、多個同時等待回覆的 Request、Server 主動發送的非同步 Event，以及可供程式判讀的結構化錯誤。 | ☐ | ☐ |
| S-PRO-03 | Protocol 版本協商（原基準為 hello）；處理格式異常訊息、驗證欄位，對重複違規或超過大小限制的連線斷線。 | ☐ | ☐ |
| S-PRO-04 | 使用 Server 管理的 Connection/Session 綁定進行驗證及授權；不可直接相信 Client 自稱的玩家身分。 | ☐ | ☐ |
| S-PRO-05 | 統一 Runtime ID、永久 ID、Optional ID、FEN/UCI 棋步、Ply 與棋鐘表示；獨立開發後再統一共用介面。 | ☐ | ☐ |
| S-PRO-06 | 維持棋局 Event 順序並去重、識別過期 Request、利用 Snapshot 恢復；不盲目重送會改變狀態的 Request。 | ☐ | ☐ |
| S-PRO-07 | Plain TCP 僅用於可信的開發／展示環境及測試帳密；Log 不記錄帳密或 Token；部署至不可信網路前必須使用 TLS。 | ☐ | ☐ |

## 帳號、Session 與斷線重連 — 你（DB/Client 協助）

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| S-SES-01 | 透過 DB 註冊及登入，支援訪客登入、登出及 Session 生命週期；唯一 playerid、可選的永久 userid 與可選的 connid。 | ☐ | ☐ |
| S-SES-02 | 每條 Connection 僅綁定一個身分，每個註冊帳號僅有一個有效綁定；重複登入接管、force_logout，撤銷舊連線權限。 | ☐ | ☐ |
| S-SES-03 | 玩家在線狀態及活動狀態（大廳、配對中、對弈、觀戰、斷線），向相關 Client 發送一致的狀態更新。 | ☐ | ☐ |
| S-SES-04 | 安全隨機 Resume Token；接管／重連時撤銷或更新舊 Token，拒絕無效或過期 Token。 | ☐ | ☐ |
| S-SES-05 | Client 每 10 秒 Ping；30 秒未收到有效訊息即判定斷線；從 Server 偵測斷線起保留 60 秒重連期限（先前已確認）。 | ☐ | ☐ |
| S-SES-06 | 非預期斷線保留 Session、房間／座位及 pid；重連恢復完整 Session/Room/Game Snapshot，包含必要棋步歷史與棋鐘。 | ☐ | ☐ |
| S-SES-07 | 斷線期間棋鐘繼續計時；若棋局尚未結束，重連期限屆滿判負；對弈中主動登出／離房視為認輸。 | ☐ | ☐ |
| S-SES-08 | 支援閒置、房間內與對弈中的重連；清理過期保留座位、配對佇列及 Session；拒絕過期的非同步 DB 結果。 | ☐ | ☐ |

## 大廳、房間與配對 — 你

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| S-ROOM-01 | 公開房間列表、建立／加入／離開房間；私人房間使用邀請碼並限制成員存取。 | ☐ | ☐ |
| S-ROOM-02 | 每位玩家最多加入一個房間；白／黑座位、觀戰者、房主、選位、準備／取消準備；手動房間雙方皆準備後開局。 | ☐ | ☐ |
| S-ROOM-03 | 多場獨立棋局各有棋盤、棋鐘及狀態；觀戰者可中途加入，先取得完整 Snapshot 再接收有序即時更新；不設固定觀戰人數上限（仍受全域安全及資源限制）。 | ☐ | ☐ |
| S-ROOM-04 | 對弈中不可換位；棋局結束後保留房間，原觀戰者可入座、原玩家可觀戰；可再戰；轉移房主，僅在無成員且無保留 Session 時刪除房間。 | ☐ | ☐ |
| S-ROOM-05 | 隨機休閒配對及依 Rating 配對；配對相容的時間控制及模式；隨等待時間擴大 Rating 範圍。 | ☐ | ☐ |
| S-ROOM-06 | 加入／取消／查詢配對佇列；不可重複排隊或同時加入房間；原子化配對、自動建房並開局（先前建議方案）。 | ☐ | ☐ |
| S-ROOM-07 | 房間聊天、限定範圍廣播、成員及連線狀態通知；不同房間的資料不可互相洩漏。 | ☐ | ☐ |

## 權威棋規 — 你（與 B 共用）

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| S-CHESS-01 | 優先自行實作共用標準西洋棋棋規；成熟函式庫可作為測試基準（Testing Oracle），必要時作備援；不要求 Chess960。 | ☐ | ☐ |
| S-CHESS-02 | 棋盤狀態、輪次、棋子移動、路徑、吃子、合法棋步生成、攻擊／將軍偵測及 King 安全性。 | ☐ | ☐ |
| S-CHESS-03 | 王車易位（權利、被攻擊限制及車移動）、吃過路兵、四種升變選擇（包含非后的升變）。 | ☐ | ☐ |
| S-CHESS-04 | 將死、逼和、子力不足／死局、重複局面、50 步申請和棋；依先前棋規草案支援五次重複及 75 步自動和棋。 | ☐ | ☐ |
| S-CHESS-05 | 正確判斷重複局面（易位權利及合法吃過路兵的可能性），FEN 解析／序列化、UCI 棋步、歷史重建及回放。 | ☐ | ☐ |
| S-CHESS-06 | 獨立棋規測試及 Perft/Oracle 比對；測試特殊棋步、牽制、將軍、和棋及非法棋步。 | ☐ | ☐ |

## 即時棋局生命週期與棋鐘 — 你

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| S-GAME-01 | 建立 Runtime Game、分配顏色、初始化棋盤，維護獨立棋局歷史及狀態。 | ☐ | ☐ |
| S-GAME-02 | 1/3/5/10 分鐘時間控制，無加秒；使用單調時鐘（Monotonic Clock）進行 Server 權威計時，單位毫秒；即使沒有網路流量也能偵測超時。 | ☐ | ☐ |
| S-GAME-03 | 驗證成員身分、輪次、Game ID、預期 Ply 及棋步合法性；拒絕過期／非法棋步且不改變狀態。 | ☐ | ☐ |
| S-GAME-04 | 接受棋步後向雙方玩家（含走棋者）及所有觀戰者廣播；每步棋及每秒同步棋鐘。 | ☐ | ☐ |
| S-GAME-05 | 將死、和棋、認輸、超時及斷線期限屆滿時結束棋局；正確處理終局優先順序及超時時對手是否有可能將死的規則。 | ☐ | ☐ |
| S-GAME-06 | 提議／接受／拒絕／申請和棋；棋局結果、結束原因及最終棋鐘；再戰請求／回覆。 | ☐ | ☐ |
| S-GAME-07 | 建立完整 Snapshot（FEN、初始 FEN／歷史、Ply、棋鐘、玩家／顏色／房間狀態）；處理中途加入與恢復。 | ☐ | ☐ |
| S-GAME-08 | 產生具唯一冪等鍵（Idempotency Key）的永久紀錄；保存符合條件的棋局；通知 Client 棋局結果及 Rating 變化。 | ☐ | ☐ |
| S-GAME-09 | AI 對手使用相同棋鐘與棋步驗證；比對 Engine Job/Game/Ply，丟棄過期 Engine 結果。 | ☐ | ☐ |

## Server 整合與協調 — 你

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| S-INT-01 | 以單一專用 Worker Thread 整合同步 DB API；有限容量的工作／完成佇列、Event Loop 喚醒機制及安全關閉。 | ☐ | ☐ |
| S-INT-02 | Session/Room/Game/Socket 的狀態由 Event Loop 管理；驗證非同步完成結果的身分；已完成的永久儲存不因斷線失效。 | ☐ | ☐ |
| S-INT-03 | 整合非阻塞 Engine I/O 及排程；限制並行 Engine 進程數、排隊或拒絕超載工作，棋局結束／取消時停止工作。 | ☐ | ☐ |
| S-INT-04 | 整合賽後分析資料取得、排程、進度、結果與取消；統一分數視角，傳送 PV/Best Move。 | ☐ | ☐ |
| S-INT-05 | 僅在必要時統一實際 Interface；與 B/C 協調、逐步整合，解決編譯及執行時不相容。 | ☐ | ☐ |

## Client 網路與邏輯 — B

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| B-CLI-01 | 直接使用 POSIX TCP Socket，位址／Port 可設定；Nonblocking 或獨立網路 Thread；GUI 不得因網路而阻塞。 | ☐ | ☐ |
| B-CLI-02 | 處理部分讀寫、訊息分段／黏包、驗證、有限 Buffer、並行 Request 配對、非同步 Event 及超時。 | ☐ | ☐ |
| B-CLI-03 | 連線／Handshake／驗證狀態、註冊、登入、訪客、登出、force_logout 及錯誤傳遞。 | ☐ | ☐ |
| B-CLI-04 | 大廳／房間／配對佇列／玩家／觀戰狀態，公開／私人房間加入、座位、準備、配對與聊天操作／Event。 | ☐ | ☐ |
| B-CLI-05 | 維護 Server 權威棋盤的本地副本、Game ID/Ply；完整 Snapshot 恢復，去除重複 Event，遇到缺漏重新同步；不擅自正式提交棋步。 | ☐ | ☐ |
| B-CLI-06 | 使用共用棋規預覽合法走法、選擇合法升變、顯示上一步棋；最終合法性及結果由 Server 決定。 | ☐ | ☐ |
| B-CLI-07 | Client-side Premove：儲存／顯示／取消，對手更新後重新驗證，清除過期預走棋，僅傳送合法且仍適用的棋步。 | ☐ | ☐ |
| B-CLI-08 | 本地棋鐘推算及重新同步；開局／終局、認輸、和棋／申請和棋、再戰、觀戰唯讀狀態與中途加入。 | ☐ | ☐ |
| B-CLI-09 | Heartbeat、Token 重連及有限重試；從完整 Snapshot 恢復 UI；使舊 Session 及待處理操作失效。 | ☐ | ☐ |
| B-CLI-10 | 查詢歷史／排行榜／個人資料及分頁；使用獨立棋盤本地回放，支援逐步與跳轉、已記錄棋鐘及結果。 | ☐ | ☐ |
| B-CLI-11 | AI 棋局／難度及分析請求、進度、取消、結果與失敗處理。 | ☐ | ☐ |
| B-CLI-12 | 提供 GUI 使用的操作、View State 及 Event；Mock Server 與 Headless Client 測試；與 C 協調 GUI 整合。 | ☐ | ☐ |

## Stockfish 模組（在 Server 端執行）— B

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| B-ENG-01 | 透過 fork/exec/pipe 啟動 Stockfish，安全繼承 Descriptor，父進程 Pipe 非阻塞；安全處理多執行緒環境下的 fork。 | ☐ | ☐ |
| B-ENG-02 | UCI Handshake：uci/uciok、isready/readyok；支援可用 Options、難度與搜尋參數。 | ☐ | ☐ |
| B-ENG-03 | 緩衝逐行解析及 Partial Write；FEN 局面加 UCI 歷史，非同步 go/search，解析 bestmove。 | ☐ | ☐ |
| B-ENG-04 | 解析 Depth、cp/mate 分數、Best Move 與 PV；提供分析輸出、分數視角及進度；支援可調難度。 | ☐ | ☐ |
| B-ENG-05 | 取消／stop、隔離過期輸出、處理超時、Broken Pipe、子進程崩潰、無效執行檔與無合法棋步。 | ☐ | ☐ |
| B-ENG-06 | 多個獨立 Engine Instance 與 Job ID；限制資源；不阻塞網路、不產生殭屍進程；安全關閉及回收子進程。 | ☐ | ☐ |
| B-ENG-07 | 使用模擬 UCI 子進程及真實 Stockfish 測試；提供獨立編譯／執行／測試說明。 | ☐ | ☐ |

## Database 與 Rating — C

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| C-DB-01 | SQLite Schema 初始化、Migration／外鍵／Constraints、Prepared Statements、RAII 資源清理、永久儲存及重啟恢復。 | ☐ | ☐ |
| C-DB-02 | 註冊／驗證／取得使用者；ASCII Username 3–20 字元，僅英文字母、數字、底線；不區分大小寫的唯一鍵，保留顯示時的原始拼寫。 | ☐ | ☐ |
| C-DB-03 | 使用成熟的加鹽密碼雜湊及安全驗證；不存明文密碼、不自製密碼學；訪客與 AI 無註冊帳號資料列。 | ☐ | ☐ |
| C-DB-04 | 獨立 Bullet/Blitz/Rapid Rating，初始值 1200；1 分鐘 Bullet、3/5 分鐘 Blitz、10 分鐘 Rapid；K-factor 依 Rating 及該類別對局數動態調整。 | ☐ | ☐ |
| C-DB-05 | 僅兩位不同註冊玩家且選擇 Rated 才計分；Casual／訪客／AI 棋局均不更新 Elo。 | ☐ | ☐ |
| C-DB-06 | 僅永久儲存至少一位註冊玩家參與的棋局（包含註冊玩家對 AI／訪客）；DB 分配獨立於 Runtime ID 的永久 gameid。 | ☐ | ☐ |
| C-DB-07 | 儲存參賽者／名稱／類型、初始 FEN、每一步 UCI 棋步、每 Ply 雙方棋鐘、最終棋鐘、時間控制、結果、原因及時間戳記。 | ☐ | ☐ |
| C-DB-08 | 棋局／棋步／Rating 使用原子交易；失敗 Rollback，永久冪等鍵支援重試；相同重試不重複更新 Elo。 | ☐ | ☐ |
| C-DB-09 | 取得使用者／Rating／歷史／棋局／排行榜，穩定排序與分頁；正確隔離各 Rating 類別並回傳分數變化。 | ☐ | ☐ |
| C-DB-10 | 提供給單一 Server DB Worker 的同步 API；一般業務失敗使用 optional/result，系統錯誤使用 exception；獨立 API 測試。 | ☐ | ☐ |

## 圖形化使用者介面（GUI）— C

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| C-GUI-01 | 選擇 GUI Framework/Build System；C++17 Linux/WSL/WSLg；可執行 GUI 並記錄相依套件。 | ☐ | ☐ |
| C-GUI-02 | 登入／註冊／訪客／登出畫面，遮蔽密碼，顯示連線／強制登出／錯誤／重連回饋。 | ☐ | ☐ |
| C-GUI-03 | 大廳房間列表／建立／加入／私人邀請碼、時間／模式選擇、配對／取消、在線狀態、個人資料／歷史／排行榜。 | ☐ | ☐ |
| C-GUI-04 | 房間座位、準備／取消準備、玩家／觀戰者／房主／狀態、房間聊天、再戰與離房控制。 | ☐ | ☐ |
| C-GUI-05 | 互動式棋盤、拖曳棋子、棋盤方向、合法走法提示、升變選單、上一步棋／輪次、雙方棋鐘。 | ☐ | ☐ |
| C-GUI-06 | 預走棋顯示／取消、唯讀觀戰棋盤、中途加入、認輸／和棋／申請和棋及結果。 | ☐ | ☐ |
| C-GUI-07 | 歷史／回放 UI：上一步／下一步／跳轉、每步棋鐘、結果；AI 對手／難度及分析進度／PV／分數／取消／錯誤。 | ☐ | ☐ |
| C-GUI-08 | 網路／DB／AI 工作期間 GUI 保持流暢；透過 Client Interface 運作，不另建權威棋局狀態或直接操作網路。 | ☐ | ☐ |
| C-GUI-09 | Mock View State/Logic 測試及手動 GUI 情境；與 B 整合並驗證實際 Server 工作流程。 | ☐ | ☐ |

## 團隊編譯、整合與測試 — 全員

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| ALL-01 | 每人一條長期開發 Branch；你審核 PR 後合併至 main；跨模組 Contract 修改前協調；原約定開發文件使用英文（本中文版追蹤文件為使用者指定例外）。 | ☐ | ☐ |
| ALL-02 | C++17/Linux/WSL，直接使用 POSIX TCP Socket（不強制 unp.h Wrapper）；提供獨立編譯／測試指令與相依套件／授權說明；可使用 SQLite、Stockfish 及 GUI Framework。 | ☐ | ☐ |
| ALL-03 | Client 建立 Mock Server；你建立 Mock DB/Fake Engine；GUI 建立 Mock Client Model；每個模組可在其他模組尚未完成時執行測試。 | ☐ | ☐ |
| ALL-04 | 網路測試：並行 Client、分段／黏包、Partial Write、EOF/fd 重用、慢速讀取者、無效／超長訊息。 | ☐ | ☐ |
| ALL-05 | Session 測試：登入／訪客／重複登入／強制登出、每連線唯一身分、Heartbeat、期限前後重連、棋鐘持續計時、過期非同步結果。 | ☐ | ☐ |
| ALL-06 | 房間／棋局測試：多個獨立並行房間、私人房間、配對競爭、合法／非法棋步、所有特殊棋規、觀戰、再戰、超時及和棋。 | ☐ | ☐ |
| ALL-07 | DB 測試：不區分大小寫的唯一性、錯誤帳密／Injection、Dynamic Elo 門檻、回放棋鐘、Rollback、重複儲存及重啟後持久性。 | ☐ | ☐ |
| ALL-08 | Engine 測試：Handshake、難度／分析、Pipe 部分讀寫、取消、超時／崩潰、並行工作、進程清理及過期 bestmove。 | ☐ | ☐ |
| ALL-09 | 端對端整合：多個 GUI Client、帳號／大廳／配對、即時對弈、聊天、觀戰、重連、歷史／回放／Rating、AI 與分析。 | ☐ | ☐ |
| ALL-10 | 期末 Demo、可重現安裝／編譯／執行、測試結果、README 及已知限制；Git 不提交機密或編譯產物；初期不要求 CI。 | ☐ | ☐ |

## 待決策與早期構想（保留追蹤）

| ID | 決策／Backlog |
| --- | --- |
| O-01 | 精確 JSON／Envelope／欄位命名、Protocol 版本實作及 C++ API Signature；早期交接文件供參考，不凍結規格。 |
| O-02 | Dynamic K 的門檻及取整、私人房間 Rated 防濫用政策、配對 Rating 範圍擴張、房主轉移及座位／顏色政策。 |
| O-03 | 和棋邊界情況、中止棋局／雙方斷線、AI 失敗及超時時能否將死的規則；Rated 整合前決定。 |
| O-04 | Stockfish 進程上限、搜尋限制、難度映射、分析粒度、GUI Toolkit/Build System、第三方版本／授權及密碼政策。 |
| O-05 | 是否保留早期 Minimax/Alpha-Beta 自製 AI，與 Stockfish 並存。後續已確認的 AI 範圍採 Stockfish；不默默刪除原始構想。 |
| O-06 | 早期互動棋題／基礎教學／訓練、超出 Score/PV 的 Mistake/Blunder 分類、PGN 相容回放／匯出及可能的匯入、明確勝／負／和棋次數及 Rating/History 以外的玩家統計。確認是否列入承諾交付，保留於 Backlog。 |
| O-07 | 早期探索的全域／私人／觀戰聊天（超出房間聊天）、RTT 顯示、進階觀戰功能、自訂時間控制／模式。房間聊天及標準時間控制已列於正式需求。 |
| O-08 | Tournament、Daily Puzzle 與 Server Monitoring：明確提出的延伸功能，尚未確認為正式需求；必要功能驗收後再評估。 |

## 建議整合階段

1. TCP/Framing/hello/Heartbeat。
2. Authentication/Session + DB。
3. 大廳／房間／配對及 GUI 串接。
4. 棋規／棋局／棋鐘／觀戰／聊天。
5. 永久儲存／Elo／歷史／回放。
6. 斷線重連及錯誤恢復。
7. Stockfish AI／分析。
8. 完整系統 Demo 與回歸測試。

不要等到第 6 階段才開始 Reliability 單元測試。

## 來源依據

先前的 NetChess Arena 交接文件：PROJECT_SPEC、CLIENT_SPEC、DATABASE_SPEC、STOCKFISH_SPEC、PROTOCOL、DEVELOPMENT_GUIDE；後續分工與獨立開發決策，以及較早期的專題討論與提案脈絡。早期提案中尚未逐項重新確認的細節保留於待決策清單。

## 跨聊天室核對紀錄（v1.1）

本紀錄整理已檢索到的歷史討論，不保證帳號中的每個聊天室皆可存取。來源描述為檢索摘要，而非逐字對話引文。

| 歷史討論 | 已與本清單對照的範圍 |
| --- | --- |
| 2026-10-07 初始提案及 10-08 簡報 | 參考 Chess.com 的多人平台、房間／選位、PvP、特殊棋步、棋鐘、配對、重連、觀戰、Rating、回放、再戰；早期 Minimax、教學／棋題、Mistake/Blunder 分析及勝／負／和棋統計保留於 O-05/O-06。 |
| 2026-11-14–15 Repository 與 Abstraction 討論 | Session 與 Connection 的區分、Room 與 Game 的區分、棋規獨立於 Transport、大廳、對局生命週期、永久儲存、PGN 與 AI；上方現行需求取代已過時的架構建議。 |
| 2026-11-18 專案架構及 11-19 期中審查 | 單一 select Event Loop、Stateful/Server Authoritative、多人房間與動態觀戰、GUI 互動／拖曳、Premove、Heartbeat、Snapshot、Dependencies 與整合挑戰；Tournament 及 Monitoring 保留於 O-08。 |
| 2026-11-23/28 實作討論 | 直接使用 POSIX Socket、不強制 UNP Wrapper、網路採單一進程、Stockfish 子進程例外、Nonblocking Transport 與恢復；部分測試是延後而非免除。 |
| 2026-11-29 完整 Server 範圍、詳細決策及新版分工 | 不縮減為 MVP；Session/Room 生命週期、DB Worker、詳細 Protocol/Rating/Clock 基準、最新 Server+棋規 / Client+Stockfish / DB+GUI 分工；實際 Interface 保留彈性以利獨立開發。 |

### 已被取代的方案（歷史紀錄，不是平行實作需求）

- 早期探索 poll() 與 UDP：現行採 TCP + select()。不採用 fork-per-client 或 fork-per-room；Stockfish 子進程是獨立 Engine，而非網路 Worker。
- 早期 GUI 選配／TUI 與其他分工：GUI 現為必要功能，以最新分工為準；Headless Client 仍可用於測試。
- 早期使用現成 Chess Rules Library：現優先自行實作；函式庫可作 Testing Oracle／備援。
- 早期固定 Interface Contract 及詳細 Wire Schema：僅供參考，之後依實際實作統一；既有行為需求除非明確修訂，仍然有效。
- 早期里程碑／MVP 範圍：已不再是交付目標；里程碑只用於安排開發順序，不用於刪除功能。

**核對限制：** 無法存取、已刪除或未檢索到的聊天室可能包含額外構想。若後續找回任何需求，應分配穩定 ID，標記狀態與負責人，不得默默刪除。本次跨聊天室核對未修改任何實作。
