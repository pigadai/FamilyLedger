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

struct Transaction {
    int id;
    int member_id;
    std::string member_name;
    int category_id;
    std::string category_name;
    std::string type; // "income" | "expense"
    double amount;
    std::string note;
    std::string date; // YYYY-MM-DD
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

    // Transactions
    std::vector<Transaction> getTransactions(const std::string& month = "");
    // Returns the YYYY-MM of a single transaction, or "" if not found.
    std::string getTransactionMonth(int id);
    int  addTransaction(int member_id, int category_id, const std::string& type,
                        double amount, const std::string& note, const std::string& date);
    bool deleteTransaction(int id);

    // Summary
    nlohmann::json getMonthlySummary(const std::string& month = "");

    // Config sync — adds names that are not already present (no deletes).
    void importMembers(const std::vector<std::string>& names);
    void importCategories(const std::vector<std::string>& names,
                          const std::string& type);

private:
    sqlite3* db_ = nullptr;
    bool execute(const std::string& sql);
    void initSchema();
    void seedData();
};
