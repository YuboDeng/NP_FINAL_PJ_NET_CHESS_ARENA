# NetChess Arena — Client & Stockfish 模組

本目錄為 CLI/SFML 及 Qt 共用 Client Logic。正式交付介面為 [Qt 6 GUI](../gui/README.md)，使用 Qt 進行正式帳號、Rated、永久 History/Rankings。Legacy CLI/SFML 的 `f87fa8d` 更新已納入 main；本機 RC `9e25911` 的 build、93/93 Client checks 與 Qt/DB 整合通過，CLI Online（含 35 秒 heartbeat）及 SFML build 仍待驗收。

客戶端有兩種介面，共用同一套網路與同步程式：圖形介面 `client_gui`（SFML）與文字介面 `client`。可獨立編譯與測試，訊息格式依照 PROTOCOL。

連上 server 時，AI 功能一律由 server 的 Stockfish 處理（訓練對局、提示、評估、悔棋、賽後分析）；客戶端本機的 Stockfish 只用在離線模式（`--offline` 或還沒登入時的離線對弈），以及觀戰時的本機提示與分析。

## 環境
Ubuntu／WSL，g++（C++17）、`nlohmann-json3-dev`、`stockfish`（`/usr/games/stockfish`）。
棋盤規則沿用 `../server/third_party/chess/chess.hpp`。

```bash
cd client
make build        # 產生 ./client
make test         # 離線測試（不需要 server）：狀態、網路分段、Stockfish
python3 tests/online_test.py   # 需要先在另一個終端機跑 ../server/server（port 8080；--port 指定其他 port，--skip-idle 略過 35 秒的 heartbeat 測試）
```

## 圖形介面（GUI）
需要 SFML 2.5：`sudo apt install libsfml-dev`；沒有 sudo 權限時，可用 `apt-get download` 下載套件後解開到 `~/.local/sfml/root`，Makefile 會自動找到。
Windows 11 的 WSL 內建 WSLg，視窗會直接出現在 Windows 桌面上。

```bash
make gui                      # 產生 ./client_gui
./client_gui                  # 在右側面板輸入名字、按 Connect & log in；或直接跟 Stockfish 離線對下
./client_gui --name alice     # 啟動就自動連線並登入
```
- 拖曳棋子走棋（也可以點一下起點再點終點）；兵走到底線會跳出升變選單。
- 輪到對手時拖曳棋子 = 設定預走（紅色標示），右鍵取消。
- 大廳：房間列表、建立房間（時間、模式、公開／私人）、快速配對、線上玩家列表（可觀戰的對局有 Watch 按鈕，私人房間會送出觀戰申請）、跟 server 的 Stockfish 對下（難度、執白／執黑／隨機、assisted／challenge、時間）；房主會看到私人房間的加入申請（核准／拒絕）。
- 房間：座位與 Ready、Arena／Rotation 排隊、觀戰者名單、聊天（下方輸入框直接打字）；房主可切換房間模式（改成 Arena 要再按一次確認，之後不能改回）。
- 對局：雙方棋鐘、認輸、提和／接受和棋、翻轉棋盤；訓練對局（assisted）有提示（綠色）、評估、悔棋，challenge 模式沒有；終局後可回放（←／→ 鍵或按鈕）、逐步分析（自己下的棋由 server 分析，觀戰的棋用本機 Stockfish）、再戰。
- 沒登入時可以直接跟本機 Stockfish 離線對下（含提示）。
- 輸入框以 `/` 開頭會當成文字介面的指令執行，例如 `/help`、`/hint`。
- 測試／展示用：`--at 毫秒 動作` 可排程動作（`shot:檔名` 截圖、`drag:e2e4` 拖曳、`click:x,y` 點擊、`quit`，其他字串當指令）。

