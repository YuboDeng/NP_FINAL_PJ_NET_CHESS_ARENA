# nlohmann/json — C++ JSON Library API 筆記

> NetChess Arena｜Network Programming Final Project  
> 適用環境：C++17、Linux / WSL Ubuntu

本文件整理專案常用的 JSON API，供開發 Client、Server 與 Protocol Module 時查閱。

## 1. JSON 的用途

JSON（JavaScript Object Notation）是一種資料交換格式，不是資料庫。SQL 則是操作關聯式資料庫的語言。

在本專案中：

- **JSON**：表示 Client 與 Server 之間的 Request、Response 與 Event。
- **TCP**：負責傳輸資料。
- **SQLite / SQL**：負責永久儲存與查詢帳號、戰績等資料。

我們使用 NDJSON（Newline-Delimited JSON），即每筆 JSON 訊息以一個換行字元 `\n` 結尾。

## 2. 安裝與使用

```bash
sudo apt update
sudo apt install nlohmann-json3-dev
```

```cpp
#include <nlohmann/json.hpp>

using json = nlohmann::json;
```

`nlohmann/json` 是 Header-only Library，不需要額外的 linker flag。

## 3. 建立 JSON Object

```cpp
json response = {
    {"type", "guest_login"},
    {"success", true},
    {"pid", 0}
};
```

對應的 JSON：

```json
{"type":"guest_login","success":true,"pid":0}
```

也可以逐一設定欄位：

```cpp
json response = json::object();
response["type"] = "guest_login";
response["success"] = true;
response["pid"] = 0;
```

JSON Object 的不同欄位可以有不同的資料型別。欄位排列順序不影響 JSON Object 的語意。

## 4. `json::parse()` — 解析 JSON

將 JSON 格式的字串轉換成 `json` 物件（Deserialization）。

```cpp
std::string msg = R"({"type":"guest_login","username":"Alice"})";
json request = json::parse(msg);
```

- Input：JSON 格式字串，例如 `std::string`。
- Output：`json`。
- 格式不合法時，預設拋出 `json::parse_error`。
- JSON 前後可以有合法的 whitespace，例如空白、`\n`、`\r`、`\t`。
- 解析成功不代表它一定是 Object，也可能是 Array、Number 等型別。

## 5. `dump()` — 序列化 JSON

將 `json` 物件轉換成 `std::string`（Serialization）。

```cpp
std::string msg = response.dump();
```

例如：

```json
{"pid":0,"success":true,"type":"guest_login"}
```

若要美化輸出供人閱讀：

```cpp
std::cout << response.dump(4) << '\n';
```

`4` 代表每層縮排四個空白。

**專案注意事項：** 網路傳輸應使用 `dump()`，不要使用 `dump(4)`，以免 JSON 內部的實際換行干擾 NDJSON framing。`dump()` 不會自動加入結尾的換行，因此由 Protocol Module 加上 `"\n"`。

## 6. `at()` 與 `operator[]` — 存取欄位

```cpp
json request = {
    {"type", "guest_login"},
    {"username", "Alice"}
};

json a = request.at("username");
json b = request["username"];
```

| API | 欄位存在 | 欄位不存在 |
|---|---|---|
| `j.at("key")` | 取得欄位 | 拋出 `json::out_of_range` |
| `j["key"]`（非 const Object） | 取得欄位 | 自動建立值為 `null` 的欄位 |

對 `const json` Object 使用 `[]` 存取不存在的 key 並不安全，應改用 `at()` 或先用 `contains()` 檢查。

本專案對 Client 必須提供的欄位，優先使用 `at()`，避免意外新增欄位。

## 7. `get<T>()` — 轉換成 C++ 型別

```cpp
std::string username = request.at("username").get<std::string>();
```

拆解成兩個步驟：

```cpp
json value = request.at("username");
std::string username = value.get<std::string>();
```

其他例子（假設欄位存在且型別相容）：

```cpp
int rating = response.at("rating").get<int>();
bool success = response.at("success").get<bool>();
std::uint64_t pid = response.at("pid").get<std::uint64_t>();
```

- `at()`：取得 JSON Value。
- `get<T>()`：將 JSON Value 轉成指定 C++ 型別。
- 不相容的型別可能拋出 `json::type_error`。
- 數字之間可能發生型別轉換、截斷或超出目標型別可表示範圍；若需要嚴格驗證，應先檢查型別與數值範圍。

## 8. `contains()` — 檢查欄位是否存在

```cpp
if (request.contains("username")) {
    // The field exists.
}
```

回傳 `bool`。欄位存在並不代表其型別或內容合法，例如 `{"username":null}` 仍然包含 `username`。

## 9. `value()` — 取得欄位或預設值

適合 Optional Fields。

```cpp
std::string username = request.value("username", std::string("Guest"));
bool rated = request.value("rated", false);
int time_limit = request.value("time_limit", 300);
```

若欄位不存在，使用預設值。若欄位存在但型別不相容，或 `request` 不是 Object，仍可能拋出例外。

注意：預設值的 C++ 型別會影響回傳型別，例如讀取 `uint64_t` 時可使用 `std::uint64_t{0}` 作為預設值。

## 10. Type Checking — 檢查型別

