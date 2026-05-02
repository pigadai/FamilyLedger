#include "database.h"
#include <stdexcept>

using json = nlohmann::json;

Database::Database(const std::string& path) {
    if (sqlite3_open(path.c_str(), &db_) != SQLITE_OK)
        throw std::runtime_error(std::string("Cannot open database: ") + sqlite3_errmsg(db_));
    execute("PRAGMA foreign_keys = ON");
    execute("PRAGMA journal_mode = WAL");
    initSchema();
    seedData();
}

Database::~Database() {
    if (db_) sqlite3_close(db_);
}

bool Database::execute(const std::string& sql) {
    char* errmsg = nullptr;
    int rc = sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &errmsg);
    if (errmsg) sqlite3_free(errmsg);
    return rc == SQLITE_OK;
}

static bool columnExists(sqlite3* db, const std::string& table,
                          const std::string& column) {
    sqlite3_stmt* stmt;
    std::string sql = "PRAGMA table_info(" + table + ")";
    bool found = false;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const char* n = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
            if (n && column == n) { found = true; break; }
        }
        sqlite3_finalize(stmt);
    }
    return found;
}

void Database::initSchema() {
    execute(R"(
        CREATE TABLE IF NOT EXISTS members (
            id   INTEGER PRIMARY KEY AUTOINCREMENT,
            name TEXT NOT NULL UNIQUE
        );
        CREATE TABLE IF NOT EXISTS categories (
            id   INTEGER PRIMARY KEY AUTOINCREMENT,
            name TEXT NOT NULL,
            type TEXT NOT NULL CHECK(type IN ('income','expense')),
            UNIQUE(name, type)
        );
        CREATE TABLE IF NOT EXISTS subcategories (
            id          INTEGER PRIMARY KEY AUTOINCREMENT,
            category_id INTEGER NOT NULL,
            name        TEXT    NOT NULL,
            UNIQUE(category_id, name),
            FOREIGN KEY (category_id) REFERENCES categories(id) ON DELETE RESTRICT
        );
        CREATE TABLE IF NOT EXISTS transactions (
            id             INTEGER PRIMARY KEY AUTOINCREMENT,
            member_id      INTEGER NOT NULL,
            category_id    INTEGER NOT NULL,
            subcategory_id INTEGER,
            type           TEXT    NOT NULL CHECK(type IN ('income','expense')),
            amount         REAL    NOT NULL CHECK(amount > 0),
            note           TEXT    DEFAULT '',
            date           TEXT    NOT NULL,
            is_recurring   INTEGER NOT NULL DEFAULT 0,
            FOREIGN KEY (member_id)      REFERENCES members(id)       ON DELETE RESTRICT,
            FOREIGN KEY (category_id)    REFERENCES categories(id)    ON DELETE RESTRICT,
            FOREIGN KEY (subcategory_id) REFERENCES subcategories(id) ON DELETE SET NULL
        );
    )");
    // Migrations for older databases.
    if (!columnExists(db_, "transactions", "is_recurring"))
        execute("ALTER TABLE transactions ADD COLUMN is_recurring "
                "INTEGER NOT NULL DEFAULT 0");
    if (!columnExists(db_, "transactions", "subcategory_id"))
        execute("ALTER TABLE transactions ADD COLUMN subcategory_id INTEGER");
}

void Database::seedData() {
    const char* expenseNames[] = {
        "飲食","交通","居家","醫療","娛樂","教育","購物","通訊","保險","其他"
    };
    for (auto& n : expenseNames) {
        std::string sql = "INSERT OR IGNORE INTO categories (name,type) VALUES ('" +
                          std::string(n) + "','expense')";
        execute(sql);
    }
    const char* incomeNames[] = {
        "薪資","獎金","投資","租金收入","副業","禮金","其他"
    };
    for (auto& n : incomeNames) {
        std::string sql = "INSERT OR IGNORE INTO categories (name,type) VALUES ('" +
                          std::string(n) + "','income')";
        execute(sql);
    }

    // Default subcategories under 飲食.
    sqlite3_stmt* stmt;
    int yinShiId = 0;
    if (sqlite3_prepare_v2(db_,
            "SELECT id FROM categories WHERE name='飲食' AND type='expense'",
            -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW)
            yinShiId = sqlite3_column_int(stmt, 0);
        sqlite3_finalize(stmt);
    }
    if (yinShiId > 0) {
        const char* foodSubs[] = {"早餐","午餐","晚餐","點心","飲料"};
        for (auto& s : foodSubs) {
            std::string sql = "INSERT OR IGNORE INTO subcategories (category_id,name)"
                              " VALUES (" + std::to_string(yinShiId) +
                              ", '" + std::string(s) + "')";
            execute(sql);
        }
    }
}

