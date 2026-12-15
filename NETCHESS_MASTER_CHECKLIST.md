# NetChess Arena — 總開發與驗收清單

基準日期：2026-12-15。版本 1.6（Part 3 merged / Final Release Candidate）。保留所有需求 ID、分工及歷史驗收；未完成項目不視為已完成。

**分工：** 你（專案負責人）= Server + 共用棋規；B = Client Logic + Stockfish；C = Database + GUI。Stockfish 由 B 開發，但最終在 Server 端執行。GUI 與 Client Logic 需共同整合；全員協助系統整合。

## 使用方式

- 每項需求分別標記實作（I）與測試驗收（T）：☑ 完成／已驗收；◐ 部分完成／部分驗收；☐ 尚未完成或無足夠證據；組員本機進度未核對不等同未實作。
- 每次完成 Function/Feature 後更新 Repository 中的本文件；在勾選項目旁記錄測試指令、結果或 PR 連結。待決策事項經團隊確認後再計入正式範圍，並以固定 ID 引用需求。
- 具體 Interface 保留彈性；先前已同意的行為與數值基準，除非團隊明確修訂，仍然有效。早期交接文件僅供參考，不要求預先設計全部程式碼。
- 所有正式需求都必須實作及測試，或由團隊明確修訂，不得默默刪除功能。待決策事項另外追蹤，避免將暫時的 Brainstorming 當作已確認承諾。

## 目前狀態（2026-12-15，v1.6）

**PR #2 已合併 main `cd3195c`：Server、DB、Qt GUI 主要流程通過本機端到端測試。** 組員 B 的 Client 更新 `f87fa8d` 已由本機 RC `9e25911` 驗證 build/unit/Qt/DB 並納入 main；CLI Online 與最終 133-case regression 仍待驗收。Qt heartbeat/resume/player directory 已在 main。

## Release validation — 2026-12-15

| Version | Test | Result |
| --- | --- | --- |
| Part 3 `94df9c3` (merged as `cd3195c`) | DB unit, Server/Qt build, Part 3 TCP integration | PASS; 5/5 (20.548s) |
| Part 3 `94df9c3` | Original server slow/PID regression | 132 PASS / 0 FAIL / 1 SKIP; 133 cases, 545.141s |
| Part 3 / merged main | Visible WSLg startup and manual force logout (Part 3); integrated main build/demo | PASS |
| Local RC `9e25911` (main + `f87fa8d`; tested locally before integration) | Clean Server, Qt, CLI build | PASS |
| Local RC `9e25911` | TCP / Session / Room / Game / Matchmaking / Rating | 12/12, 11/11, 11/11, 17/17, 11/11, 10/10 groups (72/72) |
| Local RC `9e25911` | Client state / network / engine | 46/46, 17/17, 30/30 checks (93/93; Stockfish 17.1) |
| Local RC `9e25911` | DB unit and Part 3 TCP integration | PASS; 5/5 (20.779s) |
| Local RC `9e25911` | Qt mock and three-client TCP live integration | PASS; dropped connections, token rotation, live state recovery |

These are local WSL terminal results, not CI. Groups, checks and cases are distinct counts. The identity of the original Server skip is not confirmed by the supplied summary (expected midnight A92). SQLite code 5 in deliberate write-lock tests and Qt offscreen warnings are expected. The RC 133-case regression, CLI online suite including 35-second idle heartbeat, optional SFML build, compact Qt window and physical LAN acceptance are still pending. A wrong-directory invocation of the CLI suite did not execute tests.

### 最終交付清單

- [x] PR #2 合併；正式帳號、Rated、DB、History、Leaderboard、Qt 整合。
- [x] RC 納入 Client 更新並完成 Server/Qt/CLI clean build。
- [x] RC Server groups 72/72、Client checks 93/93、DB unit、Part 3 5/5、Qt mock/live PASS。
- [ ] RC CLI Online（含 35s heartbeat）及 133-case regression 最終結果。
- [x] Client 更新 `f87fa8d` 納入 main（團隊負責人決定先整合；CLI Online 與最終 Server regression 待補）。
- [x] README / Protocol / PART3 / Test map / Master Checklist、前端差異及執行指令同步。
- [ ] 三台實體機器／乾淨環境、LAN、Rated PvP、觀戰、重連及 Demo 網路確認。
- [ ] 最終簡報、Demo rehearsal、團隊確認延後範圍及交付。

延後追蹤：Active Logout、獨立未登入期限、Guest Username Validation、Stale AI Job Cleanup、完整 competing deadlines、Room Detail Preview、Periodic Clock Sync、通用 Request ID / Event Sequence / version negotiation、TLS、完整死局 solver、durable pending record crash recovery、Arena 房間銷毀後持久化。Snapshot/history 非原子跨事件恢復；registered 已提交終局可由 DB 取得，純 Guest 無永久結果。Qt 為正式交付介面，legacy CLI/SFML 不要求功能等同 Qt。

## 歷史紀錄（2026-12-10，v1.5；非現行狀態）

**Server 核心、Guest Resume、Heartbeat、Global Player Directory 與 Configurable Port 已實作；DB、正式 Client 整合及完整重連狀態恢復仍待完成。**

