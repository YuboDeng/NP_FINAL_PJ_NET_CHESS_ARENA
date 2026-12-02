# Clock API — C++17 `<chrono>`

> NetChess Arena / Game Manager 開發筆記。重點：棋鐘、回合計時、斷線計時。

## 1. Mental Model

| 概念 | C++ 型別 | 意義 |
|---|---|---|
| Duration | `std::chrono::milliseconds` | 一段時間長度 |
| Time Point | `std::chrono::steady_clock::time_point` | 某個 clock 的時間點 |
| Clock | `std::chrono::steady_clock` | 提供時間點的來源 |

`time_point - time_point = duration`；`time_point + duration = time_point`。

```cpp
#include <chrono>
using timestamp = std::chrono::steady_clock::time_point;
```

專題已在 `session.hpp` 定義 `timestamp`，可直接沿用。

## 2. API Quick Reference

| API | 用途 |
|---|---|
| `std::chrono::seconds(n)` | n 秒的 duration |
| `std::chrono::milliseconds(n)` | n 毫秒的 duration |
| `std::chrono::minutes(n)` | n 分鐘的 duration |
| `duration.count()` | 取得數值，單位由型別決定 |
| `std::chrono::duration_cast<T>(d)` | 轉換 duration 的單位／表示型別 |
| `std::chrono::steady_clock::now()` | 取得單調時鐘目前時間點 |
| `std::chrono::system_clock::now()` | 取得系統時間點 |
| `std::chrono::system_clock::to_time_t(t)` | 將 system_clock 時間點轉成 `time_t` |

## 3. Duration 與單位轉換

```cpp
std::chrono::milliseconds t = std::chrono::minutes(5);
// t.count() == 300000

t -= std::chrono::seconds(3);
// t.count() == 297000

using namespace std::chrono_literals;
auto limit = 60s;
auto interval = 250ms;
```

整數 duration 從較粗單位轉為較細單位時，通常可以直接轉換；反方向可能遺失精度，因此需要 `duration_cast`。

```cpp
std::chrono::milliseconds d(3500);
auto seconds = std::chrono::duration_cast<std::chrono::seconds>(d);
// seconds.count() == 3，不是 3.5
```

`duration_cast` 轉為整數時朝零截斷，並不是四捨五入。需要小數秒時可使用 `std::chrono::duration<double>(d).count()`。

## 4. Clock 的選擇

| Clock | 特性 | 專題用途 |
|---|---|---|
| `steady_clock` | 單調、不因牆上時鐘校正而倒退 | 棋鐘、心跳、重連期限 |
| `system_clock` | 現實日期時間，可能被調整 | 歷史紀錄、每日結算 |
| `high_resolution_clock` | 實作提供的高解析度時鐘，不保證單調 | 不必使用 |

`steady_clock` 的 epoch 不代表現實日期，也不能當作跨程序重啟的永久時間戳記。不同 clock 的 time_point 不應直接相減。

## 5. Game Manager 中的使用方式

目前的成員：

```cpp
std::chrono::milliseconds white_time;
std::chrono::milliseconds black_time;
timestamp curr_turn_started_at;
```

開局時：

```cpp
std::chrono::milliseconds duration = std::chrono::minutes(m);
// white_time = duration;
// black_time = duration;
// curr_turn_started_at = std::chrono::steady_clock::now();
```

每次走棋時，用同一次取得的 `now` 計算目前玩家已經思考多久：

```cpp
auto now = std::chrono::steady_clock::now();
auto elapsed = now - g.curr_turn_started_at;
auto &remaining = (g.board.sideToMove() == chess::Color::WHITE)
                  ? g.white_time : g.black_time;

if (elapsed >= remaining) {
    // Timeout：結束棋局，不接受這一步。
    // 勝負／和棋須由 Game Manager 依規則判斷。
}
```

以上為時間計算片段，不是完整走棋函式。只有通過逾時、身分、revision 與合法走法檢查，並成功執行走棋，才結算舊回合與切換回合：

```cpp
remaining -= std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
g.curr_turn_started_at = now;
```

注意：目前每回合轉為整數毫秒會丟掉不足 1ms 的時間。若希望避免累積誤差，可將內部棋鐘改為 `steady_clock::duration`，只在輸出時轉為毫秒。此為後續精度改善建議，不是目前已實作的修改。

### 範例時間軸（5 分鐘棋局）

| 事件 | 開局後時間 | 白方剩餘 | 黑方剩餘 |
|---|---:|---:|---:|
| 開局 | 0s | 300s | 300s |
| 白方走棋 | 5s | 295s | 300s |
| 黑方走棋 | 8s | 295s | 297s |
| 白方走棋 | 18s | 285s | 297s |

`curr_turn_started_at` 在上述四次事件更新，不等於固定不變的 `game_started_at`。

## 6. Tick / Event Loop

- 不需要每秒固定扣除一秒，也不需要每場棋局建立 thread。
- `handle_tick()` 可檢查 `now - curr_turn_started_at >= remaining`。
- 收到走棋時仍須重新檢查逾時，不能只依賴 tick。
- 查詢剩餘時間時可計算即時顯示值，並 clamp 至零；不必修改棋局狀態。
- 無限時間 Training Game 應明確表示為 untimed，不要把 0ms 誤當成無限時間。
- 斷線期間正式棋局繼續計時；重連期限是獨立的 deadline。

## 7. 參考資料

- [cppreference — chrono](https://en.cppreference.com/w/cpp/chrono.html)
- [steady_clock](https://en.cppreference.com/w/cpp/chrono/steady_clock.html)
- [duration_cast](https://en.cppreference.com/w/cpp/chrono/duration/duration_cast.html)

本筆記採 C++17；範例以目前討論的 Game Manager 欄位為準，不包含完整的 Game Manager 實作。