// ── Members ──────────────────────────────────────────────────────────────────

std::vector<Member> Database::getMembers() {
    std::vector<Member> result;
    sqlite3_stmt* stmt;
    const char* sql = "SELECT id, name FROM members ORDER BY id";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            Member m;
            m.id   = sqlite3_column_int(stmt, 0);
            m.name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
            result.push_back(m);
        }
        sqlite3_finalize(stmt);
    }
    return result;
}

int Database::addMember(const std::string& name) {
    sqlite3_stmt* stmt;
    const char* sql = "INSERT INTO members (name) VALUES (?)";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, name.c_str(), -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_DONE) {
            int id = (int)sqlite3_last_insert_rowid(db_);
            sqlite3_finalize(stmt);
            return id;
        }
        sqlite3_finalize(stmt);
    }
    return -1;
}

bool Database::deleteMember(int id) {
    sqlite3_stmt* stmt;
    const char* sql = "DELETE FROM members WHERE id = ?";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, id);
        bool ok = sqlite3_step(stmt) == SQLITE_DONE && sqlite3_changes(db_) > 0;
        sqlite3_finalize(stmt);
        return ok;
    }
    return false;
}

// ── Categories ───────────────────────────────────────────────────────────────

std::vector<Category> Database::getCategories(const std::string& type) {
    std::vector<Category> result;
    sqlite3_stmt* stmt;
    std::string sql = "SELECT id, name, type FROM categories";
    if (!type.empty()) sql += " WHERE type = '" + type + "'";
    sql += " ORDER BY type, id";
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            Category c;
            c.id   = sqlite3_column_int(stmt, 0);
            c.name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
            c.type = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
            result.push_back(c);
        }
        sqlite3_finalize(stmt);
    }
    return result;
}

int Database::addCategory(const std::string& name, const std::string& type) {
    sqlite3_stmt* stmt;
    const char* sql = "INSERT INTO categories (name, type) VALUES (?, ?)";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, name.c_str(), -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, type.c_str(), -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_DONE) {
            int id = (int)sqlite3_last_insert_rowid(db_);
            sqlite3_finalize(stmt);
            return id;
        }
        sqlite3_finalize(stmt);
    }
    return -1;
}

bool Database::deleteCategory(int id) {
    sqlite3_stmt* stmt;
    const char* sql = "DELETE FROM categories WHERE id = ?";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, id);
        bool ok = sqlite3_step(stmt) == SQLITE_DONE && sqlite3_changes(db_) > 0;
        sqlite3_finalize(stmt);
        return ok;
    }
    return false;
}

// ── Subcategories ────────────────────────────────────────────────────────────

std::vector<Subcategory> Database::getSubcategories(int category_id) {
    std::vector<Subcategory> result;
    sqlite3_stmt* stmt;
    std::string sql = "SELECT id, category_id, name FROM subcategories";
    if (category_id > 0) sql += " WHERE category_id = " + std::to_string(category_id);
    sql += " ORDER BY category_id, id";
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            Subcategory s;
            s.id          = sqlite3_column_int(stmt, 0);
            s.category_id = sqlite3_column_int(stmt, 1);
            s.name        = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
            result.push_back(std::move(s));
        }
        sqlite3_finalize(stmt);
    }
    return result;
}

int Database::addSubcategory(int category_id, const std::string& name) {
    sqlite3_stmt* stmt;
    const char* sql = "INSERT INTO subcategories (category_id, name) VALUES (?, ?)";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int (stmt, 1, category_id);
        sqlite3_bind_text(stmt, 2, name.c_str(), -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_DONE) {
            int id = (int)sqlite3_last_insert_rowid(db_);
            sqlite3_finalize(stmt);
            return id;
        }
        sqlite3_finalize(stmt);
    }
    return -1;
}

