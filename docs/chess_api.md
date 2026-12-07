# Chess API — Disservin/chess-library (C++17)

> NetChess Arena / Game Manager 開發筆記。這是棋規 Library，不是 Stockfish AI。

## 1. Dependency

本筆記依專案 GitHub `main` 中實際的 `server/third_party/chess/chess.hpp` 核對，該檔共 6760 行；`VERSION.txt` 記錄 upstream commit：

```text
e6ef6b7a54a38534864f4cdafe8354162cd3e23e
```

- Header-only：`#include "chess.hpp"`。
- 專案 Makefile 提供 `third_party/chess` 的 header search path。
- MIT License：保留 `LICENSE` 與原始著作權聲明；`VERSION.txt` 用於版本追蹤。
- 不負責 TCP、Room、棋鐘、認輸、Rating、AI 搜尋與遊戲歷史的永久保存。

## 2. Mental Model / Core Types

| Type | 用途 |
|---|---|
| `chess::Board` | 棋盤、輪到哪方、易位權、en passant、計數與歷史狀態 |
| `chess::Move` | Library 內部編碼的一步棋 |
| `chess::Movelist` | 合法走法集合 |
| `chess::Color` | 白方、黑方 |
| `chess::Square` | 棋盤格子 |
| `chess::Piece` / `chess::PieceType` | 棋子與棋子類型 |
| `chess::GameResultReason` / `chess::GameResult` | Library 的棋局結果列舉 |

```cpp
#include "chess.hpp"
chess::Board board{}; // 標準初始局面
```

## 3. Board State

| API | 回傳／作用 |
|---|---|
| `chess::Board{}` | 標準初始局面 |
| `board.setFen(fen)` | 嘗試設定 FEN，回傳 bool |
| `board.getFen()` | 完整 FEN 字串 |
| `board.sideToMove()` | 當前走棋方 |
| `board.at(square)` | 取得該格棋子 |
| `board.inCheck()` | 當前走棋方是否被將軍 |
| `board.halfMoveClock()` | 自上次兵移動或吃子後的半回合數 |
| `board.fullMoveNumber()` | FEN 的完整回合編號 |
| `board.hash()` | Zobrist hash，不是永久棋局 ID |
| `board.enpassantSq()` | 目前 en passant 目標格 |
| `board.castlingRights()` | 王車易位權利 |

```cpp
if (board.sideToMove() == chess::Color::WHITE) {
    // White to move
}
```

不需要另外在 `struct game` 保存 `turn`，棋盤就是 authoritative state。

### FEN — Position Serialization

標準開局：

```text
rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1
```

六個欄位：棋子配置、走棋方、易位權、en passant 目標、halfmove clock、fullmove number。FEN 適合傳給 client 顯示局面，但**不能單靠目前 FEN 恢復完整的 repetition history 或 undo history**。重播時應保留 initial FEN 與 UCI move history。

若允許自訂 FEN，需先確認輸入有效；`setFen()` 的成功不等於證明局面可由合法對局抵達。不要將不可信任的 FEN 直接交給正式棋局。

## 4. Legal Moves

```cpp
chess::Movelist moves;
chess::movegen::legalmoves(moves, board);
// 初始局面 moves.size() == 20

for (const auto &move : moves) {
    // 每個 move 是合法走法
}
```

| API | 用途 |
|---|---|
| `chess::movegen::legalmoves(moves, board)` | 列出合法走法 |
| `moves.size()` / `moves.empty()` | 查詢走法數量 |
| `board.isLegal(move)` | 檢查合理編碼的 move 是否合法 |
| `move.from()` / `move.to()` | 起點與內部終點 |
| `move.typeOf()` | NORMAL / PROMOTION / ENPASSANT / CASTLING |
| `move.promotionType()` | 升變棋子；只在 PROMOTION 使用 |

## 5. UCI / SAN

UCI 是適合 Client–Server 與 Stockfish 溝通的座標式走法，例如 `e2e4`、`e7e8q`、`e1g1`。SAN 是較適合人閱讀的棋譜，例如 `e4`、`Nf3`、`O-O`。

```cpp
chess::Move move = chess::uci::uciToMove(board, "e2e4");
std::string uci = chess::uci::moveToUci(move);
std::string san = chess::uci::moveToSan(board, move);
```

`uciToMove()` 是轉換，不是完整合法性檢查。可能回傳 `chess::Move::NO_MOVE`，且這個版本的 parser 不應直接用來驗證任意網路輸入。SAN 應在 makeMove 之前，依原局面產生。

注意：Library 內部易位的 `move.to()` 可能是 rook 的格子（例如 h1），不是國王最終格子 g1。對外使用 `moveToUci()` 的標準西洋棋格式，不直接拼接 `from()`、`to()`。

