# Stockfish API — UCI / POSIX IPC (C++17)

> NetChess Arena / Stockfish Manager 開發筆記。這是外部引擎的 API reference，不是 Client–Server JSON Protocol，也不是已實作的 Manager interface。

## 1. Dependency

依本機 WSL Ubuntu 實際測試（2026-12-06）：

| Item | Verified value |
|---|---|
| Ubuntu package | `17-1build1` |
| UCI engine identification | `Stockfish 17.1` |
| Executable | `/usr/games/stockfish` |
| Handshake | `uciok`, `readyok` |
| Search | `go movetime 1000`，收到 `bestmove` |
| NNUE networks | `nn-1c0000000000.nnue`, `nn-37f18f62d772.nnue` |

```bash
sudo apt update
sudo apt install stockfish
dpkg -s stockfish | grep Version
/usr/games/stockfish
```

以 `id name` 確認引擎版本；package version 不必與引擎 banner 完全一致。建議 deployment 記錄實際版本並允許設定 executable path。不需要 link Stockfish 的 C++ 原始碼。Stockfish 採 GPLv3；若隨專案散布 binary，須遵守相應的授權及原始碼提供義務。使用系統安裝的 executable 可避免在 repo 內複製 binary。

## 2. Mental Model

```text
Client <-- TCP / NDJSON --> Application
                              |        |
                         Game Manager  Stockfish Manager
                                       | stdin / stdout pipes
                                       v
                                   Stockfish process
```

- Game Manager：權威棋盤、合法走法、棋鐘、revision、終局及 undo。
- Stockfish：接收局面與搜尋限制，提供候選走法、評估及 PV；不管理玩家或正式棋局。
- Stockfish Manager（待設計）：管理子進程、UCI、非阻塞 I/O、工作與結果。
- Application：驗證使用權限、決定搜尋時機、確認結果仍對應當前棋局，再呼叫 Game Manager。

UCI 是逐行文字協議。直接輸入 `e2e4` 不是有效 command；要用 `position startpos moves e2e4` 設定局面。

## 3. UCI Command Quick Reference

| Command (server → engine) | 用途 / 回應 |
|---|---|
| `uci` | 宣告 UCI 模式；`id`, `option`, 最後 `uciok` |
| `isready` | 同步就緒；`readyok`，不代表搜尋已停止 |
| `setoption name Threads value 1` | 搜尋 thread 數；不一定有直接 ACK |
| `setoption name Skill Level value 10` | 控制棋力 |
| `ucinewgame` | 新棋局／清理前一局的搜尋資訊；後接 `isready` |
| `position startpos moves e2e4 e7e5` | 從初始局面重建歷史 |
| `position fen <initial FEN> moves <UCI moves>` | 從指定初始局面重建歷史 |
| `go movetime 1000` | 限時搜尋（ms）；`info` 與 `bestmove` |
| `go depth 12` | 限制搜尋深度 |
| `go nodes 100000` | 限制搜尋節點數 |
| `go wtime 300000 btime 300000 winc 0 binc 0` | 依雙方棋鐘及 increment 搜尋（ms） |
| `stop` | 要求停止搜尋；等待該搜尋的 `bestmove` |
| `quit` | 結束引擎 |

`go infinite` 不會自行依一般時間限制結束，正式工作不採用。`d`、`eval`、`bench` 是 Stockfish 特有的診斷指令，不用作正式搜尋介面。

## 4. Handshake & Options

每個 process 啟動後：

```text
S -> E: uci
E -> S: id name Stockfish 17.1
E -> S: option name ...
E -> S: uciok
S -> E: setoption name Threads value 1
S -> E: setoption name Hash value 16
S -> E: setoption name Ponder value false
S -> E: setoption name MultiPV value 1
S -> E: setoption name UCI_Chess960 value false
S -> E: setoption name UCI_LimitStrength value false
S -> E: isready
E -> S: readyok
```

