#pragma once
#include <string>
#include <vector>
#include <nlohmann/json.hpp>
#include <sqlite3.h>

struct Member {
    int id;
    std::string name;
};

struct Category {
    int id;
    std::string name;
    std::string type; // "income" | "expense"
};

struct Subcategory {
    int id;
    int category_id;
    std::string name;
};

struct Transaction {
    int id;
    int member_id;
    std::string member_name;
    int category_id;
    std::string category_name;
    int subcategory_id = 0;            // 0 means "(none)"
    std::string subcategory_name;      // empty when none
    std::string type; // "income" | "expense"
    double amount;
    std::string note;
    std::string date; // YYYY-MM-DD
    bool is_recurring = false;
};

class Database {
public:
    explicit Database(const std::string& path);
    ~Database();

    // Members
    std::vector<Member> getMembers();
    int  addMember(const std::string& name);
    bool deleteMember(int id);

    // Categories
    std::vector<Category> getCategories(const std::string& type = "");
    int  addCategory(const std::string& name, const std::string& type);
    bool deleteCategory(int id);

    // Subcategories — `category_id == 0` means all.
    std::vector<Subcategory> getSubcategories(int category_id = 0);
    int  addSubcategory(int category_id, const std::string& name);
    bool deleteSubcategory(int id);
    // Resolves (category name, subcategory name) → subcategory id, 0 if missing.
    int findSubcategoryId(int category_id, const std::string& name);

    // Transactions
    std::vector<Transaction> getTransactions(const std::string& month = "");
    // Inclusive YYYY-MM-DD range. Empty strings disable the corresponding bound.
    std::vector<Transaction> getTransactionsRange(const std::string& from,
                                                  const std::string& to);
    // Returns the YYYY-MM of a single transaction, or "" if not found.
    std::string getTransactionMonth(int id);
    int  addTransaction(int member_id, int category_id, const std::string& type,
                        double amount, const std::string& note, const std::string& date,
                        bool is_recurring = false, int subcategory_id = 0);
    // Partial update. Recognised keys: member_id, category_id, type, amount,
    // note, date. Unknown keys are ignored. Returns true when a row was changed.
    bool updateTransaction(int id, const nlohmann::json& patch);
    bool deleteTransaction(int id);

    // Summary
    nlohmann::json getMonthlySummary(const std::string& month = "");
    nlohmann::json getRangeSummary(const std::string& from,
                                   const std::string& to);

    // Config sync — adds names that are not already present (no deletes).
    void importMembers(const std::vector<std::string>& names);
    void importCategories(const std::vector<std::string>& names,
                          const std::string& type);
    // Inserts subcategory if not already there. Returns its id (existing or new).
    int  ensureSubcategory(int category_id, const std::string& name);

private:
    sqlite3* db_ = nullptr;
    bool execute(const std::string& sql);
    void initSchema();
    void seedData();
};
