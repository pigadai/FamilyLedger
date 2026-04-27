# 家庭記帳系統

## 專案架構

```
FamilyLedger/
├── backend/
│   ├── CMakeLists.txt       # CMake 設定（自動下載相依套件）
│   ├── build.bat            # Windows 快速建置腳本
│   └── src/
│       ├── main.cpp         # HTTP 伺服器 + 所有 API 路由
│       ├── database.h/.cpp  # SQLite 資料庫操作
│       └── excel_writer.h/.cpp  # xlsx 匯出
└── frontend/
    ├── index.html
    ├── css/style.css
    └── js/app.js
```

## 環境需求

- CMake 3.16+
- C++17 編譯器（MSVC 2019+、GCC 10+、Clang 11+）
- Git（CMake FetchContent 需要）
- 網路連線（首次建置時自動下載相依套件）

## 建置與執行

### Windows (MSVC)
```bat
cd backend
build.bat
cd build\Release
family_ledger.exe
```

### Windows (MinGW) / Linux / macOS
```bash
cd backend
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build .
./family_ledger         # Linux/macOS
family_ledger.exe       # Windows MinGW
```

開啟瀏覽器：http://localhost:8080

資料庫存放位置：`build/Release/data/family_ledger.db`（自動建立）

## API 文件

所有資料均可透過 API 取得（供未來 MCP Server 使用）。

### 成員
| 方法 | 路徑 | 說明 |
|------|------|------|
| GET | `/api/members` | 取得所有成員 |
| POST | `/api/members` | 新增成員 `{"name":"張三"}` |
| DELETE | `/api/members/:id` | 刪除成員 |

### 分類
| 方法 | 路徑 | 說明 |
|------|------|------|
| GET | `/api/categories?type=expense\|income` | 取得分類 |
| POST | `/api/categories` | 新增分類 `{"name":"飲食","type":"expense"}` |
| DELETE | `/api/categories/:id` | 刪除分類 |

### 交易
| 方法 | 路徑 | 說明 |
|------|------|------|
| GET | `/api/transactions?month=YYYY-MM` | 取得交易記錄 |
| POST | `/api/transactions` | 新增交易 |
| DELETE | `/api/transactions/:id` | 刪除交易 |

新增交易 Request Body：
```json
{
  "member_id": 1,
  "category_id": 2,
  "type": "expense",
  "amount": 150,
  "note": "午餐",
  "date": "2026-04-25"
}
```

### 摘要與匯出
| 方法 | 路徑 | 說明 |
|------|------|------|
| GET | `/api/summary?month=YYYY-MM` | 取得月份摘要（收支、分類、成員統計） |
| GET | `/api/export?month=YYYY-MM` | 下載月份 Excel 報表（.xlsx） |

## 預設分類

**支出**：飲食、交通、居家、醫療、娛樂、教育、購物、通訊、保險、其他

**收入**：薪資、獎金、投資、租金收入、副業、禮金、其他

## 相依套件（自動下載）

- [cpp-httplib](https://github.com/yhirose/cpp-httplib) — HTTP 伺服器
- [nlohmann/json](https://github.com/nlohmann/json) — JSON 處理
- [SQLite3](https://www.sqlite.org/) — 資料庫
- [miniz](https://github.com/richgel999/miniz) — xlsx ZIP 封裝