### 建議的網路輸入驗證方式

最簡單可靠的方式是列舉合法走法，直接比對其標準 UCI 字串。既避免不可信資料進入內部 move parser，也避免錯誤的易位編碼與升變字串被接受。

```cpp
// Example helper; 參考範例，並非要求新增同名 function。
#include <optional>
#include <string_view>

std::optional<chess::Move> find_legal_move(
    const chess::Board &board, std::string_view input) {
    if (input.size() != 4 && input.size() != 5)
        return std::nullopt;

    chess::Movelist moves;
    chess::movegen::legalmoves(moves, board);
    for (const auto &move : moves) {
        if (std::string_view(chess::uci::moveToUci(move)) == input)
            return move;
    }
    return std::nullopt;
}
```

呼叫端仍須檢查 JSON 型別、玩家身分、回合、gameid、revision、棋鐘與遊戲結果。此 helper 是參考範例，不代表一定要增加一個 Game Manager member function。

## 6. Make / Unmake Move

```cpp
chess::Board board;
chess::Move move = chess::uci::uciToMove(board, "e2e4");
if (move != chess::Move::NO_MOVE && board.isLegal(move)) {
    board.makeMove<true>(move);
    // board.sideToMove() == chess::Color::BLACK
    board.unmakeMove(move);
    // 回到初始局面
}
```

此範例的 UCI 字串為可信固定值；網路資料應採前節驗證。

**重要：** Header 中明確指出 `makeMove()` 的參數必須是合法走法，否則為 undefined behavior。`makeMove()` 本身不是 Validation API。

本版本 `makeMove` 是 `template <bool EXACT = false>`：使用 `makeMove<true>(move)`，只在對手能合法執行 en passant capture 時記錄 en passant 目標格，有利於精確的 repetition 判定。預設 `makeMove(move)` 不要求這種精確性。正式棋局與重播應一致採用 exact 版本；仍需針對相關邊界案例測試。

`unmakeMove(move)` 必須與先前的實際走法相符，依 LIFO 順序復原；Game Manager 仍須自行恢復棋鐘、move history、revision 與其他狀態。

## 7. Game Result / Draw Rules

| API | 意義（專案中的版本） |
|---|---|
| `board.isGameOver()` | `std::pair<GameResultReason, GameResult>` |
| `board.inCheck()` + `moves.empty()` | Checkmate |
| `!board.inCheck()` + `moves.empty()` | Stalemate |
| `board.isRepetition(2)` | 兩次先前出現 + 目前 = 三次重複 |
| `board.isRepetition(4)` | 四次先前出現 + 目前 = 五次重複 |
| `board.isHalfMoveDraw()` | halfMoveClock >= 100 |
| `board.halfMoveClock() >= 150` | 七十五步自動和棋的計數條件 |
| `board.isInsufficientMaterial()` | 基本雙方子力不足判斷，不涵蓋所有 dead positions |

`isGameOver()` 的 `GameResultReason` 包含 `CHECKMATE`、`STALEMATE`、`INSUFFICIENT_MATERIAL`、`FIFTY_MOVE_RULE`、`THREEFOLD_REPETITION`、`NONE`。Checkmate 時回傳 `GameResult::LOSE`，表示**當前走棋方輸棋**，不是固定指白方或黑方。

### 正式棋局不可直接套用 `isGameOver()`

實際 Header 會將五十步規則與三次重複直接視為 DRAW；我們的正式棋局設計則區分 claimable draw 和 automatic draw：

| Condition | 專題正式規則 |
|---|---|
| 三次重複、50 步 | 玩家可申請和棋（含符合規則的預定走法） |
| 五次重複、75 步 | 自動和棋 |
| Checkmate | 將死優先，包含達到 75 步的最後一步 |
| Stalemate / Dead position | 自動和棋；現行 Dead Position 僅保守辨識 material-based 子力不足 |
| 認輸、協議和棋、逾時 | Game Manager 處理，不是 Board API |

不要使用 `isRepetitionFast()` 作正式裁判；此版本明確說明 hash collision 可能造成 false positive。

### 本輪補強：單方面子力不足（2026-12-08）

Library 的 `isInsufficientMaterial()` 是雙方的基礎判定，不能直接回答「指定 Color 是否能將死對手」。本輪在 Game Manager 增加 `has_insufficient_material(const chess::Board&, chess::Color) const`，不修改第三方 header。判定採保守的 material-based 規則，不搜尋所有可能的合法棋步序列，也不呼叫 Stockfish。