bool Database::deleteSubcategory(int id) {
    sqlite3_stmt* stmt;
    const char* sql = "DELETE FROM subcategories WHERE id = ?";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, id);
        bool ok = sqlite3_step(stmt) == SQLITE_DONE && sqlite3_changes(db_) > 0;
        sqlite3_finalize(stmt);
        return ok;
    }
    return false;
}

int Database::findSubcategoryId(int category_id, const std::string& name) {
    if (name.empty()) return 0;
    sqlite3_stmt* stmt;
    const char* sql = "SELECT id FROM subcategories WHERE category_id = ? AND name = ?";
    int id = 0;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int (stmt, 1, category_id);
        sqlite3_bind_text(stmt, 2, name.c_str(), -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) id = sqlite3_column_int(stmt, 0);
        sqlite3_finalize(stmt);
    }
    return id;
}

int Database::ensureSubcategory(int category_id, const std::string& name) {
    if (name.empty() || category_id <= 0) return 0;
    int id = findSubcategoryId(category_id, name);
    if (id > 0) return id;
    id = addSubcategory(category_id, name);
    return id > 0 ? id : 0;
}

// ── Transactions ─────────────────────────────────────────────────────────────

// Helper to read a Transaction row from a prepared statement that selected the
// columns in the canonical order used by the queries below. Keeping it here
// dedupes getTransactions / getTransactionsRange.
static void readTxnRow(sqlite3_stmt* stmt, Transaction& t) {
    t.id            = sqlite3_column_int(stmt, 0);
    t.member_id     = sqlite3_column_int(stmt, 1);
    t.member_name   = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    t.category_id   = sqlite3_column_int(stmt, 3);
    t.category_name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
    t.subcategory_id = sqlite3_column_type(stmt, 5) == SQLITE_NULL
                         ? 0 : sqlite3_column_int(stmt, 5);
    if (sqlite3_column_type(stmt, 6) != SQLITE_NULL)
        t.subcategory_name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
    else t.subcategory_name.clear();
    t.type          = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
    t.amount        = sqlite3_column_double(stmt, 8);
    t.note          = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
    t.date          = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
    t.is_recurring  = sqlite3_column_int(stmt, 11) != 0;
}

static const char* TXN_SELECT_COLS = R"(
    t.id, t.member_id, m.name, t.category_id, c.name,
    t.subcategory_id, sc.name,
    t.type, t.amount, COALESCE(t.note,''), t.date, t.is_recurring
)";

static const char* TXN_FROM_JOINS = R"(
    FROM transactions t
    JOIN members    m  ON t.member_id      = m.id
    JOIN categories c  ON t.category_id    = c.id
    LEFT JOIN subcategories sc ON t.subcategory_id = sc.id
)";

std::vector<Transaction> Database::getTransactions(const std::string& month) {
    std::vector<Transaction> result;
    sqlite3_stmt* stmt;
    std::string sql = std::string("SELECT ") + TXN_SELECT_COLS + TXN_FROM_JOINS;
    if (!month.empty())
        sql += " WHERE strftime('%Y-%m', t.date) = '" + month + "'";
    sql += " ORDER BY t.date DESC, t.id DESC";

    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            Transaction t;
            readTxnRow(stmt, t);
            result.push_back(std::move(t));
        }
        sqlite3_finalize(stmt);
    }
    return result;
}

std::vector<Transaction> Database::getTransactionsRange(const std::string& from,
                                                         const std::string& to) {
    std::vector<Transaction> result;
    std::string sql = std::string("SELECT ") + TXN_SELECT_COLS + TXN_FROM_JOINS;
    bool hasFrom = !from.empty(), hasTo = !to.empty();
    if (hasFrom || hasTo) {
        sql += " WHERE 1=1";
        if (hasFrom) sql += " AND t.date >= ?";
        if (hasTo)   sql += " AND t.date <= ?";
    }
    sql += " ORDER BY t.date DESC, t.id DESC";

    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
        return result;
    int idx = 1;
    if (hasFrom) sqlite3_bind_text(stmt, idx++, from.c_str(), -1, SQLITE_STATIC);
    if (hasTo)   sqlite3_bind_text(stmt, idx++, to.c_str(),   -1, SQLITE_STATIC);

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        Transaction t;
        readTxnRow(stmt, t);
        result.push_back(std::move(t));
    }
    sqlite3_finalize(stmt);
    return result;
}