| API | 功能 |
|---|---|
| `is_object()` | 是否為 JSON Object |
| `is_array()` | 是否為 JSON Array |
| `is_string()` | 是否為字串 |
| `is_number()` | 是否為數字 |
| `is_number_integer()` | 是否為整數（含 unsigned） |
| `is_number_unsigned()` | 是否為 unsigned integer 類型 |
| `is_number_float()` | 是否為浮點數 |
| `is_boolean()` | 是否為布林值 |
| `is_null()` | 是否為 null |

例如：

```cpp
if (request.is_object() &&
    request.contains("username") &&
    request.at("username").is_string()) {
    std::string username = request.at("username").get<std::string>();
    // The field has a valid JSON type.
}
```

型別正確並不代表內容符合 Application Rules，例如空字串仍是合法的 JSON String，但 Session Manager 可以拒絕空白名稱（目前拒絕空字串）。

## 11. JSON Array 與 C++ Container

建立 Array：

```cpp
json moves = json::array();
moves.push_back("e2e4");
moves.push_back("e7e5");
moves.push_back("g1f3");
```

結果：

```json
["e2e4","e7e5","g1f3"]
```

C++ Container 與 JSON 互相轉換：

```cpp
#include <vector>
#include <string>

std::vector<std::string> moves = {"e2e4", "e7e5", "g1f3"};
json j = moves;
auto restored = j.get<std::vector<std::string>>();
```

走訪 Array：

```cpp
for (const auto &move : j) {
    std::string notation = move.get<std::string>();
}
```

可用於棋譜、房間列表、觀戰者列表等。

## 12. 其他常用操作

```cpp
j.size();            // 元素數量（Object 為欄位數，Array 為元素數）
j.empty();           // 是否為空
response.erase("pid"); // 刪除 Object 欄位
```

`size()` 與 `empty()` 對 JSON String 並不是在檢查字串長度；如需檢查字串內容，先用 `get<std::string>()` 轉換。

## 13. Exception Handling

```cpp
try {
    json request = json::parse(msg);
    std::string type = request.at("type").get<std::string>();
}
catch (const json::exception &e) {
    std::cerr << e.what() << '\n';
}
```

| Exception | 常見發生原因 |
|---|---|
| `json::parse_error` | JSON 格式不合法 |
| `json::type_error` | 操作或轉換與資料型別不相容 |
| `json::out_of_range` | 欄位不存在或索引超出範圍 |
| `json::exception` | JSON Library Exceptions 的共同 Base Class |

Server 必須處理 Client 傳送的無效資料，避免解析例外使整個 Event Loop 結束。這不代表 `json::exception` 能捕捉所有 C++ 或系統錯誤。

## 14. 在 NetChess Arena 中的應用

目前 Protocol Module 負責 JSON 解析與訊息格式化，Application 負責 Request Handling，TCP Layer 負責 Byte Stream 傳輸及換行切割。

### `protocol.hpp`

```cpp
#pragma once

#include <string>
#include <nlohmann/json.hpp>

namespace protocol {
    std::string format_msg(const nlohmann::json &msg);
    nlohmann::json parse_msg(const std::string &msg);
}
```

### `protocol.cpp`

```cpp
#include "protocol.hpp"

std::string protocol::format_msg(const nlohmann::json &msg) {
    return msg.dump() + "\n";
}

nlohmann::json protocol::parse_msg(const std::string &msg) {
    return nlohmann::json::parse(msg);
}
```

### Application 使用方式

```cpp
json request = protocol::parse_msg(msg);
std::string type = request.at("type").get<std::string>();

// Dispatch the request and construct a response.

prepare_msg(id, protocol::format_msg(response));
```

`format_msg()` 會加入 NDJSON delimiter；`parse_msg()` 的 JSON exception 由 Application 捕捉並決定如何回應。Request 欄位的具體規格仍會隨專案開發調整，本文件不是完整的通訊協定規格。

### 編譯範例

在 `server/` 目錄執行：

```bash
g++ -std=c++17 -Wall -Wextra -g \
    main.cpp application.cpp tcp_serv.cpp \
    session.cpp protocol.cpp -o server
```

## 15. API Cheat Sheet

| API | 功能 |
|---|---|
| `json::parse(msg)` | String → JSON |
| `j.dump()` | JSON → String |
| `j.dump(4)` | 格式化輸出（僅供閱讀） |
| `j["key"]` | 存取或新增欄位 |
| `j.at("key")` | 存取必要欄位 |
| `j.get<T>()` | 轉換成 C++ 型別 |
| `j.contains("key")` | 檢查欄位是否存在 |
| `j.value("key", default_value)` | 取得欄位或預設值 |
| `j.is_string()` 等 | 檢查 JSON 型別 |
| `json::object()` | 建立空 Object |
| `json::array()` | 建立空 Array |
| `j.push_back(value)` | 新增 Array Element |
| `j.size()` | 取得元素數量 |
| `j.empty()` | 檢查是否為空 |
| `j.erase("key")` | 刪除 Object 欄位 |
| `e.what()` | 取得 Exception 訊息 |

現階段優先掌握：建立 JSON、`parse()`、`dump()`、`at()`、`get<T>()`，以及基本 Exception Handling。

## 16. 官方參考文件

- [nlohmann/json 官方文件](https://json.nlohmann.me/)
- [API Reference](https://json.nlohmann.me/api/basic_json/)
- [GitHub Repository](https://github.com/nlohmann/json)