以上是建議初始化流程；本機已測試 `uci`、Threads、Hash、Skill Level、`isready`，其他 option 的存在已由本機 `uci` 輸出確認。應等待 `uciok` 後設定 options，再等待 `readyok`。每條 command 以 `\n` 結尾；不在搜尋中修改 options。

### Verified options (Stockfish 17.1)

| Option | Type | Default | Local range | 用途 |
|---|---|---|---|---|
| Threads | spin | 1 | 1–1024 | 每個 engine 搜尋 thread 數 |
| Hash | spin | 16 | 1–33554432 | Hash table MB，非整個 process 的記憶體 |
| Skill Level | spin | 20 | 0–20 | 降低實際出招強度 |
| UCI_LimitStrength | check | false | true/false | 啟用 Elo 限制，優先於 Skill Level |
| UCI_Elo | spin | 1320 | 1320–3190 | 引擎目標棋力，非專案 rating |
| MultiPV | spin | 1 | 1–256 | 多條候選分析路線 |
| Ponder | check | false | true/false | 對手思考時預先搜尋 |
| UCI_Chess960 | check | false | true/false | Chess960 模式 |
| UCI_ShowWDL | check | false | true/false | 引擎估計 W/D/L |
| Move Overhead | spin | 10 | 0–5000 | 時間管理預留 ms |
| Clear Hash | button | — | — | 清空 hash |

其餘本機 options：Debug Log File、NumaPolicy、nodestime、SyzygyPath、SyzygyProbeDepth、Syzygy50MoveRule、SyzygyProbeLimit、EvalFile、EvalFileSmall。現階段不需對 client 暴露。

建議只解析必要 option 名稱、型別及上下限，不寫死 option 行序；名稱可能包含空格。缺少必要 option 時應回報不相容，而非默默假設成功。不要允許 client 傳任意 `setoption`，尤其檔案路徑及資源設定。

AI_MOVE 可依 difficulty 設定 Skill Level；HINT、EVALUATION、POST_GAME_ANALYSIS 建議設為 20，以免把弱化出招當作最佳建議。Pool 重用時需恢復每個 job 的設定，不能讓前一個低難度 job 污染下一個分析 job。這些是待確認的專案政策，不是 UCI 規定。Elo 不保證等於實際人類或本站 rating。

## 5. Position & Move History

```text
position startpos
position startpos moves e2e4 e7e5 g1f3
position fen rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 moves e2e4
```

每次 job 都傳完整 position，不依賴引擎保存前一次局面。現行 Game Manager 從標準初始局面開始，優先使用 `startpos moves` 及目前有效 UCI history。若未來支援自訂開局，使用 initial FEN + 該局的完整有效 history。不要使用 current FEN 再附上整局歷史，否則會重複套用走法。只有 current FEN 時可分析當下局面，但缺少先前重複局面資訊。

現有 API（`server/include/game.hpp`）：

```cpp
auto snapshot = games.get_game_snapshot(gid);
auto history = games.get_game_history(gid);
// 確認兩者存在且對應同一 revision 後：
std::string command = "position startpos";
if (!history->empty()) {
    command += " moves";
    for (const auto &record : *history)
        command += " " + chess::uci::moveToUci(record.move);
}
command += '\n';
```

以上只是組裝指令範例，不是完整 handler。引擎回傳走法仍需 Game Manager 驗證；UCI promotion 例如 `e7e8q`，標準易位例如 `e1g1`。

## 6. Search — verified local smoke test

在互動式 terminal 內依序輸入，等待 handshake、再等待 `bestmove`：

```text
uci
setoption name Threads value 1
setoption name Hash value 16
setoption name Skill Level value 10
isready
ucinewgame
isready
position startpos moves e2e4 e7e5 g1f3
go movetime 1000
```

本機實際最後一筆搜尋資訊（節錄）：

```text
info depth 16 seldepth 23 multipv 1 score cp -25 nodes 303760 nps 303456 hashfull 109 tbhits 0 time 1001 pv g8f6 f3e5 ...
bestmove g8f6 ponder f3e5
```