std::string Database::getTransactionMonth(int id) {
    sqlite3_stmt* stmt;
    std::string month;
    const char* sql = "SELECT strftime('%Y-%m', date) FROM transactions WHERE id = ?";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, id);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            auto txt = sqlite3_column_text(stmt, 0);
            if (txt) month = reinterpret_cast<const char*>(txt);
        }
        sqlite3_finalize(stmt);
    }
    return month;
}

int Database::addTransaction(int member_id, int category_id, const std::string& type,
                              double amount, const std::string& note, const std::string& date,
                              bool is_recurring, int subcategory_id) {
    sqlite3_stmt* stmt;
    const char* sql =
        "INSERT INTO transactions"
        " (member_id,category_id,subcategory_id,type,amount,note,date,is_recurring)"
        " VALUES (?,?,?,?,?,?,?,?)";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt,    1, member_id);
        sqlite3_bind_int(stmt,    2, category_id);
        if (subcategory_id > 0) sqlite3_bind_int(stmt, 3, subcategory_id);
        else                    sqlite3_bind_null(stmt, 3);
        sqlite3_bind_text(stmt,   4, type.c_str(),   -1, SQLITE_STATIC);
        sqlite3_bind_double(stmt, 5, amount);
        sqlite3_bind_text(stmt,   6, note.c_str(),   -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt,   7, date.c_str(),   -1, SQLITE_STATIC);
        sqlite3_bind_int(stmt,    8, is_recurring ? 1 : 0);
        if (sqlite3_step(stmt) == SQLITE_DONE) {
            int id = (int)sqlite3_last_insert_rowid(db_);
            sqlite3_finalize(stmt);
            return id;
        }
        sqlite3_finalize(stmt);
    }
    return -1;
}

bool Database::updateTransaction(int id, const nlohmann::json& patch) {
    enum Kind { K_INT, K_REAL, K_TEXT, K_NULL };
    struct Field { std::string col; Kind kind; int    iv; double dv; std::string sv; };
    std::vector<Field> fields;

    auto pickInt  = [&](const char* k, const char* col) {
        if (patch.contains(k) && patch[k].is_number_integer())
            fields.push_back({col, K_INT, patch[k].get<int>(), 0, ""});
    };
    auto pickReal = [&](const char* k, const char* col) {
        if (patch.contains(k) && patch[k].is_number())
            fields.push_back({col, K_REAL, 0, patch[k].get<double>(), ""});
    };
    auto pickText = [&](const char* k, const char* col) {
        if (patch.contains(k) && patch[k].is_string())
            fields.push_back({col, K_TEXT, 0, 0, patch[k].get<std::string>()});
    };

    pickInt ("member_id",   "member_id");
    pickInt ("category_id", "category_id");
    pickText("type",        "type");
    pickReal("amount",      "amount");
    pickText("note",        "note");
    pickText("date",        "date");

    // subcategory_id: integer or null (0 / null clears the link).
    if (patch.contains("subcategory_id")) {
        if (patch["subcategory_id"].is_null()) {
            fields.push_back({"subcategory_id", K_NULL, 0, 0, ""});
        } else if (patch["subcategory_id"].is_number_integer()) {
            int v = patch["subcategory_id"].get<int>();
            if (v <= 0) fields.push_back({"subcategory_id", K_NULL, 0, 0, ""});
            else        fields.push_back({"subcategory_id", K_INT,  v, 0, ""});
        }
    }

    if (fields.empty()) return false;

    std::string sql = "UPDATE transactions SET ";
    for (size_t i = 0; i < fields.size(); ++i) {
        if (i) sql += ", ";
        sql += fields[i].col + " = ?";
    }
    sql += " WHERE id = ?";

    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
        return false;

    int idx = 1;
    for (auto& f : fields) {
        if      (f.kind == K_INT)  sqlite3_bind_int   (stmt, idx, f.iv);
        else if (f.kind == K_REAL) sqlite3_bind_double(stmt, idx, f.dv);
        else if (f.kind == K_NULL) sqlite3_bind_null  (stmt, idx);
        else                       sqlite3_bind_text  (stmt, idx, f.sv.c_str(), -1, SQLITE_TRANSIENT);
        idx++;
    }
    sqlite3_bind_int(stmt, idx, id);

    bool ok = sqlite3_step(stmt) == SQLITE_DONE && sqlite3_changes(db_) > 0;
    sqlite3_finalize(stmt);
    return ok;
}