## 文字介面（CLI）
```bash
./client --name alice                 # 連 127.0.0.1:8080 並自動登入
./client --offline                    # 不連 server，可下 `ai 3` 跟 Stockfish 對弈
./client --host 1.2.3.4 --port 8080 --json   # --json 會印出收送的原始訊息
```
輸入 `help` 看全部指令。常用：`create <名稱> [分鐘] [casual|manual|arena|rotation]`、`join <rid>`、`watch <rid>`、`seat`、`ready`、
`quick [分鐘]`（配對）、直接輸入 UCI 走法（如 `e2e4`、`e7e8q`）、`resign`、`draw`、`board`、`replay [n|next|prev|first|last]`、
`train [1-8] [white|black|random] [assisted|challenge] [分鐘]`（跟 server 的 Stockfish 對下）、`hint`、`eval`、`undo`、`cancel`、
`analyze [local|stop]`、`players`（線上玩家）、`spectate <pid>`（觀戰某位玩家）、`mode <casual|manual|arena|rotation>`（房主切換模式）、
離線用：`ai [1-8] [white|black]`、`eval on|off`、`bot <1-8>`。

| 功能 | 連線時（server） | 離線／觀戰（本機 Stockfish） |
|---|---|---|
| AI 對弈 | `create_training_game` | `ai` |
| 提示 | `request_hint`（只限 assisted 訓練局） | `hint` |
| 評估 | `request_evaluation`（只限 assisted 訓練局） | `eval` |
| 取消 | `cancel_assistance`、`cancel_post_game_analysis` | — |
| 悔棋 | `undo_move` | — |
| 賽後分析 | `request_post_game_analysis` 逐手請求（只限對局雙方） | `analyze local` |

server 的結果以 `job_id` 對應，並檢查 `gid` 與 `revision`；局面已經變了的結果會丟掉。

## 連線維持與斷線恢復
- Heartbeat：連線期間每 10 秒送一次 `ping`（server 30 秒沒收到請求就會斷線）；`pong` 不顯示。
- 登入後保存 `guest_login` 回傳的 `resume_token`。斷線後自動重連（1→2→4→8 秒），重連時先送 `resume`，成功就拿回原本的 pid、房間與座位，並換成新的 token。
- 房間對局由 `room_state` 找回；對 AI 的訓練局與配對對局則用斷線前記下的 gid 送 `get_game_state` 取回，接著可以繼續下。
- `resume` 失敗時（例如 server 重啟過、超過 60 秒）會再試兩次，之後改用 `guest_login` 重新登入（新的 pid）。`logout` 會清掉 token。
- 斷線時進行中的 server 提示、評估、賽後分析會被取消，需要重新請求。

## 架構
| 檔案 | 內容 |
|---|---|
| `net_client` | 非阻塞 TCP、NDJSON 切行（處理分段、黏包、CRLF、部分寫入），給 `select()` 用的 fd |
| `client_state` | 客戶端狀態：pid、房間、棋局本地副本、revision 去重、斷號時重新同步、本地計時、預走、走法紀錄（回放用） |
| `engine` | 本機 Stockfish 子行程（fork/exec/pipe）、UCI 交握、難度 1–8、新請求會停掉舊搜尋並丟棄舊結果；賽後分析的計分（失誤／錯著／漏著），評估值可以來自本機或 server |
| `chess_util` | 合法走法檢查、SAN、ASCII 棋盤、預走可行性 |
| `app` | 客戶端核心：處理 server 訊息、指令、預走、heartbeat、斷線自動重連與 session 恢復、server AI 請求與結果、離線時改用本機 Stockfish；`step()` 跑一輪 `select()`（socket、Stockfish pipe） |
| `main.cpp` | 文字介面：把鍵盤輸入加進 `select()`，指令交給 `app` |
| `gui.cpp` | 圖形介面（SFML）：每一幀呼叫 `app.step(0)` 不阻塞地收資料，再畫棋盤與面板；滑鼠操作轉成和文字介面相同的指令 |

## 同步規則
- server 為準：`game_state` 一律覆蓋本地棋盤；`move_made` 只有在 revision 剛好 +1 且合法時才直接套用，否則送 `get_game_state` 重新同步。
- 本地棋盤推不出 server 的局面時，會送 `get_game_history` 取回完整走法。
- 計時：server 只在走棋時送剩餘時間，輪到的一方由客戶端自己倒數；超時判定仍由 server 決定。
- 預走：輪到對手時輸入的走法會先存起來，對手走完後若仍合法就立刻送出，否則取消。

## 需要跟 server 討論的地方
- 回應沒有 request id，同類型的請求連送兩次時無法對應回覆。