| Field | Meaning |
|---|---|
| depth | 主要搜尋深度（ply） |
| seldepth | 選擇性搜尋深度（ply） |
| multipv | 候選線編號（從 1 開始） |
| score cp -25 | 搜尋根局面走棋方的評估；本例黑方 -25 cp |
| nodes | 搜尋節點數 |
| nps | 每秒節點數 |
| hashfull | Hash table 使用程度（千分比） |
| tbhits | Tablebase 命中數 |
| time | 搜尋時間 ms |
| pv | 變化路線（UCI moves） |
| bestmove | 搜尋結束時引擎實際選擇的走法 |
| ponder | 預測下一步，可省略 |

本例 `g8f6` 為黑方合法走法；1000ms 搜尋實際回報 1001ms。`go movetime` 是搜尋限制，不是整個 job（含 queue、IPC、初始化）的硬 deadline。不要以此代替 Server 棋鐘。實際 bestmove、depth、nodes 會隨版本、負載、難度與硬體不同。測試不應要求固定走法。

### Score perspective

`score cp N` 和 `score mate N` 以根局面的走棋方為視角。若要統一白方視角：white to move 時保留，black to move 時反號；bound 也須反轉（lowerbound ↔ upperbound）。本機 -25 cp（黑方）即白方 +25 cp。Stockfish 現代 cp 數值經正規化，不能精確等同實際子力差。

`score mate N` 表示以走棋方視角的將死距離（moves，不是 cp），正數為可將死對方，負數為被將死；保留獨立 score type，不用任意大 cp 代替。`mate 0` 等終局仍以 Game Manager 判定為準。若出現 `lowerbound` / `upperbound`，不要當作精確評估。

### Parsing rules

- `info string ...` 為診斷文字，不當作搜尋分數。
- 依關鍵字解析，不依固定欄位位置；忽略不認識的欄位。
- `pv` 後是走法序列；保留完整的一筆有效 info（depth、score、pv 同一筆），不要將不同深度混接。
- 正常搜尋以 `bestmove` 結束，可能附帶 `ponder`；低 Skill Level 下實際選擇未必等於之前 PV 首步。
- 處理 `bestmove (none)` 或 `0000` 等無走法情況，不送進正常 make_move；無合法棋步應交由 Game Manager 處理。
- 僅在對應 active job 的搜尋期間接收分析資訊；數字轉換、長度、格式錯誤不能令 server 崩潰。

## 7. POSIX Process & IPC API

| API | 用途 |
|---|---|
| `pipe()` / `pipe2(O_CLOEXEC)` | 建立單向 byte stream（Linux 可用 pipe2） |
| `fork()` | 建立子進程 |
| `dup2(oldfd, STDIN_FILENO)` | 重導子進程 stdin |
| `dup2(oldfd, STDOUT_FILENO)` | 重導子進程 stdout |
| `execl(path, path, (char*)nullptr)` | 執行指定 Stockfish binary，成功不返回 |
| `_exit(127)` | child exec 失敗後退出，不跑父程序析構／flush |
| `close(fd)` | 關閉不需要的 descriptor |
| `fcntl(fd, F_GETFL)` / `F_SETFL` | 保留 flags 並設定父端 `O_NONBLOCK` |
| `fcntl(fd, F_SETFD, FD_CLOEXEC)` | 防止 fd 泄漏到 exec 後的 process |
| `select()` | 同時監控 socket 與 pipes |
| `read()` / `write()` | 收發 bytes，處理 partial I/O |
| `waitpid(pid, &status, WNOHANG)` | 非阻塞回收子進程 |
| `kill(pid, SIGTERM)` / `SIGKILL` | shutdown timeout 後升級終止 |

```text
parent write_fd ---> [stdin pipe] ---> child STDIN_FILENO
parent read_fd  <--- [stdout pipe] <-- child STDOUT_FILENO
```