bool Database::deleteTransaction(int id) {
    sqlite3_stmt* stmt;
    const char* sql = "DELETE FROM transactions WHERE id = ?";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, id);
        bool ok = sqlite3_step(stmt) == SQLITE_DONE && sqlite3_changes(db_) > 0;
        sqlite3_finalize(stmt);
        return ok;
    }
    return false;
}

// ── Config sync ───────────────────────────────────────────────────────────────

void Database::importMembers(const std::vector<std::string>& names) {
    sqlite3_stmt* stmt;
    const char* sql = "INSERT OR IGNORE INTO members (name) VALUES (?)";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return;
    for (auto& n : names) {
        sqlite3_bind_text(stmt, 1, n.c_str(), -1, SQLITE_STATIC);
        sqlite3_step(stmt);
        sqlite3_reset(stmt);
        sqlite3_clear_bindings(stmt);
    }
    sqlite3_finalize(stmt);
}

void Database::importCategories(const std::vector<std::string>& names,
                                 const std::string& type) {
    sqlite3_stmt* stmt;
    const char* sql = "INSERT OR IGNORE INTO categories (name, type) VALUES (?, ?)";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return;
    for (auto& n : names) {
        sqlite3_bind_text(stmt, 1, n.c_str(),    -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, type.c_str(), -1, SQLITE_STATIC);
        sqlite3_step(stmt);
        sqlite3_reset(stmt);
        sqlite3_clear_bindings(stmt);
    }
    sqlite3_finalize(stmt);
}

// ── Summary ───────────────────────────────────────────────────────────────────

json Database::getRangeSummary(const std::string& from, const std::string& to) {
    auto where = [&]() -> std::string {
        std::string w;
        if (!from.empty()) w += " AND date >= '"  + from + "'";
        if (!to.empty())   w += " AND date <= '"  + to   + "'";
        return w;
    };
    auto whereJoin = [&]() -> std::string {
        std::string w;
        if (!from.empty()) w += " AND t.date >= '" + from + "'";
        if (!to.empty())   w += " AND t.date <= '" + to   + "'";
        return w;
    };

    auto queryDouble = [&](const std::string& sql) -> double {
        sqlite3_stmt* stmt; double v = 0;
        if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
            if (sqlite3_step(stmt) == SQLITE_ROW) v = sqlite3_column_double(stmt, 0);
            sqlite3_finalize(stmt);
        }
        return v;
    };

    double income  = queryDouble("SELECT COALESCE(SUM(amount),0) FROM transactions"
                                 " WHERE type='income'" + where());
    double expense = queryDouble("SELECT COALESCE(SUM(amount),0) FROM transactions"
                                 " WHERE type='expense'" + where());

    json result = {
        {"from",          from},
        {"to",            to},
        {"total_income",  income},
        {"total_expense", expense},
        {"surplus",       income - expense}
    };

    // By category — bucket parent totals first.
    struct CatRow {
        int    id;
        std::string name;
        std::string type;
        double amount = 0;
        json subcategories = json::array();
    };
    std::vector<CatRow> cats;
    {
        std::string sql = R"(
            SELECT c.id, c.name, t.type, SUM(t.amount)
            FROM transactions t JOIN categories c ON t.category_id = c.id
            WHERE 1=1)" + whereJoin() +
            " GROUP BY c.id, t.type ORDER BY SUM(t.amount) DESC";
        sqlite3_stmt* stmt;
        if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                CatRow r;
                r.id     = sqlite3_column_int(stmt, 0);
                r.name   = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
                r.type   = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
                r.amount = sqlite3_column_double(stmt, 3);
                cats.push_back(std::move(r));
            }
            sqlite3_finalize(stmt);
        }
    }
    // Subcategory totals attached to each parent.
    {
        std::string sql = R"(
            SELECT t.category_id, t.type,
                   COALESCE(sc.id, 0),
                   COALESCE(sc.name, ''),
                   SUM(t.amount)
            FROM transactions t
            LEFT JOIN subcategories sc ON t.subcategory_id = sc.id
            WHERE 1=1)" + whereJoin() +
            " GROUP BY t.category_id, t.type, sc.id"
            " ORDER BY SUM(t.amount) DESC";
        sqlite3_stmt* stmt;
        if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                int catId   = sqlite3_column_int(stmt, 0);
                std::string ty = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
                int subId   = sqlite3_column_int(stmt, 2);
                std::string subName = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
                double amt  = sqlite3_column_double(stmt, 4);
                for (auto& c : cats) {
                    if (c.id == catId && c.type == ty) {
                        c.subcategories.push_back({
                            {"id",     subId},
                            {"name",   subName},          // "" means "未指定"
                            {"amount", amt}
                        });
                        break;
                    }
                }
            }
            sqlite3_finalize(stmt);
        }
    }

    json byCat = json::array();
    for (auto& c : cats) {
        byCat.push_back({
            {"category",     c.name},
            {"type",         c.type},
            {"amount",       c.amount},
            {"subcategories", c.subcategories}
        });
    }
    result["by_category"] = byCat;

    // By member
    {
        std::string sql = R"(
            SELECT m.name, t.type, SUM(t.amount)
            FROM transactions t JOIN members m ON t.member_id = m.id
            WHERE 1=1)" + whereJoin() +
            " GROUP BY m.id, t.type ORDER BY m.name";
        sqlite3_stmt* stmt; json arr = json::array();
        if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(stmt) == SQLITE_ROW)
                arr.push_back({
                    {"member", reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0))},
                    {"type",   reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1))},
                    {"amount", sqlite3_column_double(stmt, 2)}
                });
            sqlite3_finalize(stmt);
        }
        result["by_member"] = arr;
    }
    return result;
}

