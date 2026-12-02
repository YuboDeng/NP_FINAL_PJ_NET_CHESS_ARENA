# Random API — C++17 `<random>`

> NetChess Arena / Game Manager 開發筆記。重點：公平地分配黑白方。

## 1. Mental Model

C++ 的隨機數工具分為三層：

```text
random_device → seed → mt19937 → distribution → result
```

| API | Responsibility |
|---|---|
| `std::random_device` | 提供可用於初始化 generator 的數值 |
| `std::mt19937` | Pseudorandom Number Generator (PRNG) |
| `std::uniform_int_distribution<int>` | 取得指定整數範圍的均勻分布 |

## 2. Random Device — Seed

```cpp
#include <random>

std::random_device rd;
auto seed = rd();
```

`rd()` 呼叫物件的 `operator()`。通常使用作業系統提供的隨機來源，但 C++ 標準允許在缺乏非確定性來源時使用替代實作。不能單憑 API 名稱保證密碼學安全。

`rd.entropy()` 是實作提供的 entropy 估計，不是安全性證明。

## 3. Mersenne Twister — Engine

```cpp
std::mt19937 rng(123);
auto x = rng();
```

`mt19937` 是有內部狀態的確定性演算法。每次呼叫 `rng()` 都會取得下一個數值並推進狀態。

| API | 用途 |
|---|---|
| `std::mt19937 rng(seed)` | 用指定種子初始化 |
| `rng()` | 產生下一個值 |
| `rng.seed(seed)` | 重新初始化狀態 |
| `rng.min()` | 最小可能輸出，0 |
| `rng.max()` | 最大可能輸出，2^32 − 1 |

同一 seed 會得到相同的 engine 序列，適合測試。

```cpp
std::mt19937 a(123), b(123);
// a() == b()，連續呼叫也會一致（兩者同步前進）。
```

以下兩種寫法等價於用 `random_device` 取得一個 seed 初始化 engine：

```cpp
std::random_device rd;
std::mt19937 rng(rd());
```

```cpp
std::mt19937 rng{std::random_device{}()};
```

拆解：`std::random_device{}` 建立暫時物件；後面的 `()` 呼叫它；外層 `{...}` 初始化 `rng`。

## 4. Distribution — Mapping

```cpp
std::uniform_int_distribution<int> dist(0, 1);
int x = dist(rng);
```

整數分布包含上下界，這裡 0、1 各有相同機率。`dist` 本身不取代 engine，而是使用 engine 的輸出產生所需的分布。

| API | 用途 |
|---|---|
| `std::uniform_int_distribution<int>(a, b)` | 均勻整數，包含 a、b |
| `std::uniform_real_distribution<double>(a, b)` | 均勻實數，規格為 [a, b) |
| `std::bernoulli_distribution(p)` | 以機率 p 回傳 true，否則 false |
| `std::shuffle(first, last, rng)` | 隨機排列容器範圍（需 `<algorithm>`） |

例如六面骰：`std::uniform_int_distribution<int> dice(1, 6);`。

一般不建議 `rng() % n`：若 engine 的可能輸出數量不能被 n 整除，會有 modulo bias。對 `mt19937` 的 `% 2` 而言範圍剛好可整除，但使用 distribution 更能表達意圖。

## 5. Game Manager 實作

`include/game.hpp`：

```cpp
#include <random>

// game_manager 的 private member
std::mt19937 rng{std::random_device{}()};
```

`src/game.cpp`：在 `create_game()` 驗證完參數之後、建立 game 之前：

```cpp
#include <utility> // std::swap

// inside create_game():
std::uniform_int_distribution<int> dist(0, 1);
if (dist(rng) == 1)
    std::swap(p1, p2);
```

| 結果 | White | Black |
|---|---|---|
| 0 | p1 | p2 |
| 1 | p2 | p1 |

Game Manager 建立時初始化一次 engine，之後每局沿用相同 engine。distribution 可放在 function 內，不需要額外 member。

另一種等價且表意直接的方案：

```cpp
std::bernoulli_distribution swap_colors(0.5);
if (swap_colors(rng)) std::swap(p1, p2);
```

目前專題採用前一種 `uniform_int_distribution` 方案。Training Game 若由使用者選擇顏色，不應再任意交換。

## 6. 可獨立執行的測試

```cpp
#include <iostream>
#include <random>

int main() {
    std::mt19937 rng(123); // 固定 seed 方便重現
    std::uniform_int_distribution<int> dist(0, 1);
    int counts[2] = {0, 0};
    for (int i = 0; i < 10000; ++i)
        ++counts[dist(rng)];
    std::cout << counts[0] << ' ' << counts[1] << '\n';
}
```

兩個數量應大致接近 5000，不保證完全相等。不同標準函式庫實作的 distribution 映射方式可能不同；不要假設固定 seed 能讓所有平台的 distribution 序列一致。

## 7. Security Boundary

`mt19937` 適合棋局顏色分配、模擬、測試，不適合產生密碼、Session Token、Reconnect Token 或其他要求不可預測的安全憑證。安全 Token 需使用作業系統或可信密碼學函式庫提供的 CSPRNG。

目前 Game Manager 是單一事件迴圈管理狀態；若未來多執行緒同時操作同一個 RNG，需另外同步或隔離 engine。

## 8. 參考資料

- [cppreference — random](https://en.cppreference.com/w/cpp/numeric/random.html)
- [random_device](https://en.cppreference.com/w/cpp/numeric/random/random_device.html)
- [mersenne_twister_engine](https://en.cppreference.com/w/cpp/numeric/random/mersenne_twister_engine.html)
- [uniform_int_distribution](https://en.cppreference.com/w/cpp/numeric/random/uniform_int_distribution.html)
