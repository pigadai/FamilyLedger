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
        CREATE TABLE IF NOT EXISTS transactions (
            id          INTEGER PRIMARY KEY AUTOINCREMENT,
            member_id   INTEGER NOT NULL,
            category_id INTEGER NOT NULL,
            type        TEXT    NOT NULL CHECK(type IN ('income','expense')),
            amount      REAL    NOT NULL CHECK(amount > 0),
            note        TEXT    DEFAULT '',
            date        TEXT    NOT NULL,
            FOREIGN KEY (member_id)   REFERENCES members(id)    ON DELETE RESTRICT,
            FOREIGN KEY (category_id) REFERENCES categories(id) ON DELETE RESTRICT
        );
    )");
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

// ── Transactions ─────────────────────────────────────────────────────────────

std::vector<Transaction> Database::getTransactions(const std::string& month) {
    std::vector<Transaction> result;
    sqlite3_stmt* stmt;
    std::string sql = R"(
        SELECT t.id, t.member_id, m.name, t.category_id, c.name,
               t.type, t.amount, COALESCE(t.note,''), t.date
        FROM transactions t
        JOIN members    m ON t.member_id   = m.id
        JOIN categories c ON t.category_id = c.id
    )";
    if (!month.empty())
        sql += " WHERE strftime('%Y-%m', t.date) = '" + month + "'";
    sql += " ORDER BY t.date DESC, t.id DESC";

    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            Transaction t;
            t.id            = sqlite3_column_int(stmt, 0);
            t.member_id     = sqlite3_column_int(stmt, 1);
            t.member_name   = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
            t.category_id   = sqlite3_column_int(stmt, 3);
            t.category_name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
            t.type          = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
            t.amount        = sqlite3_column_double(stmt, 6);
            t.note          = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
            t.date          = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
            result.push_back(t);
        }
        sqlite3_finalize(stmt);
    }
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
                              double amount, const std::string& note, const std::string& date) {
    sqlite3_stmt* stmt;
    const char* sql =
        "INSERT INTO transactions (member_id,category_id,type,amount,note,date)"
        " VALUES (?,?,?,?,?,?)";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt,    1, member_id);
        sqlite3_bind_int(stmt,    2, category_id);
        sqlite3_bind_text(stmt,   3, type.c_str(),   -1, SQLITE_STATIC);
        sqlite3_bind_double(stmt, 4, amount);
        sqlite3_bind_text(stmt,   5, note.c_str(),   -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt,   6, date.c_str(),   -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_DONE) {
            int id = (int)sqlite3_last_insert_rowid(db_);
            sqlite3_finalize(stmt);
            return id;
        }
        sqlite3_finalize(stmt);
    }
    return -1;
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