| API | 用途 |
|---|---|
| `board.pieces(PieceType, Color)` | 指定顏色和棋子類型的 bitboard |
| `board.pieces(PieceType)` | 兩方同一棋子類型的 bitboard |
| `board.us(color).count()` | 指定顏色的棋子數，包含 King |
| `Bitboard::pop()` | 取出一個 set bit 的棋盤 index（修改該 bitboard 副本） |
| `chess::Square::same_color(a, b)` | 兩格是否同色 |
| `~color` | 對方顏色 |

| 指定方 | 對手 | Helper 回傳（子力不足） |
|---|---|---|
| K | K + Q | true |
| K + N | K | true |
| K + N | K + Q | true |
| K + N | K + R | false（不確定無法將死） |
| K + B | K + Q | true |
| K + B | K + N | false |
| K + N + N | K | false |
| K + B + N | K | false |
| K + P | K | false |

`true` 表示可由子力確定該方無法將死；`false` 只表示 helper 無法證明子力不足，**不代表一定存在可達將死局面，更不代表能強制將死**。雙馬對單王即是 possible mate 與 forced mate 的重要差別。具有封鎖兵線或特殊必然死局的局面仍未完整辨識。

### Game Manager 結算整合

- `check_board_result()`：先判定 checkmate / stalemate，再判定兩方皆確定子力不足，並保持五次重複及 75 步結算規則。
- `settle_timeout()`：判斷未逾時方的子力，若確定無法將死則 `outcome=draw`、`reason=timeout`。
- `resign()`：先檢查逾時，再判斷認輸者對手的子力；不足時 `outcome=draw`、`reason=resignation`。
- 對弈中 `leave_room` / `leave_seat` 沿用 `resign()`；不新增棋規 Enum 或 wire schema。Client 必須獨立解讀 outcome 與 reason。
- `disconnect_forfeit()` 的斷線判負政策本輪不變；完整 deadline ordering 留待 Session Reconnection 階段。

本輪測試：A99 `resignation_against_bare_king`、A100 `insufficient_material_auto_draw` 已在開發者新版 WSL log 中 PASS；A101 `timeout_against_bare_king` 本輪 SKIP。開發者表示舊跳過案例先前已測過，但本輪新增 A101 無獨立 PASS 紀錄。這不構成所有 FIDE dead-position 局面的完整驗收。規則參考 [FIDE Laws of Chess](https://handbook.fide.com/chapter/E012023) 5.1.2、5.2.2、6.9。

## 8. 最小 Smoke Test

```cpp
#include "chess.hpp"
#include <cassert>
#include <iostream>

int main() {
    chess::Board board{};
    const auto initial = board.getFen();
    chess::Movelist moves;
    chess::movegen::legalmoves(moves, board);
    assert(moves.size() == 20);
    auto move = chess::uci::uciToMove(board, "e2e4");
    assert(move != chess::Move::NO_MOVE && board.isLegal(move));
    board.makeMove<true>(move);
    assert(board.sideToMove() == chess::Color::BLACK);
    std::cout << board.getFen() << '\n';
    board.unmakeMove(move);
    assert(board.getFen() == initial);
    std::cout << "PASS\n";
}
```

存成 `tests/chess_smoke.cpp`，在 `server/` 下執行：

```bash
g++ -std=c++17 -iquote third_party/chess tests/chess_smoke.cpp -o /tmp/netchess_chess_smoke
/tmp/netchess_chess_smoke
```

第一行讀取本機原始碼並編譯至 `/tmp`（可能覆寫同名測試執行檔）；第二行執行本機測試程式。無網路、無 Git 修改。不要將 smoke test 放在 `src/`，否則 wildcard Makefile 可能編譯兩個 `main()`。

## 9. 來源與驗證範圍

- 專案實際 header：`server/third_party/chess/chess.hpp`，Git blob `60dabce83dd73860ae6cfce2f99c1712fa0f0a72`。
- 相關原始碼區段：Move 約 1237–1309 行；Board constructor 約 1989 行；makeMove 約 2123 行；repetition / result 約 2624–2747 行；UCI 約 6142–6230 行。
- [Upstream repository](https://github.com/Disservin/chess-library)
- [Upstream commit recorded in VERSION.txt](https://github.com/Disservin/chess-library/tree/e6ef6b7a54a38534864f4cdafe8354162cd3e23e)
- [Official documentation](https://disservin.github.io/chess-library/)

本筆記是針對專案需求的 API reference，不是整套 Library 的完整手冊。已核對 API 原始碼；本輪 Game Manager helper 依開發者確認的實作設計與本機測試 log 記錄。正式裁判、Undo、歷史同步及 Stockfish 整合已具備核心功能；完整特殊棋規、dead-position solver、獨立 Perft/Oracle 尚待驗收。本文範例未在本次審閱環境重新編譯；新版 Game Manager 最終原始碼及 commit 未獨立核對。