json Database::getMonthlySummary(const std::string& month) {
    auto where = [&](bool first) -> std::string {
        if (month.empty()) return first ? "" : "";
        return (first ? " WHERE " : " AND ") +
               std::string("strftime('%Y-%m', date) = '") + month + "'";
    };

    auto queryDouble = [&](const std::string& sql) -> double {
        sqlite3_stmt* stmt;
        double val = 0;
        if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
            if (sqlite3_step(stmt) == SQLITE_ROW) val = sqlite3_column_double(stmt, 0);
            sqlite3_finalize(stmt);
        }
        return val;
    };

    double income  = queryDouble("SELECT COALESCE(SUM(amount),0) FROM transactions"
                                 " WHERE type='income'" + where(false));
    double expense = queryDouble("SELECT COALESCE(SUM(amount),0) FROM transactions"
                                 " WHERE type='expense'" + where(false));

    json result = {
        {"month",         month},
        {"total_income",  income},
        {"total_expense", expense},
        {"surplus",       income - expense}
    };

    // By category
    {
        sqlite3_stmt* stmt;
        std::string sql = R"(
            SELECT c.name, t.type, SUM(t.amount)
            FROM transactions t JOIN categories c ON t.category_id = c.id
        )";
        if (!month.empty())
            sql += " WHERE strftime('%Y-%m', t.date) = '" + month + "'";
        sql += " GROUP BY c.id, t.type ORDER BY SUM(t.amount) DESC";

        json byCat = json::array();
        if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(stmt) == SQLITE_ROW)
                byCat.push_back({
                    {"category", reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0))},
                    {"type",     reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1))},
                    {"amount",   sqlite3_column_double(stmt, 2)}
                });
            sqlite3_finalize(stmt);
        }
        result["by_category"] = byCat;
    }

    // By member
    {
        sqlite3_stmt* stmt;
        std::string sql = R"(
            SELECT m.name, t.type, SUM(t.amount)
            FROM transactions t JOIN members m ON t.member_id = m.id
        )";
        if (!month.empty())
            sql += " WHERE strftime('%Y-%m', t.date) = '" + month + "'";
        sql += " GROUP BY m.id, t.type ORDER BY m.name";

        json byMember = json::array();
        if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(stmt) == SQLITE_ROW)
                byMember.push_back({
                    {"member", reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0))},
                    {"type",   reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1))},
                    {"amount", sqlite3_column_double(stmt, 2)}
                });
            sqlite3_finalize(stmt);
        }
        result["by_member"] = byMember;
    }

    return result;
}
