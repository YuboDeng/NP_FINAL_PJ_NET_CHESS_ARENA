# NetChess Arena — Client & Stockfish 模組

客戶端有兩種介面，共用同一套網路、同步與 Stockfish 程式：圖形介面 `client_gui`（SFML）與文字介面 `client`。可獨立編譯與測試。它目前用的是 server 現有的訊息格式（`guest_login`、`create_room`、`make_move`、`move_made`、`game_state`…），之後整合時再統一。

## 環境
Ubuntu／WSL，g++（C++17）、`nlohmann-json3-dev`、`stockfish`（`/usr/games/stockfish`）。
棋盤規則沿用 `../server/third_party/chess/chess.hpp`。

```bash
cd client
make build        # 產生 ./client
make test         # 離線測試（不需要 server）：狀態、網路分段、Stockfish
python3 tests/online_test.py   # 需要先在另一個終端機跑 ../server/server（port 8080）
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
- 大廳：房間列表、建立房間（時間、模式、公開／私人）、快速配對；房主會看到私人房間的加入申請（核准／拒絕）。
- 房間：座位與 Ready、Arena／Rotation 排隊、觀戰者名單、聊天（下方輸入框直接打字）。
- 對局：雙方棋鐘、認輸、提和／接受和棋、提示（綠色）、翻轉棋盤；終局後可回放（←／→ 鍵或按鈕）、Stockfish 分析每一步、再戰。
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
`hint`、`eval on`、`bot <1-8>`、`analyze [depth]`、`ai [1-8] [white|black]`。

## 架構
| 檔案 | 內容 |
|---|---|
| `net_client` | 非阻塞 TCP、NDJSON 切行（處理分段、黏包、CRLF、部分寫入），給 `select()` 用的 fd |
| `client_state` | 客戶端狀態：pid、房間、棋局本地副本、revision 去重、斷號時重新同步、本地計時、預走、走法紀錄（回放用） |
| `engine` | Stockfish 子行程（fork/exec/pipe）、UCI 交握、難度 1–8、新請求會停掉舊搜尋並丟棄舊結果、賽後分析（失誤／錯著／漏著） |
| `chess_util` | 合法走法檢查、SAN、ASCII 棋盤、預走可行性 |
| `app` | 客戶端核心：處理 server 訊息、指令、預走、斷線自動重連（1→2→4→8 秒）、Stockfish 對弈／提示／分析；`step()` 跑一輪 `select()`（socket、Stockfish pipe） |
| `main.cpp` | 文字介面：把鍵盤輸入加進 `select()`，指令交給 `app` |
| `gui.cpp` | 圖形介面（SFML）：每一幀呼叫 `app.step(0)` 不阻塞地收資料，再畫棋盤與面板；滑鼠操作轉成和文字介面相同的指令 |

## 同步規則
- server 為準：`game_state` 一律覆蓋本地棋盤；`move_made` 只有在 revision 剛好 +1 且合法時才直接套用，否則送 `get_game_state` 重新同步。
- 本地棋盤推不出 server 的局面時，會送 `get_game_history` 取回完整走法。
- 計時：server 只在走棋時送剩餘時間，輪到的一方由客戶端自己倒數；超時判定仍由 server 決定。
- 預走：輪到對手時輸入的走法會先存起來，對手走完後若仍合法就立刻送出，否則取消。

## 需要跟 server 討論的地方
- 斷線重連：`guest_login` 每次都給新 pid，重連後無法回到原本的對局（目前只能重新登入，或以觀戰方式看原棋局）。需要 server 提供重連 token 或依帳號恢復 session。
- 沒有 heartbeat／ping，半開連線要靠 TCP 才能發現。
- 回應沒有 request id，同類型的請求連送兩次時無法對應回覆。
- server 已有 `create_training_game`，但沒有對應的請求，目前 AI 對弈是在客戶端本機跑（`ai` 指令）。
