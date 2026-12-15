# NetChess Arena — Client–Server Protocol 交接文件

> Integrated build. Read [PART3.md](PART3.md) for registered accounts, session snapshots, storage events, leaderboard, personal records and archived analysis. This file documents the earlier server baseline.

> 目的：說明 Client 如何透過 TCP 與 Server 交換訊息、追蹤狀態與處理非同步事件。本文不是 JSON library、棋規或 Stockfish UCI API 的重複說明。
>
> 適用版本：2026-12-10，Server `main` [`a9d78630`](https://github.com/YuboDeng/NP_FINAL_PJ_NET_CHESS_ARENA/commit/a9d78630a33274c48cadaf2c09c0e8df7d8c75ee)（Session Token、Heartbeat、Global Player Directory 與 Configurable Port）。本文件以該 commit 的 Server handlers、serializers、Session/TCP 實作及 133 個 Application test cases 為準；129-case 本機回歸紀錄為 128 PASS / 0 FAIL / 1 SKIP，後續玩家列表測試由開發者回報通過，尚未取得完整 133-case 回歸 log。

## 1. Transport 與訊息分類

- TCP IPv4，預設 port `8080`，可用 `./server 8081` 指定其他 port（1–65535；每個 Server process 的記憶體狀態獨立）；連線持續存在，雙向傳輸。Server 不要求 Client 每次操作重新連線。
- UTF-8 NDJSON：每筆訊息為一個 compact JSON object，末尾加上實際 LF (`\n`)。不要用 pretty-print JSON 傳輸。字串中的換行須由 JSON serializer escape。
- TCP 是 byte stream，不保證一次 `send()` 對應一次 `recv()`；Client 必須保留未讀完的 RX buffer，按 LF 拆出所有完整訊息。寫入端也要處理 partial write，不可假設一次 `send()` 全部送完。
- 資源限制：每連線 RX buffer 1 MiB、待送 TX buffer 4 MiB，超限會斷線。RX 在 append 後、拆行前檢查，是 buffer 上限而非獨立 JSON frame 長度保證。使用 `select()`，受監控的 FD 必須小於 `FD_SETSIZE`（Linux/glibc 通常為 1024）；listener、Stockfish pipes 等也佔用 FD，因此不能將此值當成可同時登入的 Client 數。FD 超限的新連線可能在建立 TCP 後立即被關閉。
- 目前提供 application-level Heartbeat（10s / 30s）與 60s Session Resume；仍不提供 TLS、通用 request ID 或跨連線訊息重送機制。TCP 只保證同一條有效連線的 byte order，不代表跨連線事件同時抵達，也不保證斷線前的應用操作沒有執行。

| 類別 | 方向 | 辨識方式 |
|---|---|---|
| Request | Client → Server | `type` 為操作名稱 |
| Response / ACK | Server → 發出 request 的連線 | 通常 `type` 與 request 相同，含 `success`；`ping` 的成功回覆為 `pong` |
| Event | Server → 相關在線 Client | 例如 `room_state`、`move_made`、`game_finished`；分析結果 Event 也含 `success` |
| Generic error | Server → 發出 request 的連線 | `type:"error"`、`success:false`、`error` |

**最重要的規則：不要使用「send(request) → recv() → 假設是 ACK」的架構。** Server 的 handler 可能先排入 Broadcast/Event，再排入 ACK；非同步搜尋結果也可能在任意其他操作的前後抵達。

JSON object 欄位排列無意義。`pid`、`rid`、`gid`、`job_id`、`revision`、`ply` 使用非負整數；0 是合法 ID。不要轉成 float；可空 ID 使用 JSON `null`，不可用 -1 或 0 代替。Server 依 connection/session 辨識操作者，不信任 Client 自稱的 `pid`。`pid` 在某些 Request 是操作目標（例如批准申請），而非登入憑證。

## 2. Client 接收架構

```mermaid
flowchart TD
    TCP[TCP socket] --> RX[RX byte buffer]
    RX --> NDJSON[Extract complete LF-delimited lines]
    NDJSON --> JSON[Parse JSON]
    JSON --> D{Dispatch by type}
    D -->|Response or generic error| P[Pending request]
    D -->|Room and game events| S[State manager]
    D -->|Analysis result| J[Pending jobs by job_id]
    P --> UI[UI controller]
    S --> UI
    J --> UI
    UI --> Q[Serialized request / TX queue]
    Q --> TCP
```

建議 Client 維持一個持續運作的 reader（event loop 或獨立 thread），所有資料走同一個 parser/dispatcher。UI 不直接呼叫阻塞式 `recv()`。如果使用 thread，透過 thread-safe queue 或 UI thread dispatch 更新畫面。

1. 首先辨識已知 Event type（包含有 `success` 的 `hint_result` 等）；其餘才進入 ACK 判斷。
2. 目前沒有 `request_id`，建議同時間僅允許一個等待 ACK 的 Request，尤其同 type 或可能收到 generic error 的操作。ACK 完成後即能發出其他 Request，不需等待 Stockfish terminal result。
3. ACK 配對使用 request type（`ping` 對應 `pong`，不是 `ping`）；`type:error` 配對目前唯一等待 ACK 的 request。搜尋工作另依 `job_id` 配對，不可拿 `success` 一欄當作 ACK 的唯一判斷。
4. `room_state`、`game_state`、`game_finished` 即使在 ACK 前抵達，仍立即更新本地狀態；後到的 ACK 不得覆蓋較新的狀態。
5. 收到 EOF 或 socket error 時，清理 pending request/job，停止把舊連線的事件套用到新連線。等待 ACK timeout 不代表操作一定未執行；由於沒有 request_id，不能直接清除舊 pending ACK 並在同一連線提交下一個 request，否則遲到的 ACK 或 generic error 可能配對錯誤。保持 receiver 運行，暫停新 request 直到舊 ACK 抵達，或主動關閉連線、建立新 TCP connection 並嘗試 `resume`。不可盲目重送 `make_move` 等有副作用的操作。搜尋結果的等待 timeout 不等於 ACK timeout；仍須依 job_id 處理遲到的 terminal result。

## 3. Client State Model

以下是建議的 Client UI/業務狀態模型，不是 Server 額外傳送的 enum。房間身分、座位、排隊、棋局及搜尋工作應分開追蹤；例如房間玩家同時可能有 `current_game`，觀戰者也在房間內。

```mermaid
stateDiagram-v2
    [*] --> Disconnected
    Disconnected --> Connected: TCP connect
    Connected --> Lobby: guest_login ACK
    Connected --> Recovering: resume ACK
    Recovering --> Lobby: no current activity
    Recovering --> Room: current room, no active game
    Recovering --> RoomGame: current room game
    Recovering --> DirectGame: known gid, active direct game
    Recovering --> Training: known gid, active training game
    Lobby --> Connected: logout ACK
    Lobby --> Room: create/join/spectate/approval + room_state
    Room --> Lobby: leave_room ACK
    Lobby --> Matchmaking: join_matchmaking ACK
    Matchmaking --> Lobby: leave_matchmaking / matchmaking_failed
    Matchmaking --> DirectGame: game_started + game_state
    Lobby --> Training: game_started + game_state (training)
    Room --> RoomGame: game_started / current_game != null
    RoomGame --> Room: final game + room_state
    RoomGame --> Lobby: leave_room ACK (player or spectator)
    DirectGame --> Lobby: game_finished
    Training --> Lobby: game_finished
    Lobby --> DirectGame: accepted rematch
```

任一連線狀態都可能因 TCP 斷線回到 Disconnected。`RoomGame` 依 `white`/`black` 與自己的 `pid` 判斷 Playing 或 Spectating。Post-game Replay/Analysis 是可獨立存在的本地畫面與 job 狀態，不代表 Server 仍保留 active game。

應維護的資料：

| State | 權威來源 |
|---|---|
| Session | `guest_login` / `resume` ACK 的 `pid` 與最新 `resume_token`；連線生命週期與本地保留的 username / gid |
| Room | `room_state` 或 `get_room_state` ACK；members、players、queue、owner、current_game |
| Matchmaking | `join/leave_matchmaking` ACK、`get_matchmaking_state`、`game_started`、`matchmaking_failed` |
| Game | `game_state` 或 `get_game_state` ACK；gid、FEN、revision、clock、turn、result |
| History | `get_game_history` ACK、`move_made` 增量、`game_finished` 最終完整 history |
| Engine jobs | ACK 中的 job_id；對應 terminal result / 自動失效 |

Lobby 的定義：已登入、沒有 room、沒有 active game、不在 matchmaking queue。私人房間尚未核准的申請不等於進入房間。若 `game_started` / `room_state` / `game_finished` 已先於 ACK 抵達，狀態轉換以這些權威事件為準；圖中的 ACK 條件不是要求等待 ACK 才開始接收或更新狀態。

## 4. Message Flow：登入與房間

以下 `ACK(x)` 表示 `type:x` 的操作回覆；圖中正常流程均假設 `success:true`。`A → B` 表示訊息接收者；時序描述的是 Server 排入 TX buffer 的順序，同一連線保持順序，不保證不同連線的實際到達時間。若發生 unrelated event，仍需通過 dispatcher 處理。

### 4.1 登入與登出

```text
Client -> Server: TCP connect
Client -> Server: guest_login(username)
Server -> Client: ACK(guest_login, pid, resume_token)
Client -> Server: list_rooms
Server -> Client: ACK(list_rooms, rooms)
```

Server 不會因 TCP connect 就自動登入或推送房間列表。Guest username 不等於唯一帳號，可能重名；身份以 pid 辨識。`logout` 僅在 lobby 可成功，清除登入與相關 pending join/rematch；TCP 連線仍可用，之後可重新 `guest_login`。Client 不得將 logout 當成 disconnect 的同義詞；成功 logout 會使原 token 失效，Client 應清除本地 token。


成功登入的實際 wire schema：

```json
{"type":"guest_login","username":"Alice"}
{"type":"guest_login","success":true,"pid":0,"resume_token":"<64 lowercase hex characters>"}
```

上方 token 是格式占位符，不可原樣送回 Server。Token 是 32 bytes 隨機值的 64 字元小寫 hex 編碼，不是 UID/PID，也不是永久帳號密碼。應私下保存最新 token，不要輸出到一般 log 或交給其他玩家。Server restart 會清空記憶體內 Session；目前不支援 registered login/register。

### 4.1.1 Global Player Directory（list_players）

登入後即可查詢，不限於 lobby；未登入回覆 `{"type":"list_players","success":false,"error":"not_logged_in"}`。

```json
{"type":"list_players"}
{"type":"list_players","success":true,"players":[{"pid":0,"username":"Alice","status":"lobby","spectatable":false,"requires_approval":false},{"pid":5,"username":"Bob","status":"playing","spectatable":true,"requires_approval":true}]}
```

| status | 意義 |
|---|---|
| `lobby` | 無房間、無棋局、未配對 |
| `matchmaking` | 正在等待配對 |
| `in_room` | 在房間內，房間目前沒有進行中的棋局 |
| `playing` | 正在多人對弈（包含 direct matchmaking） |
| `spectating` | 在有進行中棋局的房間內，但不是參賽者 |
| `training` | AI Challenge 或 Assisted Practice |

- 列表包含 requester 自己，只回傳有 active connection 的玩家，依 pid 升序；username 可以重複。斷線被偵測後從列表消失，成功 resume 後以原 pid 重新出現。
- `spectatable` 表示目標有可觀戰的 active room game；private room 同時有 `requires_approval:true`。Direct game / Training 均不可觀戰。實際加入權限仍由 `spectate_player` 驗證，requester 必須在 lobby。
- 此 API 為 pull-based snapshot，不會自動廣播全域列表。Client 可按需刷新並在本地搜尋／排序；不回傳 uid、cid、resume_token、私人棋譜或房間內容。狀態可能在查詢後改變，以後續操作回覆為準。

### 4.2 公開房間

```mermaid
sequenceDiagram
    participant A as Creator
    participant S as Server
    participant B as Joiner
    A->>S: create_room
    S-->>A: room_state
    S-->>A: ACK(create_room)
    B->>S: list_rooms
    S-->>B: ACK(list_rooms)
    B->>S: join_room(rid)
    S-->>A: player_joined
    S-->>B: player_joined
    S-->>A: room_state
    S-->>B: room_state
    S-->>B: ACK(join_room)
    B->>S: leave_room
    S-->>A: player_left
    S-->>A: room_state
    S-->>B: ACK(leave_room)
```

新建房間時 owner 是 creator，但不會自動入座。加入成功會讓新成員也收到自己的 `player_joined`。離開者不再接收該房間 Broadcast；空房會刪除。房主離開時以新 `room_state.owner` 為準，不要求一定有 `owner_changed`。列表不是全域即時廣播；Lobby Client 應在需要時 `list_rooms`。

### 4.3 私人房間：申請、批准、拒絕與取消

```mermaid
sequenceDiagram
    participant A as Applicant
    participant S as Server
    participant O as Owner
    A->>S: request_join_room(rid)
    S-->>O: join_request(rid,pid,username)
    S-->>A: ACK(request_join_room)
    O->>S: get_pending_requests
    S-->>O: ACK(get_pending_requests)
    O->>S: approve_join_request(pid)
    S-->>A: join_request_approved
    S-->>A: player_joined
    S-->>O: player_joined
    S-->>A: room_state
    S-->>O: room_state
    S-->>O: ACK(approve_join_request)
```

其他房間成員也收到批准後的 `player_joined` 與 `room_state`，但不會收到原本的申請或批准通知。Applicant 的 `request_join_room` ACK 只是申請成功，仍停在 lobby；直到批准才進房。

| 操作 | 成功時的訊息交通（Event → ACK） |
|---|---|
| `reject_join_request(pid)` | Applicant: `join_request_rejected`；Owner: ACK |
| `cancel_join_request(rid)` | Owner: `join_request_cancelled`；Applicant: ACK |
| `transfer_owner(pid)` | 全房：`owner_changed` → `room_state`；舊 Owner: ACK |

`get_pending_requests` 是房主取得完整清單的方式。申請人離線時 owner 不可批准；申請亦可能因申請人進入其他活動、logout 或 session expiration 被清除，不保證每種清除都有個別取消 Event。房主轉移後應重新 query；Client 不應只靠累積 `join_request` 維護永遠正確的清單。

### 4.4 設定、座位、Ready 與聊天室

| 操作 | 誰能操作 | 成功後 |
|---|---|---|
| `change_game_settings` | Owner，無 active game 且非 Arena | 全房 `room_state` → Requester ACK |
| `change_room_mode` | Owner，無 active game，非 Arena，且目標模式不同 | 全房 `room_state` → Requester ACK |
| `assign_players` | Manual room owner | 同上 |
| `take_seat` / `leave_seat` | 依模式與座位狀態 | 同上；對弈中的 `leave_seat` 先結算，見 §5.6 |
| `join_queue` / `leave_queue` | Arena / Rotation，依 queue 狀態 | 同上 |
| `set_ready` | 有座位的玩家 | 全房 `room_state`；若滿足開局條件，見 §5.1 |
| `room_chat` | 房間成員 | 全房（含發送者）`chat_message` → 發送者 ACK |

Casual：玩家自行入座；Manual：Owner 指派玩家；Arena / Rotation：使用 waiting queue，由 Server 填補座位。最多兩個座位，觀戰者不需要入座。房間時間控制為 1/3/5/10 分鐘。聊天室 1–1024 UTF-8 bytes；JSON 字串可含 escaped newline。UI 以 `chat_message` 顯示一次，不要在 ACK 再新增同一則訊息。

### 4.5 切換房間模式（change_room_mode）

```json
{"type":"change_room_mode","mode":"arena"}
```

成功 ACK：`{"type":"change_room_mode","success":true,"rid":3}`。

Casual、Manual、Rotation 可互相切換，皆可切入 Arena；Arena 不可切出，亦不可修改 Game Settings。只有房主可切換，且不可有 active game。相同模式不接受。切換時保留成員、房主、房名、隱私設定、pending join requests 與 Game Settings；清空 seats、Ready 與 waiting queue，進入 Arena 時初始化 arena statistics。全房先收到新的 `room_state`，Requester 最後收到 ACK；不會另外發送 mode-changed Event。

失敗原因：`not_in_room`、`not_room_owner`、`invalid_room_mode`、`change_room_mode_failed`（包括 Arena、相同模式或進行中棋局）。缺少必填欄位／錯誤型別依 §10.1 處理。GUI 在 Arena 應停用模式切換及設定修改，並在切入 Arena 前提醒不可逆。

## 5. Message Flow：PvP、觀戰及結算

### 5.1 自動開局

```mermaid
sequenceDiagram
    participant A as Player A
    participant S as Server
    participant B as Player B
    participant V as Spectators
    A->>S: set_ready(true)
    S-->>A: room_state
    S-->>B: room_state
    S-->>V: room_state
    S-->>A: ACK(set_ready)
    B->>S: set_ready(true)
    S-->>A: room_state (both ready, current_game=null)
    S-->>B: room_state (both ready)
    S-->>V: room_state (both ready)
    Note over S: Check seats, online and rating requirements
    S-->>A: game_started / room_state / game_state
    S-->>B: game_started / room_state / game_state
    S-->>V: game_started / room_state / game_state
    S-->>B: ACK(set_ready)
```

兩人 Ready 不代表一定成功開局（例如 guest rated room 不符合條件）。不要由 `set_ready` ACK 自行產生棋局；只有 `game_started` 與有效 `game_state` / `current_game` 才是開局依據。顏色由 Server 分配，依 snapshot 的 white/black 辨識。

### 5.2 正常走棋與非法走棋

```mermaid
sequenceDiagram
    participant A as Actor
    participant S as Server
    participant B as Opponent
    participant V as Spectators
    A->>S: make_move(gid,revision,uci)
    Note over S: Validate turn, revision, legality, clock
    S-->>A: move_made
    S-->>B: move_made
    S-->>V: move_made
    S-->>A: game_state
    S-->>B: game_state
    S-->>V: game_state
    S-->>A: ACK(make_move,revision)
```

上圖為成功且非終局的房間棋局。Direct PvP 不存在房間廣播，僅兩名玩家收到。Server 每成功走一步增加 revision；Client 以更新後 FEN 為權威，不以 ACK 重複套用 UCI。`make_move` 必須帶當前 gid、revision 及 UCI（例如 `e2e4`、`e7e8q`、王車易位 `e1g1`）。

非法走法、非自己回合或 stale revision 會收到失敗 ACK，不會因該非法走法更新棋盤。若判定已超時，則可能先觸發終局事件再回失敗 ACK。Client 收到 `stale_position` 應 query 最新 snapshot/history，不自行修改 revision 或無條件重送。

### 5.3 中途觀戰

```text
公開房間：
Spectator -> S: join_room(rid)
S -> Room (含 Spectator): player_joined -> room_state(current_game=gid)
S -> Spectator: ACK(join_room)

私人房間：
Owner -> S: approve_join_request(spectator_pid)
S -> Spectator: join_request_approved
S -> Room (含 Spectator): player_joined -> room_state(current_game=gid)
S -> Owner: ACK(approve_join_request)

兩種情況：
Spectator -> S: get_game_state(gid)
S -> Spectator: ACK(get_game_state, snapshot)
Spectator -> S: get_game_history(gid)
S -> Spectator: ACK(get_game_history, history, revision, ply)
S -> Room: subsequent move_made / game_state / game_finished
```

中途加入不保證 Server 主動補送完整棋局或先前的每步 Event。從 `current_game` 取 gid 後 query；若兩次 query 之間有人走棋，history 與 snapshot 可能不同 revision，需重新協調（§8）。觀戰者可以查閱房間內的 active game，但不能代替玩家走棋、投降、和棋或要求玩家專屬的分析。

#### 指定玩家觀戰（spectate_player）

```json
{"type":"spectate_player","pid":12}
```

Requester 必須在 lobby，`pid` 是已知的目標 runtime player ID。目標必須在線，且正在進行房間棋局；不支援 Direct Matchmaking 或 AI Training 觀戰。目標 pid 可由 `list_players` 取得。Server 將 pid 解析為 gid / rid，重用公開加入或私人申請流程。

公開房間：`player_joined` → `room_state` → Requester ACK `{"type":"spectate_player","success":true,"rid":3,"pending":false}`。Client 依 `current_game` 取得 gid，再按本節的 snapshot/history 流程同步。

私人房間：房主收到 `join_request`；Requester 收到 `{"type":"spectate_player","success":true,"rid":3,"pending":true}`。此時仍在 lobby，不能取得棋局／聊天資料；須待 §4.3 批准，批准後重新查看 `current_game`（原棋局可能已結束）。

失敗原因包括 `player_busy`、`invalid_pid`、`player_not_online`、`player_not_in_game`、`game_not_spectatable`，以及原 join handler 的錯誤；ACK type 仍為 `spectate_player`。私人房間流程會揭露目標所在 rid，但不繞過審核。

### 5.4 和棋、投降、棋鐘到期與 Game Settlement

- `offer_draw` 成功：`game_state(draw_offer=offering_pid)` → ACK。對手 `respond_draw(accept=false)`：`game_state(draw_offer=null)` → ACK；正常走棋亦可能清掉 offer。
- `respond_draw(accept=true)`、有效 `claim_draw`、`resign`、checkmate、timeout、disconnect forfeit 等會進入結算。棋鐘到期或斷線判負可由 Server tick 主動觸發，不需要任何 Request。

```mermaid
sequenceDiagram
    participant A as Actor
    participant S as Server
    participant R as Other participants / room members
    A->>S: terminal request (e.g. resign)
    Note over S: Set result, cancel stale jobs, settle room/rating, archive
    S-->>A: game_state (result != null)
    S-->>R: game_state (result != null)
    S-->>A: game_finished (final history, ply, rating)
    S-->>R: game_finished
    Note over S: Remove active game
    opt Room game
        S-->>A: room_state (current_game=null)
        S-->>R: room_state (new seats/queue)
    end
    S-->>A: ACK(terminal request)
```

`result.outcome` 與 `result.reason` 獨立。若未超時方或認輸者的對手依子力判定確定無法將死，則 outcome 為 `draw`，reason 仍為 `timeout` 或 `resignation`。雙方子力皆確定不足時自動以 `insufficient_material` 結算。此為保守子力判定，非完整 dead-position solver；Client 不自行推算結果。斷線判負政策本輪不變。

若由 `make_move` 造成終局，先送 `move_made` 再進入上述結算；若為自動 timeout、AI failure 等無 Request 的情況，沒有對應 ACK。`game_finished` 已包含最後的 snapshot、完整 history、ply 與 rating（可能為 null）。必須保存此 Event 的資料，因為 Server 隨即移除 active game，之後的 `get_game_state` / `get_game_history` 可能失敗。Final `game_state` 不應讓 Client 提前離開接收流程而漏掉 `game_finished`。

### 5.5 Arena / Rotation 的下一場

一般結算使用 §5.4 的訊息順序；主動離房／離座見 §5.6。Client 以最後 `room_state` 重新繪製 seats/ready/queue，不自行移動玩家。Arena 正常有勝者時保留勝者並更新 streak；Rotation 正常結算會將原玩家排回 queue，重新填補在線座位。Draw/aborted 與有勝者時的行為不同，不應硬套 winner-stays。結算後 ready 重設，再依正常 Ready 流程開始下一局。

台灣時間每日結算由 Server 主動廣播 `daily_arena_result`，之後推送更新的 `room_state`；不需要 Client request。每日 streak 與歷史記錄是不同概念。使用 Server 的日期與結果，不由 Client 本地午夜自行清除資料。

### 5.6 對弈中主動離房／離座

`leave_room` 與 `leave_seat` 不需新增欄位。若 Requester 是正在對弈的參賽者，Server 先執行認輸結算（已超時則沿用 timeout 判定；子力不足可能判和），移除其座位且不讓其重回 Rotation queue，再完成離房或離座、補位及最終廣播。GUI 應提示離房／離座可能結束棋局並要求使用者確認。

| 操作 | Requester 收到 | 其他房間成員收到 |
|---|---|---|
| Active `leave_room` | final `game_state` → `game_finished` → ACK | final `game_state` → `game_finished` → `player_left` → final `room_state` |
| Active `leave_seat` | final `game_state` → `game_finished` → final `room_state` → ACK | final `game_state` → `game_finished` → final `room_state` |

成功 ACK 均含 `type`（原操作）、`success:true`、`rid`。離座者保留房間成員身分；離房者不接收自己的 `player_left` 或離房後 `room_state`。Owner 離房後依剩餘成員決定新 owner；Arena 紀錄按正式 outcome 結算，Rotation 不重新排入離開者。觀戰者離房不終止棋局。`logout` 仍僅限 lobby，不會自動認輸。Client 應先保存 `game_finished`，再處理 ACK 與 UI 切換，不要另送 `resign` 造成重複結算。

## 6. Message Flow：Matchmaking 與 Rematch

### 6.1 排隊與配對

```mermaid
sequenceDiagram
    participant A as Player A
    participant S as Server
    participant B as Player B
    A->>S: join_matchmaking(mode,minutes)
    S-->>A: ACK(join_matchmaking)
    B->>S: join_matchmaking(mode,minutes)
    S-->>B: ACK(join_matchmaking)
    Note over S: Match players in server tick
    S-->>A: game_started(rid=null,gid)
    S-->>B: game_started(rid=null,gid)
    S-->>A: game_state
    S-->>B: game_state
```

`join_matchmaking` 成功只表示進入 queue，配對本身為非同步。`get_matchmaking_state` 可查 queued、mode、minutes；沒有 queue 的全域推播或等待時間預測。`leave_matchmaking` 成功 ACK 代表已離隊，但若配對先發生，可能先收到 `game_started` 而取消操作失敗。不得用失敗的取消 ACK 覆蓋已開始的棋局。`matchmaking_failed` 通知該次配對失敗，應回復 lobby 並在需要時查詢狀態。

目前 random 模式可供 guest 使用；rated 模式需要註冊帳號及 rating profile，guest-only wire interface 無法進行完整 rated matchmaking。時間控制 1/3/5/10 分鐘。Direct game 不屬於房間，`rid:null`，僅雙方接收棋局事件。

### 6.2 再戰

```mermaid
sequenceDiagram
    participant A as Requester
    participant S as Server
    participant B as Opponent
    A->>S: request_rematch(old_gid)
    S-->>B: rematch_request(old_gid,pid,username)
    S-->>A: ACK(request_rematch)
    B->>S: respond_rematch(old_gid,accept=true)
    S-->>A: game_started(new_gid)
    S-->>B: game_started(new_gid)
    S-->>A: game_state(new_gid)
    S-->>B: game_state(new_gid)
    S-->>B: ACK(respond_rematch,old_gid,new_gid)
```

再戰僅適用於已正常結束的非房間、非訓練 PvP，雙方仍在線且可進入新棋局；不得把已結束 gid 當作 active game。拒絕時發出 `rematch_rejected` 給邀請者，回 ACK 給答覆者。進入其他活動、登出或斷線可能取消資格；對方可能收到 `rematch_cancelled`。新的 `gid` 是獨立棋局，revision、history、顏色與棋鐘重新依 snapshot 建立。

## 7. Message Flow：Stockfish 非同步工作

Client 不直接使用 UCI 或操作 Stockfish process。Application 代表 Client 提交 Job；引擎以非阻塞 pipes 與 Server 互動，搜尋期間其他 TCP Client 仍可操作。以下圖中的 UCI search 只表示內部工作階段，不是 Client 可觀察的 wire event；不保證 Stockfish 實際開始搜尋的時間晚於 ACK 抵達 Client。`create_training_game`、`cancel_assistance` 與跨 Hint/Evaluation 單一 pending 限制已確認接入本版 handler；本機測試已覆蓋其正常流程。

### 7.1 開始 AI Training

```mermaid
sequenceDiagram
    participant C as Human client
    participant S as Server
    participant E as Stockfish pool
    C->>S: create_training_game(mode,color,minutes,difficulty)
    S-->>C: game_started(rid=null,gid)
    S-->>C: game_state(revision=0)
    opt AI plays white
        Note over S: Submit AI job
    end
    S-->>C: ACK(create_training_game)
    opt AI plays white and search succeeds
        S->>E: UCI search
        E-->>S: bestmove / info
        S-->>C: move_made(pid=null,revision=1)
        S-->>C: game_state(black to move)
    end
```

Training 為 unrated 且無房間，`color` 是玩家偏好（white、black、random），mode 為 `challenge` 或 `assisted`，minutes 為 0/1/3/5/10，difficulty 為 0–20 的 Stockfish Skill Level，不等同 Elo。`white` / `black` 其中一方為 null，代表 AI；不能拿 null 當作可登入的玩家 ID。若 human 執黑，Server 自動安排 AI 首步。Client 無需發出 AI move request。

初始 AI 提交失敗可能在建立 ACK 前就收到終局；成功 ACK 只證明建立操作成功，不能保證棋局仍活著。以 `game_finished` 為準，不要因後到的 ACK 重新打開已結束棋局。

### 7.2 Human Move / AI Move

```mermaid
sequenceDiagram
    participant C as Human client
    participant S as Server
    participant E as Stockfish pool
    C->>S: make_move(gid,revision,uci)
    S-->>C: move_made(pid=human)
    S-->>C: game_state (AI turn)
    Note over S: Cancel stale assistance / submit AI job
    S-->>C: ACK(make_move)
    S->>E: search from current history
    E-->>S: bestmove
    Note over S: Recheck job ID, revision, legality and clock
    S-->>C: move_made(pid=null)
    S-->>C: game_state (human turn)
```

以上為非終局、正常成功情形。若人類或 AI 走棋造成終局，改走 §5.4 的終局序列（training 不含 room_state）。AI 沒有對應的 `make_move` ACK。引擎工作失敗、無法提交、回傳無法使用的走法時，Server 可能 abort training game；不保證重試同一棋局的 AI 走法。引擎重啟是恢復後續工作，不代表恢復已 aborted 的 game。

### 7.3 Hint / Evaluation

只有 assisted training、human turn、有效 revision 等條件滿足時可使用。Challenge mode 不提供 hint/evaluation/undo。Hint 與 Evaluation 只讀取棋局，不會自行走棋。

```mermaid
sequenceDiagram
    participant C as Client
    participant S as Server
    participant E as Stockfish pool
    C->>S: request_hint(gid,revision)
    Note over S: Validate and submit job
    S-->>C: ACK(request_hint,job_id,gid,revision)
    S->>E: UCI search
    Note over C,S: Other requests/events may occur
    E-->>S: bestmove / info
    Note over S: Check job and position still current
    S-->>C: hint_result(job_id,gid,revision,success,status,...)
```

Evaluation 使用 `request_evaluation` / `evaluation_result`，其餘原則相同。ACK 是工作已接受，不是搜尋成功。最終版同一 requester / gid / revision 僅允許一項 pending assistance（不論 Hint 或 Evaluation）；重複提交會回 `assistance_already_pending` 及既有 job_id。Result 只傳給 requester，不會廣播；以 `job_id`、`gid`、`revision` 全部匹配當前工作再更新 UI。

| 欄位 | Client 使用方式 |
|---|---|
| `status` | `success` / `failed` / `cancelled` / `timeout`；失敗時閱讀 error，不假設有完整結果欄位 |
| `bestmove`、`ponder` | UCI 或 null；Hint 成功需有 bestmove。不要自動提交這個建議 |
| `info` | 可為 null；包含 depth、seldepth、score、nodes、nps、time_ms、pv |
| `info.score` | 可為 null；type=cp 或 mate、value、bound=exact/lowerbound/upperbound、perspective=white |
| `info.pv` | UCI sequence；只在分析畫面預覽，不變更正式 game state |

評估是**白方視角**，不是固定 human 視角。cp 是 centipawn（100 cp 約一兵的評估單位），mate 是將死距離，不可按 cp 換算。Bound 非 exact 時顯示界限而非精確分數。沒有逐步 depth/progress broadcast；收到接受 ACK 後顯示不定長 loading，收到 terminal result 才完成。

### 7.4 Cancel 與自動失效

```mermaid
sequenceDiagram
    participant C as Client
    participant S as Server
    participant E as Stockfish pool
    C->>S: cancel_assistance(job_id)
    Note over S: Mark cancelled and request engine stop
    S-->>C: ACK(cancel_assistance,job_id)
    opt Position still valid
        E-->>S: search terminated / result
        S-->>C: hint_result or evaluation_result(status=cancelled)
    end
```

取消成功的 terminal event 包含 `success:false`、`status:"cancelled"`、`error:"assistance_cancelled"`（post-game 對應 `analysis_cancelled`）。若原搜尋已完成並被 Application 處理，取消可能失敗（`assistance_not_accessible`）；原先 terminal result 可能已在路上，不是 Server 壞掉。成功的取消 ACK 也不等於工作立即停止；同一局面仍可能追蹤舊 job 到 terminal result，暫時拒絕新 assistance。若在取消期間走棋、undo 或終局造成原 revision 失效，Server 可能直接移除追蹤並丟棄該結果，**不保證每個被自動取消的工作都有 cancelled Event**。

Client 應於 revision 改變、game_finished 或離線時立即清除舊局面的 loading/提示；不要永遠等待取消結果。若 terminal result 與已過期的 UI 不符，直接丟棄。

### 7.5 Undo

```text
C -> S: undo_move(gid,revision)
S: Validate assisted training + history + turn/clock conditions
S: Restore position and clocks, increment revision, cancel stale AI/assistance jobs
S -> C: game_state(new revision, restored FEN)
S -> C: ACK(undo_move,new revision)
C -> S: get_game_history(gid)
S -> C: ACK(get_game_history,revision,ply,history)
```

Undo 不是倒走一個 UCI move。Server 依 human/AI turn 回到最近一次 human move 之前（可能移除一或兩個 ply），恢復保存的棋鐘及棋盤，revision 仍增加。Undo 成功不發 `move_made`，必須以 snapshot 與重新查詢的 history 同步。若原 Job 已完成但其 revision 過期，不可套用該 AI move 或提示。若新局面需 AI 搜尋，Server 自行安排。Undo 失敗應保留當前權威狀態，必要時查詢。

### 7.6 Post-game Analysis

```mermaid
sequenceDiagram
    participant C as Former player
    participant S as Server
    participant E as Stockfish pool
    S-->>C: game_finished(gid,history,ply)
    C->>S: request_post_game_analysis(gid,ply)
    S-->>C: ACK(request_post_game_analysis,job_id,gid,ply)
    S->>E: search history prefix up to ply
    E-->>S: info / bestmove
    S-->>C: post_game_analysis_result(job_id,gid,ply,success,status,...)
```

`ply` 表示從標準起始棋局完成的半回合數，0 是起始局面，最大為 final history 長度；不是 revision 或 full-move number。只有原參賽玩家可查可用的結束棋局；spectator 無此權限。Client 可以本地保存 replay history 供觀戰者回放，但不代表可要求 Server 分析。

每個 requester 同時最多一個 post-game job，重複 request 可能收到 `analysis_already_pending` + 原 job_id。切換 replay ply 時，可以 `cancel_post_game_analysis(job_id)`，等待 ACK + `post_game_analysis_result(status=cancelled)` 或原先已完成的結果，再提交下一個 job。若 UI 已切到其他 ply，忽略舊結果；terminal job 仍要從 pending table 清除。Post-game job 與 live game revision 不同，不應因無關棋局的 revision 改變而誤取消。結果仍採白方視角。

Server 的 completed game archive 是有限記憶體 cache（最多 128 局，非 aborted 且 history 不超過 2048 ply 的棋局），並非永久資料庫；舊棋局可能被淘汰，Server restart 也不保留。成功提交的工作已拷貝所需 history prefix，不依賴後續 cache 是否被淘汰。失敗 `game_not_accessible` 可能是未授權或記錄已不存在，不要要求無限重試。

## 8. State Synchronization 的具體規則

### 8.1 Room：完整 snapshot 優先

`room_state` 是完整房間狀態，不是 delta。`get_room_state` 的成功回覆包含同一種 snapshot（type 不同並有 success）。以 owner、members、players、waiting_queue、settings、current_game、arena 為準；members/players 不應假設固定排列順序，queue 則須保留順序。`player_joined`、`player_left`、`owner_changed` 可用於 UI 提示，不能只靠它們推導所有房間狀態。

### 8.2 Game：FEN、revision 與 history 的分工

| 欄位 | 語意 |
|---|---|
| `fen` | Server 的當前完整棋盤狀態，包括 turn、castling rights、en passant 等 |
| `white_turn` | 目前輪到白方與否 |
| `revision` | 同一 gid 的 position version；每次成功走棋或 undo 增加，不回退 |
| `history` | 自標準起始局面開始的 UCI moves 與每步後的 clock 紀錄 |
| `ply` | `history.length`；undo 後可能減少，因此不等於 revision |
| `white_time`, `black_time` | 毫秒；minutes=0 代表不限時，不是棋鐘已用盡 |

同一 gid 低於已知 revision 的 position snapshot 不得覆蓋較新局面。同 revision 的 snapshot 仍可能更新時計、draw offer 或 result，不應一概丟棄；依單一 TCP stream 的接收順序更新。終局以 result / game_finished 標記為 terminal，禁止後來的舊 ACK 使棋局恢復成 ongoing。

建議 history 同步演算法：

```text
on move_made(gid, rev, uci):
    若是當前棋局，且本地 history revision == rev - 1：暫存/附加此步（僅一次）
    否則：標記 history 需 resync
on game_state(gid, rev):
    若 gid 有效且 rev 不舊：更新權威 FEN/clock/turn/result
    若 history revision 不一致（例如 undo）：安排 get_game_history
on get_game_history ACK:
    依 gid/revision 協調最新 snapshot；若已有更新的局面，不盲目覆蓋
    必要時再次 query 或結合已暫存的後續 move_made
on game_finished:
    保存完整 final history，取代本地增量記錄，清除該局 live pending UI
```

上述為建議的 Client algorithm，不是額外的 Server 訊息。為簡化實作，可以在 history 不一致時重新查詢 snapshot/history，直到 revision 相符；避免在棋局高速更新時忙迴圈，終局則直接使用 `game_finished` 的 final history。

### 8.3 Chess Clock 與 Premove

Client 可在收到 clock snapshot 時記錄本地 monotonic time，對當前 active side 做顯示上的倒數；每次 Server snapshot 重新同步。網路延遲與排程造成的誤差不能由 Client 宣告勝負。Server 沒有承諾固定頻率推送 chess clock；timeout 由 Server 判定與結算。不限時時關閉倒數。

Premove 是 Client-side 功能，不存在獨立 premove request。若有預先輸入的 UCI，等待新 `game_state` 確認仍為同一 gid、輪到自己、棋局未終止，再使用最新 revision 提交普通 `make_move`；仍由 Server 驗證合法性。失敗就取消 premove 並同步，不自動反覆提交。不要對觀戰或 replay 畫面送出真實 move。

## 9. Event Routing 一覽

以下只列 Event 的收件人與意義，不重複完整 JSON schema。所有通知限該 session 目前有效的在線連線；未登入、無關的房間與 lobby Client 不收到私人或其他房間的事件。ACK 一律回給原 request 連線，不廣播。

| Event type | 接收者 | 用途 |
|---|---|---|
| `room_state` | 當前房間在線成員 | 完整房間同步 |
| `player_joined` | 加入後的房間成員（含新成員） | 加入提示 |
| `player_left` | 離開後仍在房間的成員 | 離開提示 |
| `join_request` | 當前房主 | 私人房間申請 |
| `join_request_approved`, `join_request_rejected` | 申請人 | 申請結果 |
| `join_request_cancelled` | 當前房主 | 主動取消申請 |
| `owner_changed` | 房間成員 | 顯式轉移房主 |
| `chat_message` | 房間成員（含發送者） | 聊天訊息 |
| `game_started` | 房間成員，或 direct/training 參賽人 | 開局與 gid |
| `move_made` | 同上 | 已接受的走法 |
| `game_state` | 同上 | 完整棋局同步 |
| `game_finished` | 同上 | 最終狀態、history、rating |
| `daily_arena_result` | 該 arena 房間成員 | 每日結算 |
| `matchmaking_failed` | 受影響的配對玩家 | 配對失敗 |
| `rematch_request` | 被邀請玩家 | 再戰邀請 |
| `rematch_rejected` | 原邀請者 | 再戰拒絕 |
| `rematch_cancelled` | 受影響的另一名玩家 | 再戰失效 |
| `hint_result`, `evaluation_result` | 提交 Job 的玩家 | live assistance terminal result |
| `post_game_analysis_result` | 提交 Job 的原參賽玩家 | replay analysis terminal result |

Room game 的觀戰者是房間成員；Direct game 與 Training 沒有對應房間觀戰廣播。透過 `get_room_state` / `get_game_state` 查詢只回覆 requester，不會額外廣播一份 snapshot 給其他人。

## 10. Exception Handling 與生命週期

### 10.1 Request 失敗

| 情況 | 回覆或事件 | Client 行為 |
|---|---|---|
| JSON 不合法 / 缺少必填或型別錯誤 | `type:error`, `invalid_request`（部分欄位有專用 invalid_*） | 修正資料，不重送相同錯誤內容 |
| 未登入 | 原 request type / `not_logged_in` | 清除失效 session，登入 |
| 未知操作 | `type:error`, `unknown_request` | 檢查文件與 Server 是否為同一版本，以及拼字 |
| 不符合業務狀態 | `player_busy`, `not_in_room`, `game_not_accessible` 等 | 依 ACK 與 authoritative snapshot 重繪 UI |
| stale revision / 非法 move | `stale_position`, `not_your_turn`, `illegal_move` 等 | 不增加本地 revision，必要時重新 query |
| 分析提交或結果失敗 | 失敗 ACK 或 terminal event `success:false` | 清除或保留 pending（依是否有既有 job_id），顯示錯誤 |
| Engine crash / timeout | assistance/post-game 可能 failed/timeout；AI game 可能 aborted | 清除該 job；有終局時保存資料，不假設自動續局 |

`error` 是字串，可能是引擎或內部錯誤描述，不宜假設所有 error 都是固定 enum。不要對 `success:false` 一律做 disconnect，也不要把 `game_finished` 視為 TCP 斷線。

### 10.2 TCP Disconnection 與 Session Expiration

```text
Disconnected Client: socket EOF/error -> stop sending, clear pending, mark offline
Server: detect EOF/error or heartbeat timeout -> mark session offline
Server: clear matchmaking queue / rematch, remove waiting queue entries
Server -> Room online members: room_state (offline member; idle ready reset)
After ~60 s session expiration:
    active game may be settled as disconnect forfeit (or clock timeout first)
    -> game_state -> game_finished -> room_state (room game)
    expired room member removed -> player_left -> room_state (if room remains)
    session removed
```

Server 從偵測斷線並執行 Session disconnect 起保留 60 秒，不是從 Client 實際失去網路的瞬間開始計時。棋鐘持續計時，可能先於重連期限結束。等待期間保留 pid、房間成員／座位；配對與房間 waiting queue 已移除，不恢復舊順位。

### 10.2.1 Heartbeat（ping / pong）

```json
{"type":"ping"}
{"type":"pong","success":true}
```

- Client 應從 TCP connect 起每 10 秒發送 ping，即使閒置、對弈、觀戰或等待 Stockfish；未登入也可 ping。這是 Client 的排程責任，Server 不主動發 ping。
- Server 在 connection 建立時初始化 `last_seen`；以 `steady_clock` 計時。任何 `success:true` 的 response（含 pong）更新活動時間；invalid JSON、incomplete frame、unknown/failed request 不續期。
- 30 秒沒有成功 request 時，TCP layer 標記 closing，沿用 deferred cleanup 與原本 `handle_disconnect`。`select()` 約每秒喚醒；偵測時間並非硬即時，EOF/error 可提早斷線。一般 idle timeout 也適用未登入連線，但 pre-auth ping 可續期，尚無獨立的登入期限。
- `pong` 是 ping 的 ACK，不是遊戲 event。Client 應讓 heartbeat 經共用 TX queue/receiver，避免其他 thread 直接 recv 搶走 ACK。現行無 request_id，建議將 ping 也納入單一 pending ACK 排程；若 ACK 長時間未回且無法維持 heartbeat，停止舊連線並走重連流程。

### 10.2.2 Guest Session Resume（resume）

```json
{"type":"resume","resume_token":"<latest token>"}
{"type":"resume","success":true,"pid":0,"username":"Alice","resume_token":"<rotated token>"}
```

正常流程：

```text
Client: EOF/error or heartbeat failure -> close old socket, clear old pending requests/jobs
Client: TCP connect to same running Server / port
Client -> Server: resume(latest saved token), before any guest_login
Server -> Room online members (including resumed client): room_state, if still in room
Server -> Client: resume ACK (same pid, username, new resume_token)
Client: replace saved token; query current room/game/history as applicable
```

- 僅接受尚未登入的 connection、正確格式且未過期的 token、原 session 已離線。成功後舊 token 立即失效，必須保存新 token。正常 logout 或 session 到期亦使 token 失效。
- 無效、過期、已使用或原連線仍在線的 token 回覆 `{"type":"resume","success":false,"error":"resume_failed"}`；缺少必要欄位／型別錯誤回覆 generic `invalid_request`。拒絕不建立新身分。舊 connection 尚未被偵測離線時可有限重試（間隔退避），不要先 guest_login；期限屆滿後才進行新的登入流程。
- Room `room_state` **可能在 resume ACK 前到達**，receiver 必須接收並暫存／處理；resume 不主動推送完整 `game_state` 或 history。可查 `get_room_state` 找回 current_game，再用 `get_game_state(gid)` / `get_game_history(gid)` 同步 revision、FEN、棋鐘及棋譜（§8）。Direct/Training 需保存原 gid，目前沒有 `get_session_state` 查回遺失 gid 的入口。
- 若斷線期間棋局已結束，不會重播 `game_finished`；目前 active-game query 無法取回已移除的棋局，完整終局恢復仍待實作。不要假設恢復身分代表恢復舊棋局、配對順位或 pending jobs。
- Token rotation 的 ACK 若遺失，舊 token 可能已失效且 Client 未取得新 token；目前無 token delivery acknowledgement／恢復機制。Plain TCP 無加密，僅用可信課程展示網路。


### 10.3 Engine Recovery 與 Resource Safety

Stockfish Manager 預設 2 個 engine、最多 64 個 outstanding jobs（含執行中與等待中）、queue timeout 30 秒、engine restart cooldown 5 秒，另有 startup/search/stop deadlines。AI/assistance 設定搜尋時間 1000 ms、post-game 1500 ms（實際等待另含 queue、IPC、startup、排程）。Server 的內部 deadline 不等於固定 Client RTT SLA。Job queue 過滿或引擎故障可能產生失敗 ACK/result；Client 應允許合理等待、取消或重新操作，不要緊密 polling。

Engine Crash Recovery、RX/TX limit 與 FD capacity 已在開發者本機測試通過；相關限制已與上述 commit 的程式核對。資源超限被斷開後，其他正常 Client 不應受影響；不要嘗試無限制保留本地 pending buffer。

## 11. Handoff Checklist / 已知限制

Client 開發優先順序：

- [ ] TCP persistent connection、NDJSON RX/TX buffer、單一 receiver/dispatcher。
- [ ] ACK queue 與 generic error routing；Event 不能被 ACK wait 吃掉。
- [ ] Session / room / matchmaking state manager；私人申請與 rematch 為獨立狀態。
- [ ] 依權威 snapshot 渲染，區分 human / AI / spectator；不依靠 UI 推測 Server 狀態。
- [ ] Room Mode 單向 Arena 切換、指定玩家觀戰（含 pending）、Active Leave 結算事件與 ACK 順序。
- [ ] History 與 revision 同步，保存 final history；終局 ACK 不復活舊 game。
- [ ] Hint/evaluation/post-game job_id、取消、過期結果和 timeout 處理。
- [ ] Client 定期 ping、pong dispatch、30s 斷線處理、60s 內 guest resume、保存 rotated token；按 §10.2 重建狀態，測試 event-before-ACK。
- [ ] `list_players` 查詢與 UI 搜尋／刷新，依 `spectatable` / `requires_approval` 呼叫觀戰流程。
- [ ] 以雙 Client + Spectator 實際測試訊息交通；訓練、Undo、Replay 與 Engine Error 均驗證。

本階段仍不承諾：DB 持久化、帳號註冊登入、完整 rated wire workflow、原子 Session/Room/Game/History Snapshot、遺失 gid 與錯過終局結果的恢復、active logout、獨立 pre-auth timeout、TLS、通用 request ID / event sequence、跨連線訊息補送、固定頻率棋鐘推送、即時 Stockfish progress、公開房間成員預覽或完整 FIDE dead-position solver。Guest resume、Server heartbeat、全域在線玩家查詢已支援；正式 Client 整合尚待驗收。

### 文件與驗證來源

- `server/src/application.cpp`：request dispatch、授權、event routing、settlement、stockfish job results。
- `server/src/protocol.cpp`、`server/src/tcp_serv.cpp`：JSON framing、socket、buffer 與 event loop。
- `server/src/{game,room,session,matchmaking,rating,stockfish}.cpp`：各 domain state 與 lifecycle。
- `server/tests/test_application.py`：121-case 歷史回歸 114 PASS / 7 SKIP；加入 A102–A106 後 126 cases（119 PASS / 7 SKIP），另補跑六項 slow cases 全 PASS；加入 A107–A109 後 129 cases（128 PASS / 1 SKIP，541.576s；推定 A92）。最新加入 A110–A113，原始碼共 133 cases；開發者回報玩家列表 OK，尚無完整 133-case log。Session unit tests 開發者回報 11/11 PASS。
- 外部 API 技術筆記：[JSON](JSON_API.md)、[Chess](chess_api.md)、[Clock](clock_api.md)、[Random](random_api.md)、[Elo](elo_update.md)、[Stockfish / UCI](stockfish_api.md)。這些不是完整 wire message schema；本文件以訊息時序與行為契約為重點，欄位細節仍以 application serializers / handlers 與測試為準。

**版本核對：** 本次已核對 Server `main` [`a9d78630`](https://github.com/YuboDeng/NP_FINAL_PJ_NET_CHESS_ARENA/commit/a9d78630a33274c48cadaf2c09c0e8df7d8c75ee) 的新功能、handlers 與測試清單；未獨立重跑測試或驗證其他 branch、正式 GUI、DB 與跨機器整合。所有未完成行為均明確標記，不是既有 wire contract。