Child 關閉原始及無用 pipe ends；parent 關閉 child ends。避免 child 繼承 listenfd、client sockets、其他 engines 的 pipes：socket/accept 與 pipes 設 CLOEXEC，或採明確關閉策略；注意 dup2 遇到 oldfd == newfd 的特殊情況。stderr 與 UCI stdout 分離（繼承或獨立處理），避免未讀 stderr pipe 塞滿。父端設 nonblocking，不要讓子端 stdin/stdout 也被誤設 nonblocking。fork/exec 失敗須清理所有已取得資源；若之後增加 DB worker thread，child 在 fork 到 exec 之間只執行 async-signal-safe 操作。

## 8. Nonblocking Read / Write & select

每個 engine 都需要 RX/TX buffer。Pipe 不提供 message framing，`read()` 可能收到半行或多行。

```cpp
char buf[4096];
ssize_t n = read(read_fd, buf, sizeof(buf));
// n > 0: rx_buffer.append(buf, n)，提取所有完整 '\n' 行
// n == 0: EOF，進入故障處理
// n < 0: EINTR/EAGAIN/EWOULDBLOCK 可重試；其他錯誤視為失敗
```

逐行取出並移除尾端可能存在的 `\r`；未完成行保留。RX/TX buffer 應有大小上限，並限制每次 event-loop 處理量以避免 engine 大量 info 餓死 network I/O。

```cpp
ssize_t n = write(write_fd, tx_buffer.data(), tx_buffer.size());
// n > 0: 只移除成功寫入的 n bytes
// EINTR/EAGAIN/EWOULDBLOCK: 保留剩餘資料
// EPIPE: engine failed
```

Pipe 不能使用 socket 的 `send(MSG_NOSIGNAL)`；Server 必須處理 SIGPIPE（例如明確 ignore，並檢查 EPIPE）。每輪重建 fd_sets，read fd 放入 rset；只有 TX buffer 非空才將 write fd 放入 wset；更新 maxfd，檢查 `0 <= fd < FD_SETSIZE` 後才能 FD_SET。避免對已關閉或已被 OS 重用的 fd 使用舊 readiness；故障清理與新增 process 要安排在安全階段。

現行 `tcp_serv::run()` 只監控 TCP sockets，尚未暴露外部 fd hook；未來需擴充 protected interface，讓 Application/Stockfish Manager 註冊 pipe interests 並 dispatch readiness。這是後續設計，不是現有 API。不要在 `handle_msg()` 內同步等待引擎輸出，也不要另外建立 blocking select loop。

## 9. Search Lifecycle & Cancellation

建議 lifecycle（名稱尚未凍結）：

```text
WAIT_UCIOK -> WAIT_READYOK -> IDLE
IDLE -> PREPARING (options / newgame / readyok) -> SEARCHING
SEARCHING -> bestmove -> IDLE
SEARCHING -> STOPPING -> discard old bestmove -> IDLE
any state -> failure / cleanup -> reap / optional restart
```

- 一個 engine 同時間只能執行一個 search；UCI 本身不含 project Job ID。
- Manager 在本地保存 job identity（job ID、gid、revision、purpose、必要的 request identity），結果必須與原 job 綁定。
- Queued job 可直接移除；已開始搜尋則標為取消，送 `stop` 並等待該次 `bestmove`，丟棄結果。若 go 尚在 TX buffer 或部分送出，必須區分未送出與已送出，保證指令 framing；不能任意截斷半條指令。
- `readyok` 不是搜尋完成訊號。未等到舊 `bestmove` 前不可啟動下一次搜尋。
- 使用 `steady_clock` 管理 handshake、queue、search、stop 與 shutdown deadlines。超時且未正常停止時，終止並回收 process；不能反覆無限重啟。
- 正常 shutdown：停止接受工作、通知／取消 pending jobs、送 quit、關閉 fd、回收 child；超時升級 TERM/KILL。運作中以 WNOHANG 回收，不阻塞 TCP loop。
- 每個 accepted job 應有唯一終止結果（success/cancelled/failure），取消後不再發布有效 move 或 evaluation。

