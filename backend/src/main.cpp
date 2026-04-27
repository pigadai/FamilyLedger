#include <httplib.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <regex>
#include "config_manager.h"
#include "database.h"
#include "excel_writer.h"

using json = nlohmann::json;
namespace fs = std::filesystem;

static std::string readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)),
                        std::istreambuf_iterator<char>());
}

static void sendJson(httplib::Response& res, const json& data, int status = 200) {
    res.status = status;
    res.set_content(data.dump(), "application/json; charset=utf-8");
}

static void sendError(httplib::Response& res, const std::string& msg, int status = 400) {
    sendJson(res, {{"error", msg}}, status);
}

static std::string currentMonth() {
    time_t now = time(nullptr);
    tm* t = localtime(&now);
    char buf[8];
    snprintf(buf, sizeof(buf), "%04d-%02d", t->tm_year + 1900, t->tm_mon + 1);
    return buf;
}

int main(int argc, char* argv[]) {
    int port = 8080;
    if (argc > 1) {
        try { port = std::stoi(argv[1]); } catch (...) {}
    }

    fs::path exeDir          = fs::path(argv[0]).parent_path();
    fs::path frontendDir     = exeDir / "frontend";
    fs::path dataDir         = exeDir / "data";
    fs::path configsDir      = dataDir / "configs";
    fs::path lastConfigFile  = dataDir / "last_config.txt";
    fs::create_directories(configsDir);

    ConfigManager config(configsDir, lastConfigFile);
    std::unique_ptr<Database> db;

    // Path of the on-disk monthly Excel file: {excel_path}/{YYYY}/{family}_{YYYY-MM}.xlsx
    auto monthlyExcelPath = [&](const std::string& month) -> fs::path {
        const auto& c = config.current();
        if (c.excel_path.empty() || month.size() < 7) return {};
        std::string year = month.substr(0, 4);
        std::string family = c.family_name.empty() ? "FamilyLedger" : c.family_name;
        return fs::u8path(c.excel_path) / fs::u8path(year)
             / fs::u8path(family + "_" + month + ".xlsx");
    };

    // Re-generate the monthly Excel from current DB state. No-op when no
    // excel_path is configured.
    auto updateMonthlyExcel = [&](const std::string& month) {
        if (!config.isLoaded() || !db) return;
        if (config.current().excel_path.empty() || month.size() < 7) return;
        try {
            fs::path filePath = monthlyExcelPath(month);
            fs::create_directories(filePath.parent_path());

            auto txns    = db->getTransactions(month);
            auto summary = db->getMonthlySummary(month);

            ExcelWriter writer;
            writer.exportToFile(txns, summary, month, filePath.string());
        } catch (const std::exception& e) {
            std::cerr << "updateMonthlyExcel(" << month << ") failed: "
                      << e.what() << "\n";
        }
    };

    // Snapshot DB state (members + categories) into the in-memory config and
    // persist to JSON. Called whenever members/categories change.
    auto snapshotToConfig = [&]() {
        if (!config.isLoaded() || !db) return;
        auto& c = config.current();
        c.members.clear();
        for (auto& m : db->getMembers()) c.members.push_back(m.name);
        c.expense_categories.clear();
        c.income_categories.clear();
        for (auto& cat : db->getCategories()) {
            if      (cat.type == "expense") c.expense_categories.push_back(cat.name);
            else if (cat.type == "income")  c.income_categories.push_back(cat.name);
        }
        config.save();
    };

    // After loading or creating a config, open its DB and merge JSON members /
    // categories into the DB (no-op if DB already has them). Then snapshot back
    // so JSON reflects whatever the DB seeded by default.
    auto applyConfig = [&]() {
        if (!config.isLoaded()) { db.reset(); return; }
        db = std::make_unique<Database>(config.dbPath().string());
        db->importMembers   (config.current().members);
        db->importCategories(config.current().expense_categories, "expense");
        db->importCategories(config.current().income_categories,  "income");
        snapshotToConfig();
    };

    // Initial load.
    if (config.loadLast()) applyConfig();

    httplib::Server svr;

    // ── CORS ──────────────────────────────────────────────────────────────────
    svr.set_post_routing_handler([](const httplib::Request&, httplib::Response& res) {
        res.set_header("Access-Control-Allow-Origin",  "*");
        res.set_header("Access-Control-Allow-Methods", "GET, POST, PATCH, DELETE, OPTIONS");
        res.set_header("Access-Control-Allow-Headers", "Content-Type");
    });
    svr.Options(".*", [](const httplib::Request&, httplib::Response& res) {
        res.status = 204;
    });

    // Guard helper: returns false (and writes 409) when no config is loaded.
    auto requireConfig = [&](httplib::Response& res) -> bool {
        if (!config.isLoaded() || !db) {
            sendError(res, "尚未載入設定檔，請先到設定頁面建立或開啟設定檔", 409);
            return false;
        }
        return true;
    };

    // ── Static frontend ───────────────────────────────────────────────────────
    svr.Get("/", [&](const httplib::Request&, httplib::Response& res) {
        res.set_content(readFile((frontendDir / "index.html").string()),
                        "text/html; charset=utf-8");
    });
    svr.Get("/css/style.css", [&](const httplib::Request&, httplib::Response& res) {
        res.set_content(readFile((frontendDir / "css" / "style.css").string()),
                        "text/css; charset=utf-8");
    });
    svr.Get("/js/app.js", [&](const httplib::Request&, httplib::Response& res) {
        res.set_content(readFile((frontendDir / "js" / "app.js").string()),
                        "application/javascript; charset=utf-8");
    });

    // ── Config ────────────────────────────────────────────────────────────────
    svr.Get("/api/config", [&](const httplib::Request&, httplib::Response& res) {
        if (!config.isLoaded()) { sendJson(res, {{"loaded", false}}); return; }
        const auto& c = config.current();
        sendJson(res, {
            {"loaded",       true},
            {"name",         config.currentName()},
            {"family_name",  c.family_name},
            {"excel_path",   c.excel_path}
        });
    });

    svr.Get("/api/config/list", [&](const httplib::Request&, httplib::Response& res) {
        sendJson(res, config.listConfigs());
    });

    svr.Post("/api/config/new", [&](const httplib::Request& req, httplib::Response& res) {
        try {
            auto body = json::parse(req.body);
            std::string name = body.at("name");
            std::string familyName = body.value("family_name", "家庭記帳");
            if (!ConfigManager::isValidName(name)) {
                sendError(res, "設定檔名稱包含不合法字元"); return;
            }
            if (!config.createNew(name, familyName)) {
                sendError(res, "設定檔已存在或無法建立"); return;
            }
            applyConfig();
            sendJson(res, {{"success", true}, {"name", name}}, 201);
        } catch (const std::exception& e) { sendError(res, e.what()); }
    });

    svr.Post("/api/config/load", [&](const httplib::Request& req, httplib::Response& res) {
        try {
            auto body = json::parse(req.body);
            std::string name = body.at("name");
            if (!config.loadByName(name)) {
                sendError(res, "找不到指定的設定檔", 404); return;
            }
            applyConfig();
            sendJson(res, {{"success", true}, {"name", name}});
        } catch (const std::exception& e) { sendError(res, e.what()); }
    });

    svr.Patch("/api/config", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        try {
            auto body = json::parse(req.body);
            auto& c = config.current();
            if (body.contains("family_name")) c.family_name = body["family_name"];
            if (body.contains("excel_path"))  c.excel_path  = body["excel_path"];
            if (!config.save()) { sendError(res, "儲存失敗"); return; }
            sendJson(res, {{"success", true}});
        } catch (const std::exception& e) { sendError(res, e.what()); }
    });

    // ── Members ───────────────────────────────────────────────────────────────
    svr.Get("/api/members", [&](const httplib::Request&, httplib::Response& res) {
        if (!requireConfig(res)) return;
        json arr = json::array();
        for (auto& m : db->getMembers())
            arr.push_back({{"id", m.id}, {"name", m.name}});
        sendJson(res, arr);
    });

    svr.Post("/api/members", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        try {
            auto body = json::parse(req.body);
            std::string name = body.at("name");
            int id = db->addMember(name);
            if (id <= 0) { sendError(res, "名稱已存在"); return; }
            snapshotToConfig();
            sendJson(res, {{"id", id}, {"name", name}}, 201);
        } catch (const std::exception& e) { sendError(res, e.what()); }
    });

    svr.Delete(R"(/api/members/(\d+))", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        int id = std::stoi(req.matches[1]);
        if (!db->deleteMember(id)) {
            sendError(res, "找不到成員或有關聯交易", 404); return;
        }
        snapshotToConfig();
        sendJson(res, {{"success", true}});
    });

    // ── Categories ────────────────────────────────────────────────────────────
    svr.Get("/api/categories", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        std::string type = req.has_param("type") ? req.get_param_value("type") : "";
        json arr = json::array();
        for (auto& c : db->getCategories(type))
            arr.push_back({{"id", c.id}, {"name", c.name}, {"type", c.type}});
        sendJson(res, arr);
    });

    svr.Post("/api/categories", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        try {
            auto body = json::parse(req.body);
            std::string name = body.at("name");
            std::string type = body.at("type");
            if (type != "income" && type != "expense") {
                sendError(res, "type 必須是 income 或 expense"); return;
            }
            int id = db->addCategory(name, type);
            if (id <= 0) { sendError(res, "分類已存在"); return; }
            snapshotToConfig();
            sendJson(res, {{"id", id}, {"name", name}, {"type", type}}, 201);
        } catch (const std::exception& e) { sendError(res, e.what()); }
    });

    svr.Delete(R"(/api/categories/(\d+))", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        int id = std::stoi(req.matches[1]);
        if (!db->deleteCategory(id)) {
            sendError(res, "找不到分類或有關聯交易", 404); return;
        }
        snapshotToConfig();
        sendJson(res, {{"success", true}});
    });

    // ── Transactions ──────────────────────────────────────────────────────────
    svr.Get("/api/transactions", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        std::string month = req.has_param("month") ? req.get_param_value("month") : "";
        json arr = json::array();
        for (auto& t : db->getTransactions(month))
            arr.push_back({
                {"id",            t.id},
                {"member_id",     t.member_id},
                {"member_name",   t.member_name},
                {"category_id",   t.category_id},
                {"category_name", t.category_name},
                {"type",          t.type},
                {"amount",        t.amount},
                {"note",          t.note},
                {"date",          t.date}
            });
        sendJson(res, arr);
    });

    svr.Post("/api/transactions", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        try {
            auto body         = json::parse(req.body);
            int member_id     = body.at("member_id");
            int category_id   = body.at("category_id");
            std::string type  = body.at("type");
            double amount     = body.at("amount");
            std::string note  = body.value("note", "");
            std::string date  = body.at("date");

            if (type != "income" && type != "expense") {
                sendError(res, "type 必須是 income 或 expense"); return;
            }
            if (amount <= 0) { sendError(res, "金額必須大於 0"); return; }

            int id = db->addTransaction(member_id, category_id, type, amount, note, date);
            if (id <= 0) { sendError(res, "新增失敗，請確認成員與分類是否存在"); return; }
            // Real-time write to the monthly Excel.
            updateMonthlyExcel(date.substr(0, 7));
            sendJson(res, {{"id", id}}, 201);
        } catch (const std::exception& e) { sendError(res, e.what()); }
    });

    svr.Delete(R"(/api/transactions/(\d+))", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        int id = std::stoi(req.matches[1]);
        // Capture the month before delete so we know which Excel to refresh.
        std::string month = db->getTransactionMonth(id);
        if (!db->deleteTransaction(id)) {
            sendError(res, "找不到交易記錄", 404); return;
        }
        if (!month.empty()) updateMonthlyExcel(month);
        sendJson(res, {{"success", true}});
    });

    // ── Summary ───────────────────────────────────────────────────────────────
    svr.Get("/api/summary", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        std::string month = req.has_param("month") ? req.get_param_value("month") : currentMonth();
        sendJson(res, db->getMonthlySummary(month));
    });

    // ── Export ────────────────────────────────────────────────────────────────
    // Returns the on-disk monthly xlsx (regenerated first to guarantee freshness).
    svr.Get("/api/export", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        if (config.current().excel_path.empty()) {
            sendError(res, "尚未設定 Excel 匯出路徑", 409); return;
        }
        std::string month = req.has_param("month") ? req.get_param_value("month") : currentMonth();
        updateMonthlyExcel(month);

        fs::path filePath = monthlyExcelPath(month);
        if (!fs::exists(filePath)) {
            sendError(res, "Excel 檔案不存在", 404); return;
        }

        std::ifstream f(filePath, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(f)),
                             std::istreambuf_iterator<char>());

        std::string filename = filePath.filename().u8string();
        res.set_header("Content-Disposition",
                       "attachment; filename=\"" + filename + "\"");
        res.set_content(content,
                        "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet");
    });

    // ── List on-disk Excel files (yearly folders + monthly xlsx) ──────────────
    svr.Get("/api/excel/files", [&](const httplib::Request&, httplib::Response& res) {
        if (!requireConfig(res)) return;
        json arr = json::array();
        const auto& excelDir = config.current().excel_path;
        if (excelDir.empty()) { sendJson(res, arr); return; }

        try {
            fs::path base = fs::u8path(excelDir);
            if (!fs::exists(base)) { sendJson(res, arr); return; }

            std::regex monthPattern(R"(_(\d{4})-(\d{2})\.xlsx$)");
            for (auto& yearEntry : fs::directory_iterator(base)) {
                if (!yearEntry.is_directory()) continue;
                std::string year = yearEntry.path().filename().u8string();
                if (year.size() != 4 ||
                    !std::all_of(year.begin(), year.end(),
                                 [](unsigned char c){ return std::isdigit(c); }))
                    continue;

                for (auto& fileEntry : fs::directory_iterator(yearEntry.path())) {
                    if (!fileEntry.is_regular_file()) continue;
                    if (fileEntry.path().extension() != ".xlsx") continue;
                    std::string fname = fileEntry.path().filename().u8string();
                    std::smatch m;
                    if (!std::regex_search(fname, m, monthPattern)) continue;
                    arr.push_back({
                        {"year",  m[1].str()},
                        {"month", m[1].str() + "-" + m[2].str()},
                        {"name",  fname},
                        {"path",  fileEntry.path().u8string()}
                    });
                }
            }
        } catch (const std::exception& e) {
            std::cerr << "/api/excel/files error: " << e.what() << "\n";
        }
        sendJson(res, arr);
    });

    std::cout << "Family Ledger server running at http://localhost:" << port << "\n";
    std::cout << "Configs:  " << configsDir.string() << "\n";
    if (config.isLoaded())
        std::cout << "Loaded:   " << config.currentName()
                  << "  (" << config.dbPath().string() << ")\n";
    else
        std::cout << "No config loaded — open the web UI to create one.\n";

    svr.listen("0.0.0.0", port);
    return 0;
}