- 已核對 `main` [`a9d78630`](https://github.com/YuboDeng/NP_FINAL_PJ_NET_CHESS_ARENA/commit/a9d78630a33274c48cadaf2c09c0e8df7d8c75ee) 的實際新功能及 133-case 測試檔案。未獨立重跑測試。
- Session Unit Tests：開發者回報 11/11 PASS（含 expiration）。
- 126-case Token 回歸：119 PASS / 0 FAIL / 7 SKIP；另補跑 A39/A65/A66/A73/A82/A101 六項全 PASS（362.057s）。
- 129-case Heartbeat 回歸：128 PASS / 0 FAIL / 1 SKIP，541.576s。唯一 SKIP 推定 A92（午夜），未取得該項通過紀錄。
- A110–A113 玩家列表測試：開發者回報 OK；最新 133 cases 已確認存在，尚未取得完整 133-case log。
- 在 `server/` 啟動獨立測試 Server，確認 PID 與 port 後執行 `python3 tests/test_application.py --port 8080 -v -f --slow --server-pid 12345`（替換 PID）。`--slow` 已修正 decorator 問題；午夜測試另以 `NETCHESS_MIDNIGHT_TEST=1` 在 UTC+8 午夜前 15–90 秒單獨執行 A92。
- 正式 Client 每 10 秒 ping、token 保存與重連 UI 尚未驗收；B/C 本機開發進度不在此核對範圍。DB 尚未接入 `main`。

### 新增功能（v1.5）

| 功能 | 實作 / 驗收 | 行為與限制 |
|---|---|---|
| Configurable Port | ☑ / ◐ | 預設 8080，可傳入 1–65535；IPv4 bind address 仍為 INADDR_ANY。多 port 同時執行未另提供測試 log。 |
| Session Token / Guest Resume | ☑ / ☑ A102–A106 | 32 bytes 隨機 token、64 hex 字元；離線後 60s 內恢復 pid，成功時 rotation，logout/expiration 失效；registered wire login、完整 snapshot 及 missed result recovery 待完成。 |
| Heartbeat | ☑ / ☑ A107–A109（Server） | Client 每 10s ping；成功 request 更新 last_seen，30s idle deferred disconnect，從 Server 偵測起 60s session retention。正式 Client 整合未驗收。 |
| Global Player Directory | ☑ / ◐ A110–A113 | 登入後 `list_players`，在線 pid/username/status/spectatable/requires_approval；依 pid 排序，無 token 洩漏；開發者回報測試 OK，無完整 133-case log。 |

### 前輪 Room/Game 功能（v1.4）


| 功能 | 實作 / 驗收 | 行為與限制 |
| --- | --- | --- |
| Change Room Mode | ☑ / ☑ A67、A93 | 非 Arena 模式可互換、可切入 Arena，不可從 Arena 切出；房主限定、無 active game、清空 seats/queue、保留 members/settings；Arena settings 鎖定。 |
| Active Leave Room / Seat | ☑ / ☑ A94、A95 | 先認輸或依較早 timeout 結算，離開者不重新入隊，保留最終 game events；離房移除 membership，離座保留 membership。Logout 仍限制 lobby；斷線期限清理另列。 |
| Spectate a Specific Player | ☑ / ☑ A96–A98、F24 | 以已知在線 pid 尋找 active room game；公開房加入，私人房仍需審核；Direct/Training 不開放；全域玩家查詢已於 v1.5 接入；Client UI 搜尋待整合。 |
| Material-based Draw | ☑ / ☑ A99、A100 PASS；A101 已補測 PASS（完整死局仍待完成） | 雙方確定子力不足自動和棋；超時或認輸若對手確定無法將死則 outcome=draw，reason 不變。非完整 FIDE dead-position solver；斷線判負政策尚未修改。 |

### 驗收證據及剩餘差距

下表 Axx = ApplicationTests.test_xx；Fxx = FinalServerTests.test_xx。測試證據包含既有案例與本輪開發者 log，另標示歷史回報及 SKIP；未逐一驗證的子項保留部分狀態。

| 範圍／ID | 已完成或已驗證 | 尚未完成／未確認 |
| --- | --- | --- |
| S-NET-01–07 | POSIX IPv4 TCP、nonblocking、select、connid、RX/TX、partial write、MSG_NOSIGNAL、每秒 tick；RX 1 MiB、TX 4 MiB、FD_SETSIZE guard；A09–13、A24、F01、F05、F18、F20–23 | Port 已可設定，bind address 仍固定 INADDR_ANY；部分 I/O、EINTR 分支、公平性及反覆格式異常斷線未逐一驗收；Server Heartbeat 已接入 A107–109；DB I/O 延後；FD 測試不是最大登入數保證。 |
| S-PRO-01–07 | NDJSON、type/ACK/Event、結構化 error、Session 授權、FEN/UCI/Ply/Revision；A04–06、A10–16、A23、A55–57、F01、F21–22 | 無通用 request_id、event sequence、hello 協商、history 分頁、TLS；原 256 KiB frame 基準與現行 buffer 上限不同。Client 一次等待一個 ACK，以 job_id 配對非同步工作；可信測試環境使用 plain TCP。 |
| S-SES-01–08 | Guest login/logout、connection/session 綁定、60 秒保留、在線狀態、離線出隊、Ready 重設；A01–16、A29、A37、A71–72、A79、A91、F05、F19；A94/A95 主動離房離座 | Resume Token、Guest wire resume、Server Heartbeat 已接入 A102–109；A39/65/66/73/82 已補測 PASS。註冊登入、force_logout、完整 snapshot、錯過終局、active logout、完整 deadline ordering 仍待後續。 |
| S-ROOM-01–04、07–12 | 公私房、房主審核／轉讓、座位與 FIFO、Ready 開局、房間廣播與聊天、輪替、觀戰、Mode 切換；A17–38、A40–54、A57、A63–64、A67、A69、A71–72、A83–84、A93–95、F02–03 | 初次觀戰仍分別 query game_state/history，非原子 snapshot；重連再開局與過期座位清理未完整驗收；aborted 各分支未全驗收。 |
| S-ROOM-05/06/13 | Random matchmaking、queue 查詢／取消、相容時間、直接開局；A74–81、A85、F04；指定玩家觀戰 A96–98、F24 | Direct game 不自動建房；rated guest 拒絕，DB 帳號端到端 rated 未驗收；全域在線玩家查詢 A110–113 已接入；Client 篩選、房間成員預覽仍待完成。 |
| S-ROOM-14/15 | Arena streak／daily stats A63、A86；離線出隊／補位 A51、A69、A71–72；對弈中主動離房／離座結算 A94/A95 | 午夜 A92 待驗收，過期座位 A73 已補測 PASS；房間銷毀後持久化、逾期清理與 deadline 的完整原子處理未確認。 |
| S-CHESS-01–07 | Vendored Disservin chess-library，Game Manager 權威驗證、FEN/UCI、History、Undo；A55–61、A70、A77、A81、A99–100、F11–15；material-based draw 已補強 | 課程許可及版本／授權確認、所有特殊棋步、完整 dead position、Perft/Oracle 及 Client 共用棋規仍需核對；A101 已補測 PASS。 |
| S-GAME-01–03、09–12 | Active Game、獨立設定、steady_clock、Revision、合法性、Training／AI、Undo、Hint/Evaluation、取消及 stale result；A54–56、A68、F10–16、F18–19 | A65/A66/A82、A101 已補測 PASS；完整 competing-deadline 邊界仍待驗收。 |
| S-GAME-04–08、13 | move_made/game_state/game_finished、History、Draw/Claim、Resign/Rematch、終局清理、material-based draw；A55–61、A70、A77、A80–81、A87–91、A94–100、F03–04、F17 | 無每秒 clock push、event sequence、原子重連 snapshot／分頁；DB Record/冪等寫入與 rated 未接入；完整死局、deadline 及多人 aborted 分支未完全驗收，A101 已補測 PASS。 |
| S-INT-01/02/06/09/10 | Application 協調 Manager、Event Loop 所有權、記憶體 rating 核心與結算入口 | DB Worker、Pending Record、永久 ID、版本化持久化與錯誤重試延後。 |
| S-INT-03/04/07/08 | Stockfish 非阻塞 pipes/select、有限 queue、取消、回收、崩潰恢復；白方視角 cp/mate、PV、賽後分析、獨立 job snapshot／routing；F10–18、F20、F23 | 無 streaming progress；archive 僅記憶體最近 128 局（非 aborted、最多 2048 ply）；回傳型別與引用生命週期未全面獨立驗收。 |
| S-INT-05、ALL-01–14 | Server 已可獨立編譯測試，README/Protocol 更新；129-case 128 PASS / 1 SKIP；最新共 133 cases | Client/GUI/DB 端對端整合、Mock、完整系統驗收及 Demo 未核對。 |
| B-ENG-01–08 | fork/exec/pipe、UCI handshake、兩個 engine、Skill Level 0–20、bestmove/info、四種 Job purpose、cancel/timeout/restart；F10–18、F20 | DB Worker 整合時檢查多執行緒 fork 安全；任意 FEN、streaming progress、模擬 UCI、獨立引擎測試與各 timeout/shutdown 分支未全面驗收。 |

### v1.5 歷史交付清單（非現行待辦）

- [x] 前版 Server 核心、Stockfish 整合、Fix 1–7 與交接文件已提交 main。
- [x] 本輪 Change Room Mode、Active Leave Room/Seat、Spectate Player 與 material-based draw 開發；A93–A100、F24 PASS。
- [x] 新版 121 項測試中 114 PASS / 0 FAIL / 7 SKIP；所有 FinalServerTests 通過。
- [x] A101 及其他五項 slow cases 補跑全 PASS；A92 午夜待驗收。
- [x] v1.5 Server 程式及測試已提交 main（a9d78630）。
- [ ] 提交 v1.5 README / Protocol / Checklist 更新；同步 Client Developer，確認新 ACK/Event 契約。
- [ ] **延後：** DB Worker、Registered Login/Register、Rating/Persistence、History Pagination、Leaderboard/Profile。
- [x] Server Heartbeat、Resume Token、Guest 基本重連、Global Player Directory、Configurable Port。
- [ ] 完整 Session/Room/Game/History Snapshot、Missed Game Result Recovery、Completed Game/History Query、Active Logout、Room Detail Preview、Periodic Clock Synchronization。
- [ ] Duplicate Login/Force Logout、完整斷線 Deadline、獨立未登入期限、Guest Username Validation、Stale AI Job Cleanup。
- [ ] 核對 B/C 分支及接口，完成 Client/GUI/DB 與 Server 端到端整合。
- [ ] 團隊確認原始完整需求與現行交付差距；TLS、通用 Request ID、版本協商、完整 dead-position solver 等不默默刪除。
- [ ] 完成期末 Demo、簡報及最終系統驗收。

上列為 v1.5 歷史記錄；現行交付以 v1.6 清單為準。下方需求表依整合版證據更新。

## Server 網路層 — 你

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| S-NET-01 | 使用 POSIX TCP Socket，bind/listen/accept，位址與 Port 可設定；Nonblocking Descriptor；SO_REUSEADDR。 | ◐ | ◐ |
| S-NET-02 | 單一 Server 進程、單一 select 網路 Event Loop；不採用 fork-per-client；各連線有獨立 RX/TX Buffer，fd 被重複使用時仍有穩定的 connid。 | ☑ | ◐ |
| S-NET-03 | 處理 TCP Byte Stream 的 Framing：訊息分段、黏包、Partial Write 與待傳送訊息緩衝。 | ☑ | ◐ |
| S-NET-04 | 處理 EOF、EINTR、EAGAIN、錯誤、SIGPIPE 與 Descriptor 清理，不影響其他 Client。 | ☑ | ◐ |
| S-NET-05 | 限制 Frame/RX/TX 大小，防止超出 FD_SETSIZE，公平且有限度地處理各連線，對過慢或格式異常的 Client 斷線。 | ◐ | ◐ |
| S-NET-06 | 即使沒有收到資料，select 也能透過定時喚醒處理 Heartbeat、棋鐘超時、重連期限、DB 結果及 Engine I/O。 | ◐ | ◐ |
| S-NET-07 | 支援多個並行 Client 及獨立房間，廣播限於對應房間；網路 Event Loop 不執行會阻塞的 DB 或 Engine 呼叫。 | ☑ | ☑ |

## Application Protocol 與共用資料表示 — 你 + B

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| S-PRO-01 | 統一 TCP/UTF-8 Framing 與訊息序列化；原基準為 NDJSON、每筆訊息上限 256 KiB、歷史資料分頁；實際 Wire Format 可再修改。 | ◐ | ◐ |
| S-PRO-02 | 支援 Request、對應的 Response、多個同時等待回覆的 Request、Server 主動發送的非同步 Event，以及可供程式判讀的結構化錯誤。 | ◐ | ◐ |
| S-PRO-03 | Protocol 版本協商（原基準為 hello）；處理格式異常訊息、驗證欄位，對重複違規或超過大小限制的連線斷線。 | ◐ | ◐ |
| S-PRO-04 | 使用 Server 管理的 Connection/Session 綁定進行驗證及授權；不可直接相信 Client 自稱的玩家身分。 | ☑ | ☑ |
| S-PRO-05 | 統一 Runtime ID 與永久 ID（分離）、Optional ID、FEN/UCI、Ply、毫秒棋鐘、Position Revision 與 Event Sequence；保留現有各 Header 型別定義，僅必要時協調共用介面，不強制 types.hpp。 | ◐ | ◐ |
| S-PRO-06 | 使用 Game ID + 單調 Position Revision 驗證走棋；Event Sequence 用於事件排序／去重；Ply 可因 Practice Undo 減少；過期 Request 拒絕，必要時完整 Snapshot 恢復；不盲目重送改變狀態的 Request。 | ◐ | ◐ |
| S-PRO-07 | Plain TCP 僅用於可信的開發／展示環境及測試帳密；Log 不記錄帳密或 Token；部署至不可信網路前必須使用 TLS。 | ◐ | ☐ |

## 帳號、Session 與斷線重連 — 你（DB/Client 協助）

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| S-SES-01 | 透過 DB 註冊及登入，支援訪客登入、登出及 Session 生命週期；唯一 playerid、可選的永久 userid 與可選的 connid。 | ◐ | ◐ |
| S-SES-02 | 每條 Connection 僅綁定一個身分，每個註冊帳號僅有一個有效綁定；重複登入接管、force_logout，撤銷舊連線權限。 | ☑ | ☑ |
| S-SES-03 | 玩家在線狀態及活動狀態（大廳、配對中、對弈、觀戰、斷線），向相關 Client 發送一致的狀態更新。 | ◐ | ◐ |
| S-SES-04 | 安全隨機 Resume Token；接管／重連時撤銷或更新舊 Token，拒絕無效或過期 Token。（Guest/registered wire 已接入；帳號接管及 token rotation 已驗收。） | ☑ | ☑ |
| S-SES-05 | Client 每 10 秒 Ping；30 秒未收到有效訊息即判定斷線；從 Server 偵測斷線起保留 60 秒重連期限（先前已確認）。 | ☑ | ☑ |
| S-SES-06 | 非預期斷線保留 Session、房間成員／座位及 pid；排隊者立即移出房間 Waiting Queue，不保留順位；重連恢復最新 Session/Room/Game Snapshot（含歷史與棋鐘），不恢復過期棋局。 | ◐ | ◐ |
| S-SES-07 | 斷線棋鐘繼續；以最早有效棋鐘超時或 60 秒斷線期限結算，雙方斷線亦同；主動登出／離房／離座依認輸流程；重連及登入接管不得被舊連線 disconnect 誤傷。 | ◐ | ◐ |
| S-SES-08 | 支援閒置、房間內與對弈中的重連；清理過期保留座位、配對佇列及 Session；拒絕過期的非同步 DB 結果。 | ◐ | ◐ |

## 大廳、房間與配對 — 你

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| S-ROOM-01 | 公開與私人房間皆列入列表並可查詢成員；建立／加入／離房；私人房間由房主審核加入申請（不使用邀請碼或密碼），未批准者不得接收棋局或房間內訊息。 | ☑ | ☑ |
| S-ROOM-02 | 每位玩家最多一個房間；建立者只成為房主與成員，不自動入座；最多兩位參賽者，座位不預分黑白；雙方 Ready、在線且無 Active Game 自動開局，開局隨機分色。 | ☑ | ☑ |
| S-ROOM-03 | 每個 Room 同時最多一場正式棋局，Server 支援多個獨立 Room/Game 並行；觀戰者可中途加入，先完整 Snapshot 後有序增量更新；無固定觀戰上限，仍受全域資源限制。 | ◐ | ◐ |
| S-ROOM-04 | 棋局中禁止換位、MANUAL 指派、改 Mode/Settings；觀戰、排隊與房主轉讓仍可；棋局後依模式輪替並重設 Ready；房主可主動轉讓，離房後從剩餘成員選任，空房刪除；斷線保留成員資格至期限。 | ☑ | ◐ |
| S-ROOM-05 | 隨機休閒配對及依 Rating 配對；配對相容的時間控制及模式；隨等待時間擴大 Rating 範圍。 | ☑ | ☑ |
| S-ROOM-06 | 加入／取消／查詢配對佇列；不可重複排隊或同時加入房間；原子化配對、自動建房並開局（先前建議方案）。 | ◐ | ◐ |
| S-ROOM-07 | 房間聊天、限定範圍廣播、成員及連線狀態通知；不同房間的資料不可互相洩漏。 | ☑ | ☑ |
| S-ROOM-08 | CASUAL 自由入離座；MANUAL 房主指定兩位不同成員；ARENA/ROTATION 使用 FIFO Queue，禁止座位與 Queue 重疊；join_queue、leave_seat、leave_room、finish_game 共用 fill_seats helper。 | ☑ | ☑ |
| S-ROOM-09 | ARENA 勝者留座、敗者成為觀戰者且不自動回 Queue（可主動重排）；和棋雙方留座；ROTATION 正常終局雙方回 Queue 尾端再補位；CASUAL/MANUAL 正常終局留座；新一輪 Ready 全 false；Aborted 不輪替。 | ☑ | ◐ |
| S-ROOM-10 | Ready 表示願意進行下一局而非指定對手；換入新玩家為 false、離座保留另一人 Ready；MANUAL 重新指派、改 Mode/Settings、終局重設；雙方 Ready 但有人離線則重連時重新嘗試開局。 | ◐ | ◐ |
| S-ROOM-11 | 私人房間加入申請、批准、拒絕、取消、房主查詢；Application 驗證 requester 對同一目標 rid 的權限（尤其 assign_players），Room Manager 驗證成員與狀態。 | ☑ | ☑ |
| S-ROOM-12 | Room 保存下一局 Settings；無進行中棋局時可改 Mode/Settings；改 Mode 清空座位及 Queue 並重設 Ready；Game 建立後使用獨立副本；維護 Room current_game 與 Game Manager 的一致性。v1.4：非 Arena 可互換或切入 Arena，Arena 不可切出、不可改 Settings。 | ☑ | ☑ |
| S-ROOM-13 | 房間詳情與成員查詢、房間／在線玩家搜尋及篩選排序（可 Client 端）、指定正在對弈玩家觀戰；遵循私人房間審核與單房間限制。 | ◐ | ◐ |
| S-ROOM-14 | ARENA Current Champion、Win Streak、Highest Win Streak、Daily Champion、Total Defenses；Aborted 不計勝負、不變更連勝；跨日及房間銷毀後統計政策見 O-02。 | ◐ | ◐ |
| S-ROOM-15 | 主動離座／離房與逾期清理時，先結算並排除離開者，再執行輪替與補位，避免 ROTATION 將離開者重新入隊；斷線期間已入座者保留座位至期限。 | ◐ | ◐ |

## 權威棋規 — 你（與 B 共用）

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| S-CHESS-01 | 先確定獨立 Chess Position 介面，再依進度決定自製棋規或成熟 Library；進度充裕時自行實作、Library 作 Oracle；進度不足時採 Library（候選 Disservin/chess-library，需確認課程許可、版本、授權及正式棋規覆蓋）；不要求 Chess960。 | ◐ | ◐ |
| S-CHESS-02 | 棋盤狀態、輪次、棋子移動、路徑、吃子、合法棋步生成、攻擊／將軍偵測及 King 安全性。 | ☑ | ◐ |
| S-CHESS-03 | 王車易位（權利、被攻擊限制及車移動）、吃過路兵、四種升變選擇（包含非后的升變）。 | ◐ | ☐ |
| S-CHESS-04 | 正式棋規：將死、逼和、死局自動結束；三次重複及 50 步需有效 Claim（含預定合法走法），五次重複及 75 步自動和棋（將死優先）；協議和棋；不能以簡化子力不足完全替代死局／超時可將死判定。 | ◐ | ◐ |
| S-CHESS-05 | 正確判斷重複局面（易位權利及合法吃過路兵的可能性），FEN 解析／序列化、UCI 棋步、歷史重建及回放。 | ◐ | ◐ |
| S-CHESS-06 | 獨立棋規測試及 Perft/Oracle 比對；測試特殊棋步、牽制、將軍、和棋及非法棋步。 | ◐ | ◐ |
| S-CHESS-07 | 棋規介面獨立於網路、玩家身分、房間、棋鐘與 DB；初始化、合法走法、套用走法、回合、終局、FEN、歷史重建／Undo；Client/Server 共用棋規能力，Server 獨立驗證。 | ◐ | ◐ |

## 即時棋局生命週期與棋鐘 — 你

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| S-GAME-01 | Game Manager 統一持有 Active Games，以 Runtime gameid 索引；多人 Game 保存 roomid，Training 無 roomid；Human 與 AI Participant 分離，AI 無 Session；初始化棋盤、顏色、歷史及獨立 Settings 副本。 | ☑ | ☑ |
| S-GAME-02 | 多人 1/3/5/10 分鐘、無加秒；Training 另可不限時。Server 使用 steady_clock、雙方剩餘毫秒及 Turn Timestamp，以實際 elapsed time 判定；不限時跳過棋鐘超時但仍有重連期限。 | ☑ | ◐ |
| S-GAME-03 | 驗證參賽資格、回合、Game ID、Position Revision、棋鐘與合法性；過期／非法走法不更新正式棋盤或切換回合，棋鐘仍繼續。 | ☑ | ☑ |
| S-GAME-04 | 接受棋步後向雙方玩家（含走棋者）及所有觀戰者廣播；每步棋及每秒同步棋鐘。 | ◐ | ◐ |
| S-GAME-05 | 統一 Game Manager 結算，Outcome 與 Termination Reason 分離；將死、和棋、認輸、超時、斷線期限、Aborted；依有效 Deadline 排序及正式超時可將死規則，棋局只結算一次。 | ◐ | ◐ |
| S-GAME-06 | 提議／接受／拒絕和棋；正式 Draw Claim（含預定合法走法、驗證與線上錯誤申請處置）；結果與原因、最終棋鐘；再戰請求／回覆。 | ◐ | ◐ |
| S-GAME-07 | 初次觀戰／重連提供完整 Snapshot（Current/Initial FEN、UCI 歷史、每步雙方棋鐘、Ply、Revision、Event Sequence、參賽者、Settings、最新棋鐘、和棋及在線狀態）；後續增量更新，過大歷史分批。 | ◐ | ◐ |
| S-GAME-08 | 產生唯一冪等鍵與完整 Completed Game Record；Application 交付 DB Worker 並保留 Pending Record 至成功，棋局結束即通知 Client；記憶體 Rating 立即更新，持久化後取得永久 ID。 | ◐ | ◐ |
| S-GAME-09 | Training 內 AI 使用同一棋規與棋鐘；比對 Game ID、Position Revision、Search Request ID、搜尋目的及仍有效的回合；忽略過期結果。 | ☑ | ☑ |
| S-GAME-10 | 區分 Multiplayer、AI Challenge、Assisted Practice；Training 獨立於 Room Manager，共用 Game Manager；僅 Lobby 玩家可開始且進行中不得加入多人房間，不開放訓練觀戰；每個人同時最多一場棋局。 | ☑ | ☑ |
| S-GAME-11 | AI Challenge 為無輔助對弈；Assisted Practice 支援主動 Hint/Evaluation 與 Active Game Undo；Undo 回到上一次人類走棋前，恢復歷史棋鐘、棋盤及完整棋規狀態，截斷有效歷史並增加 Revision；終局後只能 Replay/Analysis。 | ☑ | ☑ |
| S-GAME-12 | Practice 僅人類回合可請求 Hint/Evaluation，每局同時最多一項搜尋；Hint 不修改正式棋盤；走棋、Undo 或終局取消／隔離舊搜尋並同步 Snapshot。 | ☑ | ☑ |
| S-GAME-13 | Aborted 不計勝負、不更新 Rating 或擂主／連勝；多人保留座位、重設 Ready、不執行正常輪替；記錄原因，保存政策見 O-03。 | ◐ | ◐ |

## Server 整合與協調 — 你

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| S-INT-01 | 以單一專用 Worker Thread 整合同步 DB API；有限容量的工作／完成佇列、Event Loop 喚醒機制及安全關閉。 | ☑ | ◐ |
| S-INT-02 | Session/Room/Game/Socket 的狀態由 Event Loop 管理；驗證非同步完成結果的身分；已完成的永久儲存不因斷線失效。 | ◐ | ◐ |
| S-INT-03 | Stockfish 非阻塞 stdin/stdout Pipes 加入 select；限制並行 Engine 進程數、排隊或拒絕超載，處理 partial I/O、取消／回收、過期結果及 FD_SETSIZE。 | ☑ | ☑ |
| S-INT-04 | 整合賽後分析資料取得、排程、進度、結果與取消；統一分數視角，傳送 PV/Best Move。 | ◐ | ◐ |
| S-INT-05 | 僅在必要時統一實際 Interface；與 B/C 協調、逐步整合，解決編譯及執行時不相容。 | ◐ | ◐ |
| S-INT-06 | Application 作為中間人；各 Manager 不直接操作彼此，Game 使用棋規；Room 驗證自身條件、Application 驗證身分／在線／互斥／Rated 資格，Game 建立，Room 綁定失敗則撤銷未公布棋局。統一結算交付紀錄、輪替及廣播。 | ◐ | ◐ |
| S-INT-07 | 簡單查詢 bool/optional，需要具體錯誤原因的操作 Result Object，系統錯誤 exception；Snapshot 或短期 Const Reference 讀取，非同步工作持有獨立資料副本，不保存跨 Event Loop 的失效引用。 | ☑ | ◐ |
| S-INT-08 | Application 決定廣播對象，Room 提供 pid、Session 提供在線 connid，TCP Server 寫入 TX Buffer；Training 只通知本人；保持正式棋局與觀戰分析隔離。 | ☑ | ☑ |
| S-INT-09 | Rating Cache 以永久 userid 與 Rating 類別管理，記憶體先更新 Rating 及對局數，下一局立即使用；DB 非同步依序持久化、版本檢查、重試冪等；登出重登入及舊 DB Result 不得回退未同步的 Rating。 | ☑ | ☑ |
| S-INT-10 | DB 寫入失敗保留 Pending Record，有限次非阻塞重試並回報失敗；成功前不丟棄紀錄；DB 持續故障與崩潰恢復策略見 O-09。 | ◐ | ☑ |

## Client 網路與邏輯 — B

此表評估正式 Qt + 共用 Client Logic，不表示 legacy CLI/SFML 具有 DB UI。Qt heartbeat/resume 已驗收；legacy RC Online Test 尚待完成。無通用 Event Sequence/Handshake 等仍為部分完成。

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| B-CLI-01 | 直接使用 POSIX TCP Socket，位址／Port 可設定；Nonblocking 或獨立網路 Thread；GUI 不得因網路而阻塞。 | ☑ | ☑ |
| B-CLI-02 | 處理部分讀寫、訊息分段／黏包、驗證、有限 Buffer、並行 Request 配對、非同步 Event 及超時。 | ◐ | ◐ |
| B-CLI-03 | 連線／Handshake／驗證狀態、註冊、登入、訪客、登出、force_logout 及錯誤傳遞。 | ◐ | ☑ |
| B-CLI-04 | 大廳／房間／配對／玩家／觀戰狀態；公開加入及私人房間申請／審核、四種 Room Mode、房主操作、座位、Ready、排隊、配對與聊天操作／Event。 | ☑ | ◐ |
| B-CLI-05 | 維護 Server 權威棋盤本地副本；Game ID/Position Revision/Ply/Event Sequence；完整 Snapshot 恢復、去重與重新同步；不擅自正式提交走法。 | ◐ | ◐ |
| B-CLI-06 | 使用共用棋規預覽合法走法、選擇合法升變、顯示上一步棋；最終合法性及結果由 Server 決定。 | ☑ | ◐ |
| B-CLI-07 | Client-side Premove：儲存／顯示／取消，對手更新後重新驗證，清除過期預走棋，僅傳送合法且仍適用的棋步。 | ☑ | ☑ |
| B-CLI-08 | 本地棋鐘推算及重新同步；開局／終局、認輸／離房確認、和棋 Offer/Accept/Decline/Claim（含預定走法）、再戰、中途觀戰；正式觀戰棋盤唯讀，分析副本另行維護。 | ☑ | ◐ |
| B-CLI-09 | Heartbeat、Token 重連及有限重試；從完整 Snapshot 恢復 UI；使舊 Session 及待處理操作失效。 | ◐ | ◐ |
| B-CLI-10 | 查詢歷史／排行榜／個人資料及分頁；使用獨立棋盤本地回放，支援逐步與跳轉、已記錄棋鐘及結果。 | ☑ | ☑ |
| B-CLI-11 | 獨立 Training Camp：AI Challenge 與 Assisted Practice、難度／顏色／時間（含不限時）、再戰、分析請求／進度／取消／結果與失敗處理；不與多人房間並存。 | ◐ | ◐ |
| B-CLI-12 | 提供 GUI 使用的操作、View State 及 Event；Mock Server 與 Headless Client 測試；與 C 協調 GUI 整合。 | ☑ | ☑ |
| B-CLI-13 | Interactive Spectating：Live Board 與個人 Analysis Board 分離；分析期間持續接收正式走棋，可從任意歷史局面建立完整棋規副本、自由模擬合法走法、Undo/Redo、Return to Live；分析走法絕不送成正式 Move Request。 | ☑ | ☑ |
| B-CLI-14 | Training Practice 支援 Undo 後完整 Snapshot／棋鐘恢復、主動 Hint/Evaluation、搜尋狀態與取消、Revision 防過期；Challenge 禁止輔助；訓練期間禁止加入多人房間。 | ☑ | ◐ |
| B-CLI-15 | 支援房間詳情／成員／玩家查詢、搜尋篩選、指定玩家觀戰、房主轉讓及 ARENA/ROTATION Queue/Champion 狀態；斷線排隊順位不恢復。 | ◐ | ◐ |
| B-CLI-16 | History 查詢與 Replay 支援 PvP/AI Challenge/Practice 分類、Practice 輔助使用次數、Rating 更新及持久化失敗狀態；與 GUI View State 對接。 | ☑ | ◐ |

## Stockfish 模組（在 Server 端執行）— B

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| B-ENG-01 | 透過 fork/exec/pipe 啟動 Stockfish，安全繼承 Descriptor，父進程 Pipe 非阻塞；安全處理多執行緒環境下的 fork。 | ◐ | ◐ |
| B-ENG-02 | UCI Handshake：uci/uciok、isready/readyok；支援可用 Options、難度與搜尋參數。 | ☑ | ☑ |
| B-ENG-03 | 緩衝逐行解析及 Partial Write；FEN 局面加 UCI 歷史，非同步 go/search，解析 bestmove。 | ☑ | ◐ |
| B-ENG-04 | 解析 Depth、cp/mate 分數、Best Move 與 PV；提供分析輸出、分數視角及進度；支援可調難度。 | ◐ | ◐ |
| B-ENG-05 | 取消／stop、隔離過期輸出、處理超時、Broken Pipe、子進程崩潰、無效執行檔與無合法棋步。 | ◐ | ◐ |
| B-ENG-06 | 多個獨立 Engine Instance，Job ID / Game ID / Position Revision / Search Request ID；每場 Training 同時一項搜尋，資源限制；不阻塞網路、不產生殭屍進程，安全關閉與回收。 | ◐ | ◐ |
| B-ENG-07 | 使用模擬 UCI 子進程及真實 Stockfish 測試；提供獨立編譯／執行／測試說明。 | ◐ | ◐ |
| B-ENG-08 | 區分 AI_MOVE、HINT、EVALUATION、POST_GAME_ANALYSIS 搜尋目的；每局 Training 一項搜尋，stop 後隔離／排空舊搜尋輸出再開始新搜尋；暴露非阻塞 FD 及所需讀寫事件供 Server select 整合。 | ◐ | ◐ |

## Database 與 Rating — C

本分支在 Linux 執行 `make -C database test`、`python3 server/tests/test_rating.py`（10/10）、`python3 tests/test_part3.py`（5/5）通過。各 ID 對應案例見 [Part 3 測試表](docs/PART3_TESTS.md)。C-DB-12 已按模式分類並記錄輔助使用次數。ARENA 擂主資料目前限房間存續期間，銷毀後保存規則待 O-02 決定。

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| C-DB-01 | SQLite Schema 初始化、Migration／外鍵／Constraints、Prepared Statements、RAII 資源清理、永久儲存及重啟恢復。 | ☑ | ☑ |
| C-DB-02 | 註冊／驗證／取得使用者；ASCII Username 3–20 字元，僅英文字母、數字、底線；不區分大小寫的唯一鍵，保留顯示時的原始拼寫。 | ☑ | ☑ |
| C-DB-03 | 使用成熟的加鹽密碼雜湊及安全驗證；不存明文密碼、不自製密碼學；訪客與 AI 無註冊帳號資料列。 | ☑ | ☑ |
| C-DB-04 | 獨立 Bullet/Blitz/Rapid Rating，初始值 1200；1 分鐘 Bullet、3/5 分鐘 Blitz、10 分鐘 Rapid；K-factor 依 Rating 及該類別對局數動態調整。 | ☑ | ☑ |
| C-DB-05 | 僅兩位不同註冊玩家且選擇 Rated 才計分；Casual／訪客／AI 棋局均不更新 Elo。 | ☑ | ☑ |
| C-DB-06 | 至少一位註冊玩家的棋局永久儲存，包括 AI Challenge、Assisted Practice 與訪客對註冊玩家；DB 分配獨立於 Runtime ID 的永久 ID；Training 不更新 Elo。 | ☑ | ☑ |
| C-DB-07 | 儲存參賽者／名稱／類型、Game Context、Settings、初始 FEN、每 Ply UCI 與雙方棋鐘、最終棋鐘、Outcome/Reason、時間戳記；Practice 保存最後有效走法及 Undo/Hint/Evaluation 次數。 | ☑ | ☑ |
| C-DB-08 | 棋局／棋步／Rating 使用原子交易；失敗 Rollback，永久冪等鍵支援重試；相同重試不重複更新 Elo。 | ☑ | ☑ |
| C-DB-09 | 取得使用者／Rating／歷史／棋局／排行榜，穩定排序與分頁；正確隔離各 Rating 類別並回傳分數變化。 | ☑ | ☑ |
| C-DB-10 | 提供給單一 Server DB Worker 的同步 API；一般業務失敗使用 optional/result，系統錯誤使用 exception；獨立 API 測試。 | ☑ | ☑ |
| C-DB-11 | Memory-first Rating 的持久化介面：接收有序、版本化的結算及最新 Rating／Rated Game Count，原子寫入棋局與 Rating，冪等重試，防止舊更新覆蓋新值；支援 Pending Record 錯誤回報。 | ☑ | ☑ |
| C-DB-12 | 區分 Multiplayer、AI Challenge、Assisted Practice 歷史與統計；保存有效棋譜及輔助使用次數；ARENA 統計持久化範圍依 O-02 確認。 | ◐ | ◐ |

## 圖形化使用者介面（GUI）— C

本分支使用 Qt 6 Widgets，`make -C gui test` 與 `python3 tests/gui_live.py` 通過。後者在 Linux 上以三個 Qt 視窗和真實 TCP 連線執行，使用 offscreen 平台。各 ID 的自動測試和手動驗收步驟見 [Part 3 測試表](docs/PART3_TESTS.md)。WSLg 已實際啟動，Force Logout 已人工驗收；跨機器、小視窗及尚未逐一操作的 UI 路徑待驗收。

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| C-GUI-01 | 選擇 GUI Framework/Build System；C++17 Linux/WSL/WSLg；可執行 GUI 並記錄相依套件。 | ☑ | ☑ |
| C-GUI-02 | 登入／註冊／訪客／登出畫面，遮蔽密碼，顯示連線／強制登出／錯誤／重連回饋。 | ☑ | ◐ |
| C-GUI-03 | 大廳房間列表／建立／公開加入／私人房主審核、時間與四種模式設定、配對／取消、在線狀態、房間及玩家搜尋、個人資料／歷史／排行榜。 | ☑ | ◐ |
| C-GUI-04 | 房間座位、準備／取消準備、玩家／觀戰者／房主／狀態、房間聊天、再戰與離房控制。 | ☑ | ◐ |
| C-GUI-05 | 互動式棋盤、拖曳棋子、棋盤方向、合法走法提示、升變選單、上一步棋／輪次、雙方棋鐘。 | ☑ | ◐ |
| C-GUI-06 | Premove 顯示／取消、正式唯讀觀戰棋盤、中途加入；認輸／離座離房確認、和棋 Offer/Accept/Decline/Claim（含預定走法）、結果及結束原因。 | ☑ | ◐ |
| C-GUI-07 | 歷史／回放 UI：上一步／下一步／跳轉、每步棋鐘、結果、PvP/AI/Practice 分類；分析進度／PV／分數／取消／錯誤。 | ☑ | ◐ |
| C-GUI-08 | 網路／DB／AI 工作期間 GUI 保持流暢；透過 Client Interface 運作，不另建權威棋局狀態或直接操作網路。 | ☑ | ◐ |
| C-GUI-09 | Mock View State/Logic 測試及手動 GUI 情境；與 B 整合並驗證實際 Server 工作流程。 | ☑ | ◐ |
| C-GUI-10 | Interactive Spectating UI：Live/Analysis 切換、歷史局面選擇、自由分析棋盤、Undo/Redo、Return to Live；清楚標示副本而非正式棋局。 | ☑ | ☑ |
| C-GUI-11 | Training Camp 入口、Challenge/Practice 選擇、AI 難度、顏色、時間控制／不限時、再戰；Practice 顯示 Undo、Hint、Evaluation 及搜尋／棋鐘恢復，Challenge 不提供輔助。 | ☑ | ◐ |
| C-GUI-12 | 四種模式、房主指派／轉讓、私人申請審核、Queue 狀態、ARENA 擂主與統計；顯示斷線、Ready、Rating/儲存狀態，確認主動離開對弈將認輸。 | ☑ | ◐ |

## 團隊編譯、整合與測試 — 全員

| ID | 需求 | 實作 (I) | 測試 (T) |
| --- | --- | :---: | :---: |
| ALL-01 | 每人一條長期開發 Branch；你審核 PR 後合併至 main；跨模組 Contract 修改前協調；原約定開發文件使用英文（本中文版追蹤文件為使用者指定例外）。 | ☐ | ☐ |
| ALL-02 | C++17/Linux/WSL，直接使用 POSIX TCP Socket（不強制 unp.h Wrapper）；提供獨立編譯／測試指令與相依套件／授權說明；可使用 SQLite、Stockfish 及 GUI Framework。 | ◐ | ◐ |
| ALL-03 | Client 建立 Mock Server；你建立 Mock DB/Fake Engine；GUI 建立 Mock Client Model；每個模組可在其他模組尚未完成時執行測試。 | ☐ | ☐ |
| ALL-04 | 網路測試：並行 Client、分段／黏包、Partial Write、EOF/fd 重用、慢速讀取者、無效／超長訊息。 | ◐ | ◐ |
| ALL-05 | Session 測試：登入／訪客／重複登入／強制登出、每連線唯一身分、Heartbeat、期限前後重連、棋鐘持續計時、過期非同步結果。 | ◐ | ◐ |
| ALL-06 | 房間／棋局測試：多個獨立並行房間、私人房間、配對競爭、合法／非法棋步、所有特殊棋規、觀戰、再戰、超時及和棋。 | ◐ | ◐ |
| ALL-07 | DB 測試：不區分大小寫的唯一性、錯誤帳密／Injection、Dynamic Elo 門檻、回放棋鐘、Rollback、重複儲存及重啟後持久性。 參見 [DB 與 TCP 測試](docs/PART3_TESTS.md)。 | ☑ | ☑ |
| ALL-08 | Engine 測試：Handshake、難度／分析、Pipe 部分讀寫、取消、超時／崩潰、並行工作、進程清理及過期 bestmove。 | ◐ | ◐ |
| ALL-09 | 端對端整合：多個 GUI Client、帳號／大廳／配對、即時對弈、聊天、觀戰、重連、歷史／回放／Rating、AI 與分析。 | ☑ | ◐ |
| ALL-10 | 期末 Demo、可重現安裝／編譯／執行、測試結果、README 及已知限制；Git 不提交機密或編譯產物；初期不要求 CI。 | ◐ | ◐ |
| ALL-11 | 整合測試：四種模式輪替、私人審核／授權目標一致、斷線移出 Queue、離房認輸原子流程、雙方斷線 Deadline、Aborted 留座、Training/Room 互斥。 | ◐ | ◐ |
| ALL-12 | 整合測試：Analysis Board 與 Live Board 隔離、歷史局面／重連 Snapshot、Revision 與過期 Request、正式和棋與超時、Practice Undo 恢復棋鐘及取消過期 Stockfish 搜尋。 | ◐ | ◐ |
| ALL-13 | 整合測試：連續 Rated Game 立即使用最新記憶體 Rating、DB 延遲／失敗／重試／版本／登出重登入；Training History 與 Elo 隔離。 | ☑ | ☑ |
| ALL-14 | 棋規進度 checkpoint：先固定必要棋規介面，評估自製正確性與剩餘整合時間；必要時及早切換成熟 Library，確認課程許可與授權，保留驗收測試。 | ◐ | ◐ |

## 待決策與早期構想（保留追蹤）

| ID | 決策／Backlog |
| --- | --- |
| O-01 | 精確 JSON／Envelope／欄位命名、Protocol 版本實作及 C++ API Signature；早期交接文件供參考，不凍結規格。 |
| O-02 | Dynamic K 門檻及取整、私人房間 Rated 防濫用、配對 Rating 範圍擴張、ROTATION 同時回隊順序、Daily Champion 截止與跨日、房間銷毀後 ARENA 統計保存；房主／座位／隨機顏色已移至 S-ROOM 正式需求。 |
| O-03 | 正式和棋及 Deadline、Aborted 主政策已確認；仍需定義錯誤 Claim 的線上棋鐘處置、完全相同 Deadline 的 tie-break（建議棋鐘優先）、AI 失敗是否 Aborted、Aborted Record 保存政策、正式死局判定的可行實作。 |
| O-04 | Stockfish 進程上限、搜尋限制、難度映射、分析粒度、GUI Toolkit/Build System、第三方版本／授權及密碼政策。 |
| O-05 | 是否保留早期 Minimax/Alpha-Beta 自製 AI，與 Stockfish 並存。後續已確認的 AI 範圍採 Stockfish；不默默刪除原始構想。 |
| O-06 | Training Camp 已列入正式需求；棋題、開局練習、基礎教學、Custom FEN、完整 Variation Tree、Mistake/Blunder 分類、PGN 匯入／匯出、額外勝負和統計仍屬 Backlog。 |
| O-07 | 全域／私人／觀戰專屬聊天、RTT、Predict the Next Move、Multiple Analysis Variations、自訂時間／模式、Club 多桌房間；個人分析棋盤已列正式需求。對弈中避免平台提供觀戰分析或 AI 輔助給正式參賽者，具體聊天隔離政策待確認。 |
| O-08 | Tournament、Daily Puzzle 與 Server Monitoring：明確提出的延伸功能，尚未確認為正式需求；必要功能驗收後再評估。 |
| O-09 | Secondary Index（pid→rid、cid→pid、uid→pid 等）、Durable Pending Record/Recovery Log、DB 持續故障時是否暫停 Rated Game、重試上限及退避政策、棋規切換具體日期：待依實際進度決定。 |

## 建議整合階段（Part 8.4）

以完整 Human vs Human 對弈為第一條整合路徑；優先級不等於刪除正式需求。B/C 可依 Contract、Mock 平行開發。

| Phase | 主要範圍 | 驗收里程碑 |
| --- | --- | --- |
| 1 | Room Manager completion | Settings、Active Game 關聯、四種輪替、審核與房間查詢 |
| 2 | Game Manager core | Participant、ID、Clock、Result、History、Snapshot、Revision |
| 3 | Chess Rules integration | 棋規介面、進度 checkpoint、自製或 Library、正式規則驗收 |
| 4 | Multiplayer integration | Application handlers、Ready 開局、走棋、和棋、認輸、結算與廣播 |
| 5 | Spectating & Reconnection | 中途觀戰、增量同步、斷線與清理、Client Analysis Board |
| 6 | Database & Rating | DB Worker、註冊登入、History、Replay、Memory-first Rating、冪等重試 |
| 7 | Training Camp | Stockfish select Pipes、Challenge/Practice、Undo/Hint/Evaluation |
| 8 | Extended Features | 配對、搜尋、ARENA 統計、賽後分析；剩餘 Backlog 視進度 |
| 9 | System Testing & Demo | 並行 Client／棋局／Engine、DB 一致性、GUI、文件及回歸驗收 |

P0：Transport/Protocol/Session、Room、正式棋局與棋規／棋鐘、觀戰重連及基本 DB/GUI。P1：ARENA/ROTATION、私人審核、互動觀戰、History、Rated、配對、Training、ARENA 統計。P2：未確認延伸構想（見 O-05–09）。P0/P1 為建議整合優先順序，不改變已確認交付範圍。

不要等到最後才測試 Reliability。開發採 Top-down、一次一個 Function、僅新增必要宣告與資料結構。測試可依當前開發安排延後，但不能將未測試需求勾為驗收通過。

## 來源依據

v1.5：main [`a9d78630`](https://github.com/YuboDeng/NP_FINAL_PJ_NET_CHESS_ARENA/commit/a9d78630a33274c48cadaf2c09c0e8df7d8c75ee) 的實際 Server 原始碼、新增 A102–A113 與開發者 126/129-case 回歸、六項 slow 補測及玩家列表測試回報。文件更新不代表尚未接入功能已完成；未獨立重跑測試。

v1.4：本輪上傳的 Application 原始碼、開發者確認的 Room/Game 設計、WSL 121 tests in 109.969s（114 PASS / 0 FAIL / 7 SKIP），及開發者補充舊跳過案例先前測過。尚未核對本機最終 Room/Game 原始碼或新版 commit；未獨立重跑測試。原有 ID、分工、Backlog 保留；新增部分完成標記，不將歷史回報混入本次結果。

v1.3：main 3f35d7b 的原始碼、Commit Diff、合併測試程式（111 cases），開發者 2026-12-08 WSL 測試輸出（104 PASS / 7 SKIP），main 876e2ab 的 README 與 PROTOCOL。原有需求及分工不變；未核對的組員進度及尚未執行測試不勾選。

v1.2 新增依據：本聊天室 Part 8.0–8.4 的明確選擇、Room Manager 逐 Function 討論與 Client TODO；2026-12-01 讀取 main 之 Checklist 及五個 Server 原始碼／Header。新建議而未明確選定的政策保留於 O 項目，不假設已完成實作或測試。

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
- 棋規實作：不再預先承諾一定自製；依進度 checkpoint 選擇自製（Library 作 Oracle）或成熟 Library，保留獨立棋規介面。
- 早期固定 Interface Contract 及詳細 Wire Schema：僅供參考，之後依實際實作統一；既有行為需求除非明確修訂，仍然有效。
- 早期里程碑／MVP 範圍：已不再是交付目標；里程碑只用於安排開發順序，不用於刪除功能。

**核對限制：** 無法存取、已刪除或未檢索到的聊天室可能包含額外構想。若後續找回任何需求，應分配穩定 ID，標記狀態與負責人，不得默默刪除。本次跨聊天室核對未修改任何實作。

### v1.2 已取代的規格

- 私人房間邀請碼改為房主審核；公開與私人均可列出。
- 預先指定白黑座位改為開局隨機分色；ARENA 敗者不自動排隊。
- AI 不加入多人 Room，而在獨立 Training Camp 共用 Game Manager；Training 與 Room 互斥。
- 斷線的等待 Queue 玩家立即移出，已入座者保留重連期限。
- 使用 Position Revision 取代僅以 Ply 驗證走棋／搜尋；Rating 先更新記憶體再同步 DB。