Pool 數量、queue 上限、搜尋時間、restart policy 待下一節設計。初始實驗可使用一個 engine，再擴充有限 pool；每個 engine 的 Hash 只是記憶體的一部分，本機 log 的 NNUE 網路大小約 133 MiB 與 6 MiB，不可將 16 MB Hash 當作總 RAM 使用量。

## 10. Application Integration Boundary

現有 Game Manager 已有 `create_training_game()`、`make_move()`、`undo_move()`、`can_request_assistance()`、`get_game_snapshot()`、`get_game_history()`。

| Purpose | Application responsibility |
|---|---|
| AI_MOVE | 確認 training、AI turn、gid/revision；以 `games.make_move(gid, std::nullopt, revision, uci)` 套用合法走法 |
| HINT | 驗證 assisted training 權限；結果只回給申請者，不修改棋盤 |
| EVALUATION | 驗證權限，輸出 score type、value、perspective、depth；不修改棋盤 |
| POST_GAME_ANALYSIS | 使用已完成棋局的 immutable history/position；不修改 live game |
| Undo | 由 Game Manager 恢復棋盤及棋鐘；取消舊 revision 的搜尋，依新局面重新安排 |

Game Manager 在 AI_MOVE 套用時仍須檢查 revision、turn、合法性及 timeout。舊 job 不得影響新 revision 或已刪除的 game；搜尋中 resign、undo、disconnect 或 timeout 要依後續生命週期政策取消相應工作。Challenge 不開放即時 hint/evaluation/undo；正式 multiplayer 禁止利用 live analysis 取得提示。Post-game analysis 要另行保存或由 DB 取得已結束的棋局資料，因目前 `settle_game()` 會移除 game。尚未實作 Client JSON API，本文不凍結 wire protocol。

## 11. Independent Testing Plan

| Test | Expected behavior |
|---|---|
| Real engine handshake | uciok、readyok、必要 options |
| Real engine search | 收到合法 UCI move，非固定 bestmove |
| Mock engine partial I/O | 半行、多行、短寫及額外 info 正確處理 |
| Parser | cp/mate/bounds、pv、ponder、未知欄位、無走法 |
| Cancel / stale results | stop 後舊結果被丟棄，新工作不被污染 |
| Crash / bad executable | 正確回報故障、關閉 fd、回收 child |
| Timeout / shutdown | 不阻塞 event loop、不產生 zombie |
| Pool / overload | 限制並行數及 queue、每工作只終止一次 |
| Integration | TCP 與 engine 並行；AI、Hint、Undo、Timeout、Resign |

手動 smoke test 已由使用者本機完成；以上 C++ 程式片段、取消流程、pool 和 select 整合尚未實作或執行測試。

## 12. Sources & Verification Scope

- 本機 WSL terminal 實際輸出（2026-12-06）：版本、option ranges、handshake、1000ms search。這是本文版本特定資訊的依據。
- [Official Stockfish UCI & Commands](https://official-stockfish.github.io/docs/stockfish-wiki/UCI-&-Commands.html)
- [Official Stockfish FAQ](https://official-stockfish.github.io/docs/stockfish-wiki/Stockfish-FAQ.html)
- [Stockfish 17.1 source/release](https://github.com/official-stockfish/Stockfish/tree/sf_17.1)
- [UCI specification](https://backscattering.de/chess/uci/)
- Linux man pages: `man 2 pipe`, `man 2 fork`, `man 2 dup2`, `man 3 exec`, `man 2 fcntl`, `man 2 select`, `man 2 read`, `man 2 write`, `man 2 waitpid`.
- NetChess Arena: `server/include/game.hpp`, `server/include/tcp_serv.hpp`, `docs/chess_api.md`, `NETCHESS_MASTER_CHECKLIST.md` (B-ENG-01–08, S-INT-03).

本文以已驗證的 Stockfish 17.1 為基準，官方文件可能對應其他版本。資源上限、Manager types、function signatures、搜尋排程及 JSON Protocol 留待 Architecture Design 決定；本文件不代表這些功能已經完成。
