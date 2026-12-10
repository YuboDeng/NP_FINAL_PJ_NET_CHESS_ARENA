# NetChess Arena

Network Programming Final Project · Group 10

NetChess Arena 是以 C++17 實作的多人西洋棋網路系統。Server 透過 TCP 與多個 Client 保持連線，提供房間、配對、觀戰及棋局管理，並整合 Stockfish，支援人機訓練、提示、局面評估與賽後分析。

## Features

- **Multiplayer rooms**：公開／私人房間、房主管理、聊天室、Casual / Manual / Arena / Rotation；非 Arena 模式可互換或切入 Arena，Arena 不可切出。
- **PvP**：隨機配對、再戰、棋鐘、合法走法驗證、和棋、投降、對弈中離房／離座觸發認輸結算，以及子力不足的和棋判定。
- **Spectating**：中途加入房間或指定在線參賽玩家觀戰（私人房仍需審核）、同步棋局及棋譜、觀戰事件廣播。
- **AI training**：Challenge / Assisted、可調棋力、選色、不限時或限時訓練、Hint、Evaluation、Undo。
- **Post-game analysis**：以歷史 ply 分析已結束棋局，支援取消非同步工作。
- **Session & reliability**：Guest Login/Resume Token、token rotation、60s reconnect retention、10s Client ping / 30s Server idle timeout；登入後可用 `list_players` 查詢在線玩家與觀戰資格。
- **Event-driven networking**：nonblocking TCP、`select()` I/O multiplexing、NDJSON framing、非同步 Stockfish process pool。

目前 Server 原始碼基準為 `main` commit [`a9d78630`](https://github.com/YuboDeng/NP_FINAL_PJ_NET_CHESS_ARENA/commit/a9d78630a33274c48cadaf2c09c0e8df7d8c75ee)（2026-12-10）。已核對最新 Port、Session Token、Heartbeat 與 Global Player Directory 實作；Server 可在不使用 DB 的情況下獨立啟動。129-case 本機回歸為 128 PASS / 0 FAIL / 1 SKIP；最新測試檔案共 133 cases，新增玩家列表測試由開發者回報 OK，尚無完整 133-case log。正式 Client/GUI 與 DB 整合不在此 Server 驗收聲明內。

## Architecture

```mermaid
flowchart LR
    C1[Client A] <-->|TCP / NDJSON| T[TCP Server]
    C2[Client B / Spectator] <-->|TCP / NDJSON| T
    T <--> A[Application / Dispatcher]
    A <--> S[Session Manager]
    A <--> R[Room Manager]
    A <--> G[Game Manager]
    A <--> M[Matchmaking Manager]
    A <--> E[Rating Manager]
    A <--> F[Stockfish Manager]
    F <-->|Nonblocking pipes / UCI| P[Stockfish processes]
```

Server 採單一應用程式 event loop，並非每個 Client fork 一個 process。Stockfish 使用獨立子進程；Application 與 Game Manager 保有權威棋局及玩家狀態。Client 透過 Request、ACK、Event 互動，不直接操作引擎；只執行 Client 的電腦不需要安裝 Stockfish。

## Getting Started — Server

### Requirements

Linux / WSL Ubuntu、C++17 compiler、GNU Make、Python 3（測試）、nlohmann/json 與 Stockfish。棋規 library 隨專案位於 `server/third_party/chess/`。

```bash
sudo apt update
sudo apt install build-essential nlohmann-json3-dev stockfish python3
```

Stockfish 只需安裝在執行 Server 的主機；僅連線的 Client 不需安裝 Stockfish。

預設 Stockfish executable：`/usr/games/stockfish`。預設 Server port：TCP `8080`。

### Build and run

在 repository root 執行：

```bash
cd server
make build
./server
```

預期輸出 `Server initialized successfully on port 8080`。可用 `./server 8081` 指定 port（1–65535）；多個 process 的房間、棋局、session 不共享。`make`（預設 target）也會 build 並直接執行 Server；`make clean` 移除執行檔。Server 保持執行，再從另一個 terminal 啟動 Client 或測試。

## Client Integration

**[Client–Server Protocol 交接文件](docs/PROTOCOL.md)** 是 Client Developer 的主要入口，說明：

- TCP / UTF-8 / NDJSON、persistent receive loop、ACK 與 Event 的區別。
- 登入、房間、開局、走棋、觀戰、配對、再戰、訓練與分析的完整訊息時序。
- Event routing、state synchronization、revision/history、job cancellation 與斷線限制。
- Guest login 回傳 `resume_token`；`resume` 恢復原 PID 並輪換 token。Client 必須保存最新 token、每 10 秒發送 `ping` 並接收 `pong`，重連後再查詢權威狀態。
- `list_players` 提供在線玩家、活動狀態及觀戰資格；私人房間仍需批准。

請勿將每次 `send()` 後收到的下一筆 JSON 一律當成 ACK；Server 可能先送 Event。實際 JSON 欄位以 Server handlers、serializers 與測試為準。

## Testing

在本機開啟乾淨的 Server（不要使用有其他玩家的環境），另一個 terminal 從 `server/` 執行：

```bash
python3 tests/test_application.py -v
```

上述指令執行合併版測試；未指定 PID 時 Engine Crash 與 FD Capacity 測試會跳過。若要執行包括這兩項的預設完整測試，先確認只有預期的本機測試 Server：

```bash
pgrep -ax server
# 將 12345 換成上一步確認的本機測試 Server PID
python3 tests/test_application.py -v -f --server-pid 12345
```

Crash test 會刻意終止指定 Server 的 Stockfish 子進程；resource tests 會施加資源壓力。僅對開發測試環境執行。既有 module tests 位於 `server/tests/`，供開發期間獨立驗證。現行 `--slow` 已修正舊版 decorator 問題，可啟用八項慢速 Application cases（含 heartbeat timeout）及 F19；測試 Client 已加入 keepalive，避免等待棋鐘或 session expiration 時被意外斷線。

```bash
python3 tests/test_application.py --port 8080 -v -f --slow --server-pid 12345
```

午夜測試需於台灣時間午夜前 15–90 秒，單獨以 `NETCHESS_MIDNIGHT_TEST=1 python3 tests/test_application.py ApplicationTests.test_92_arena_daily_midnight_settlement -v` 執行。

前一版已驗收紀錄（2026-12-08，commit `3f35d7b`）：

| Suite | PASS | SKIP |
|---|---:|---:|
| Application Regression | 86 | 6 |
| Final Integration | 14 | 1 |
| Robustness | 4 | 0 |
| Total | **104** | **7** |

`Ran 111 tests in 44.231s`，`OK (skipped=7)`。四項 robustness tests（engine crash/recovery、RX、TX、FD capacity）全部通過。該次 log 有七項慢速／午夜測試未執行；開發者補充舊的跳過案例先前已測過，故不能將本次 SKIP 等同從未驗收。

### 本輪 Room/Game 功能驗收（2026-12-08）

| Suite | PASS | FAIL | SKIP |
|---|---:|---:|---:|
| ApplicationTests（101） | 94 | 0 | 7 |
| FinalServerTests（20，含 robustness） | 20 | 0 | 0 |
| Total | **114** | **0** | **7** |

`Ran 121 tests in 109.969s`，`OK (skipped=7)`（開發者本機 log）。更新 A67，新增 A93–A101 與 F24。A93–A100、F24 通過，F19 斷線判負與 F20–F23 robustness 亦通過。A101（bare-king timeout）及 A39、A65、A66、A73、A82、A92 本次 SKIP。開發者確認舊的跳過案例先前已測過；舊測試結果屬歷史驗收回報，不計入本輪 PASS，且未提供逐項歷史 log。A101 是新增案例，本輪未驗收。


### Session Token / Heartbeat / Player Directory（2026-12-10）

| Suite / Run | Cases | PASS | FAIL | SKIP |
|---|---:|---:|---:|---:|
| Session Unit Tests（開發者回報） | 11 | 11 | 0 | 0 |
| Token integration + regression | 126 | 119 | 0 | 7 |
| 補跑 A39/A65/A66/A73/A82/A101 | 6 | 6 | 0 | 0 |
| Heartbeat integration + regression（541.576s） | 129 | 128 | 0 | 1 |
| Player Directory（A110–A113） | 4 | 開發者回報 OK | — | — |

最新 `main` 含 133 個 Application test cases；不將分次結果冒稱為單次 133-case PASS。129-case 的唯一 SKIP 推定為 A92，尚無完整逐項 log 確認。A92 需真實 UTC+8 午夜邊界；目前未取得通過紀錄。

從 `server/` 對獨立測試 Server 執行：

```bash
python3 tests/test_application.py --port 8080 -v -k test_102 -k test_103 -k test_104 -k test_105 -k test_106
python3 tests/test_application.py --port 8080 --slow -v -k heartbeat
python3 tests/test_application.py --port 8080 -v -k player_directory
```

A102–A106 驗證 token、lobby/room game resume；A107–A109 驗證 ping、timeout、resume；A110–A113 驗證玩家列表與各狀態。完整回歸仍以上方 `--slow --server-pid` 指令為準。

## Repository Guide

```text
README.md
NETCHESS_MASTER_CHECKLIST.md
server/
  include/           # Module interfaces
  src/               # Server implementation
  third_party/chess/ # Chess library
  tests/             # Unit/module and integration tests
  Makefile
docs/
  PROTOCOL.md        # Client-server handoff
  JSON_API.md        # nlohmann/json notes
  chess_api.md       # Chess library notes
  clock_api.md       # Clock notes
  random_api.md      # Randomization notes
  elo_update.md      # Rating notes
  stockfish_api.md   # Stockfish UCI / IPC notes
```

## Current Limitations

此 Server checkpoint 以 guest login 與記憶體狀態為主。Guest Token Resume、Heartbeat 與 Global Player Directory 已接入；尚未接入註冊登入、DB 持久化、完整 rated workflow、遺失 direct/training gid 的恢復、錯過終局的補查及 active logout。賽後分析使用有限 cache，重啟後不保留。棋鐘不定頻推送；子力不足採保守 material-based 判定，非完整 FIDE dead-position solver。TCP 尚無 TLS、通用 request ID 或跨連線 event replay，適用可信開發／課程展示環境。

第三方技術文件請見 `docs/`；使用系統安裝的 Stockfish（GPLv3），如另行散布引擎 binary 或其他第三方程式碼，應遵循各自授權。

---

> 版本說明：依 Server `main` [`a9d78630`](https://github.com/YuboDeng/NP_FINAL_PJ_NET_CHESS_ARENA/commit/a9d78630a33274c48cadaf2c09c0e8df7d8c75ee)、原始 README/Protocol/Checklist 與開發者測試結果更新；本次未獨立重跑測試。正式 Client ping/reconnect、DB 及跨機器驗收仍待完成。
