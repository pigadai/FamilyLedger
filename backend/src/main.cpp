#include <httplib.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <clocale>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <regex>
#include <set>
#include <utility>
#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#endif
#include "config_manager.h"
#include "database.h"
#include "dialogs.h"
#include "excel_reader.h"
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

static std::string currentDate() {
    time_t now = time(nullptr);
    tm* t = localtime(&now);
    char buf[12];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d",
             t->tm_year + 1900, t->tm_mon + 1, t->tm_mday);
    return buf;
}

// ── Date arithmetic ───────────────────────────────────────────────────────────

struct YMD { int y = 0, m = 0, d = 0; };

static YMD parseYMD(const std::string& s) {
    YMD r{};
    if (s.size() >= 10) {
        try {
            r.y = std::stoi(s.substr(0, 4));
            r.m = std::stoi(s.substr(5, 2));
            r.d = std::stoi(s.substr(8, 2));
        } catch (...) { r = {}; }
    }
    return r;
}

static std::string formatYMD(YMD r) {
    char buf[12];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d", r.y, r.m, r.d);
    return buf;
}

static YMD normalize(int y, int m, int d) {
    std::tm t = {};
    t.tm_year = y - 1900;
    t.tm_mon  = m - 1;
    t.tm_mday = d;
    t.tm_hour = 12;  // avoid DST edge cases
    std::mktime(&t);
    return { t.tm_year + 1900, t.tm_mon + 1, t.tm_mday };
}

static YMD addDays  (YMD r, int days)   { return normalize(r.y, r.m, r.d + days);   }
static YMD addMonths(YMD r, int months) { return normalize(r.y, r.m + months, r.d); }

static int compareYMD(YMD a, YMD b) {
    if (a.y != b.y) return a.y < b.y ? -1 : 1;
    if (a.m != b.m) return a.m < b.m ? -1 : 1;
    if (a.d != b.d) return a.d < b.d ? -1 : 1;
    return 0;
}

// "YYYY-MM" → ("YYYY-MM-01", last day of that month).
static std::pair<std::string, std::string> monthRange(const std::string& month) {
    if (month.size() < 7) return {"", ""};
    int y = std::stoi(month.substr(0, 4));
    int m = std::stoi(month.substr(5, 2));
    YMD last = normalize(y, m + 1, 0); // day 0 of next month = last day of this
    return { month + "-01", formatYMD(last) };
}

// Last day of the given month.
static int lastDayOfMonth(int y, int m) {
    YMD r = normalize(y, m + 1, 0);
    return r.d;
}

// Compare two YYYY-MM strings (string compare works because of zero-padding).
static int compareMonths(const std::string& a, const std::string& b) {
    if (a == b) return 0;
    return a < b ? -1 : 1;
}

// Step a YYYY-MM forward by N months.
static std::string addMonthString(const std::string& ym, int delta) {
    if (ym.size() < 7) return ym;
    int y = std::stoi(ym.substr(0, 4));
    int m = std::stoi(ym.substr(5, 2));
    YMD r = normalize(y, m + delta, 1);
    char buf[8];
    snprintf(buf, sizeof(buf), "%04d-%02d", r.y, r.m);
    return buf;
}

// Expand a recurring rule into the dates it should produce within `month`
// (YYYY-MM). Anchors:
//   weekly  → same weekday as start_date, every week within the month
//   monthly → same day-of-month as start_date (clamped to month length)
//   yearly  → only contributes when `month` equals start month
// Dates earlier than start_date are skipped.
static std::vector<std::string>
expandRuleForMonth(const RecurringRule& rule, const std::string& month) {
    std::vector<std::string> out;
    if (rule.start_date.size() < 10 || month.size() < 7) return out;

    YMD start = parseYMD(rule.start_date);
    if (start.y == 0) return out;

    int year  = std::stoi(month.substr(0, 4));
    int mon   = std::stoi(month.substr(5, 2));

    if (rule.frequency == "yearly") {
        if (mon != start.m) return out;
        int day = std::min(start.d, lastDayOfMonth(year, mon));
        YMD candidate = { year, mon, day };
        if (compareYMD(candidate, start) >= 0) out.push_back(formatYMD(candidate));
        return out;
    }

    if (rule.frequency == "monthly") {
        int day = std::min(start.d, lastDayOfMonth(year, mon));
        YMD candidate = { year, mon, day };
        if (compareYMD(candidate, start) >= 0) out.push_back(formatYMD(candidate));
        return out;
    }

    if (rule.frequency == "weekly") {
        // Weekday of the start date — std::tm tm_wday: Sunday=0..Saturday=6.
        std::tm tm0 = {};
        tm0.tm_year = start.y - 1900;
        tm0.tm_mon  = start.m - 1;
        tm0.tm_mday = start.d;
        tm0.tm_hour = 12;
        std::mktime(&tm0);
        int targetWday = tm0.tm_wday;

        int last = lastDayOfMonth(year, mon);
        for (int d = 1; d <= last; ++d) {
            std::tm tt = {};
            tt.tm_year = year - 1900;
            tt.tm_mon  = mon - 1;
            tt.tm_mday = d;
            tt.tm_hour = 12;
            std::mktime(&tt);
            if (tt.tm_wday != targetWday) continue;
            YMD cand = { year, mon, d };
            if (compareYMD(cand, start) < 0) continue;
            out.push_back(formatYMD(cand));
        }
        return out;
    }

    return out;
}

int main(int argc, char* argv[]) {
#ifdef _WIN32
    // Render UTF-8 stdout/stderr correctly even when the terminal's output
    // code page is the default (Big5/CP950 on zh-TW). Belt-and-suspenders
    // alongside the app.manifest's activeCodePage=UTF-8 — the manifest covers
    // file APIs (fopen / std::filesystem) but not the console.
    SetConsoleOutputCP(CP_UTF8);
#endif
    // Make the C runtime treat narrow strings as UTF-8 (Win10 1803+). This
    // backstops the manifest in case it didn't get embedded by the build.
    std::setlocale(LC_ALL, ".UTF-8");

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

    // ── Recurring rule processor ──────────────────────────────────────────────
    std::string lastRecurringRunDate;

    // Expand recurring rules a whole month at a time. A rule contributes once
    // per "due month" — for `monthly` that's a single dated transaction on the
    // anchor day, for `weekly` it's every matching weekday in the month, for
    // `yearly` it's the anchor day in the anchor month. `last_processed_month`
    // is bumped to the latest expanded month so a rule can't fire twice for
    // the same month even across restarts.
    //
    // Optionally, when `triggerMonth` is set, we always advance up through
    // that month even if it's "in the future" relative to today — this is
    // how a fresh month's first manual transaction kicks off the recurring
    // entries for that month.
    auto processRecurring = [&](const std::string& triggerMonth = "") {
        if (!config.isLoaded() || !db) return;
        std::string today      = currentDate();
        std::string thisMonth  = today.substr(0, 7);
        std::string targetMonth = triggerMonth.empty() ? thisMonth
                                                        : triggerMonth;
        if (compareMonths(targetMonth, thisMonth) < 0) targetMonth = thisMonth;

        std::set<std::string> dirtyMonths;
        int totalGenerated = 0;

        std::cout << "[recurring] scanning " << config.current().recurring.size()
                  << " rule(s), today=" << today
                  << " target=" << targetMonth << "\n";

        for (auto& rule : config.current().recurring) {
            int memberId = 0, categoryId = 0;
            for (auto& m : db->getMembers())
                if (m.name == rule.member_name) { memberId = m.id; break; }
            for (auto& c : db->getCategories(rule.type))
                if (c.name == rule.category_name) { categoryId = c.id; break; }
            if (!memberId || !categoryId) {
                std::cout << "[recurring] rule#" << rule.id
                          << " skipped (member/category not found)\n";
                continue;
            }
            if (rule.start_date.size() < 10) continue;

            // Subcategory: optional; resolve if note format is "subcat: note".
            // We don't store subcategory_name on the rule yet — leave 0.
            int subcategoryId = 0;

            // The first month a rule should produce is its start_date's month;
            // afterwards we step from last_processed_month.
            std::string startMonth = rule.start_date.substr(0, 7);
            std::string fromMonth  = rule.last_processed_month.empty()
                ? startMonth
                : addMonthString(rule.last_processed_month, 1);

            // Walk month-by-month up to targetMonth, expanding each.
            int generatedForRule = 0;
            std::string m = fromMonth;
            while (compareMonths(m, targetMonth) <= 0) {
                auto dates = expandRuleForMonth(rule, m);
                for (auto& d : dates) {
                    int newId = db->addTransaction(memberId, categoryId, rule.type,
                                                   rule.amount, rule.note, d,
                                                   /*is_recurring=*/true,
                                                   subcategoryId);
                    if (newId <= 0) {
                        std::cerr << "[recurring] rule#" << rule.id
                                  << " addTransaction failed at " << d << "\n";
                        continue;
                    }
                    dirtyMonths.insert(d.substr(0, 7));
                    generatedForRule++;
                    totalGenerated++;
                    std::cout << "[recurring]   +txn id=" << newId
                              << " date=" << d
                              << " " << rule.member_name << "/" << rule.category_name
                              << " " << rule.type << " " << rule.amount << "\n";
                }
                rule.last_processed_month = m;
                m = addMonthString(m, 1);
            }

            // Per-rule save so a crash mid-batch can't double-fire other rules.
            if (generatedForRule > 0) {
                if (!config.save())
                    std::cerr << "[recurring] config save failed after rule#"
                              << rule.id << "\n";
            }
        }

        for (auto& m : dirtyMonths) updateMonthlyExcel(m);

        if (totalGenerated > 0)
            std::cout << "[recurring] generated " << totalGenerated
                      << " txn(s) across " << dirtyMonths.size() << " month(s)\n";

        lastRecurringRunDate = today;
    };

    auto processRecurringIfDue = [&]() {
        if (!config.isLoaded() || !db) return;
        std::string today = currentDate();
        if (lastRecurringRunDate == today) return;
        processRecurring("");
    };

    // Initial load.
    if (config.loadLast()) {
        applyConfig();
        processRecurring();
    }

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
            {"path",         config.currentPath().u8string()},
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
            std::string familyName = body.value("family_name", "家庭記帳");

            std::string path = body.value("path", "");
            std::string name = body.value("name", "");

            bool ok = false;
            if (!path.empty()) {
                fs::path p = fs::u8path(path);
                // If user supplied a directory, append "{name}.json".
                if (fs::exists(p) && fs::is_directory(p)) {
                    if (name.empty() || !ConfigManager::isValidName(name)) {
                        sendError(res, "選擇了資料夾，請另外輸入合法的設定檔名稱"); return;
                    }
                    p /= fs::u8path(name + ".json");
                } else if (p.extension() != ".json") {
                    p += ".json";
                }
                ok = config.createNewAtPath(p, familyName);
            } else {
                if (!ConfigManager::isValidName(name)) {
                    sendError(res, "設定檔名稱包含不合法字元"); return;
                }
                ok = config.createNew(name, familyName);
            }

            if (!ok) { sendError(res, "設定檔已存在或無法建立"); return; }
            applyConfig();
            processRecurring();
            sendJson(res, {{"success", true},
                           {"name", config.currentName()},
                           {"path", config.currentPath().u8string()}}, 201);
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
            processRecurring();
            sendJson(res, {{"success", true}, {"name", name}});
        } catch (const std::exception& e) { sendError(res, e.what()); }
    });

    svr.Post("/api/config/load_path", [&](const httplib::Request& req, httplib::Response& res) {
        try {
            auto body = json::parse(req.body);
            std::string path = body.at("path");
            if (path.empty()) { sendError(res, "未指定路徑"); return; }
            if (!config.loadByPath(fs::u8path(path))) {
                sendError(res, "找不到或無法讀取設定檔", 404); return;
            }
            applyConfig();
            processRecurring();
            sendJson(res, {{"success", true},
                           {"name", config.currentName()},
                           {"path", config.currentPath().u8string()}});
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

    // ── Subcategories ─────────────────────────────────────────────────────────
    svr.Get("/api/subcategories", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        int catId = 0;
        if (req.has_param("category_id")) {
            try { catId = std::stoi(req.get_param_value("category_id")); }
            catch (...) {}
        }
        json arr = json::array();
        for (auto& s : db->getSubcategories(catId))
            arr.push_back({{"id", s.id}, {"category_id", s.category_id},
                           {"name", s.name}});
        sendJson(res, arr);
    });

    svr.Post("/api/subcategories", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        try {
            auto body = json::parse(req.body);
            int category_id  = body.at("category_id");
            std::string name = body.at("name");
            if (category_id <= 0 || name.empty()) {
                sendError(res, "category_id 與 name 必填"); return;
            }
            int id = db->addSubcategory(category_id, name);
            if (id <= 0) { sendError(res, "子分類已存在或新增失敗"); return; }
            sendJson(res, {{"id", id}, {"category_id", category_id}, {"name", name}}, 201);
        } catch (const std::exception& e) { sendError(res, e.what()); }
    });

    svr.Delete(R"(/api/subcategories/(\d+))", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        int id = std::stoi(req.matches[1]);
        if (!db->deleteSubcategory(id)) {
            sendError(res, "找不到子分類或有關聯交易", 404); return;
        }
        sendJson(res, {{"success", true}});
    });

    // ── Transactions ──────────────────────────────────────────────────────────
    svr.Get("/api/transactions", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        processRecurringIfDue();
        std::string month = req.has_param("month") ? req.get_param_value("month") : "";
        std::string from  = req.has_param("from")  ? req.get_param_value("from")  : "";
        std::string to    = req.has_param("to")    ? req.get_param_value("to")    : "";

        std::vector<Transaction> rows;
        if (!from.empty() || !to.empty())  rows = db->getTransactionsRange(from, to);
        else                                rows = db->getTransactions(month);

        json arr = json::array();
        for (auto& t : rows)
            arr.push_back({
                {"id",               t.id},
                {"member_id",        t.member_id},
                {"member_name",      t.member_name},
                {"category_id",      t.category_id},
                {"category_name",    t.category_name},
                {"subcategory_id",   t.subcategory_id},
                {"subcategory_name", t.subcategory_name},
                {"type",             t.type},
                {"amount",           t.amount},
                {"note",             t.note},
                {"date",             t.date},
                {"is_recurring",     t.is_recurring}
            });
        sendJson(res, arr);
    });

    svr.Post("/api/transactions", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        try {
            auto body            = json::parse(req.body);
            int member_id        = body.at("member_id");
            int category_id      = body.at("category_id");
            int subcategory_id   = body.value("subcategory_id", 0);
            std::string type     = body.at("type");
            double amount        = body.at("amount");
            std::string note     = body.value("note", "");
            std::string date     = body.at("date");

            if (type != "income" && type != "expense") {
                sendError(res, "type 必須是 income 或 expense"); return;
            }
            if (amount <= 0) { sendError(res, "金額必須大於 0"); return; }

            int id = db->addTransaction(member_id, category_id, type, amount, note,
                                        date, /*is_recurring=*/false, subcategory_id);
            if (id <= 0) { sendError(res, "新增失敗，請確認成員與分類是否存在"); return; }
            // If this is the first time we touch a brand-new month, expand any
            // recurring rules for that month before re-rendering its Excel.
            std::string txnMonth = date.substr(0, 7);
            processRecurring(txnMonth);
            updateMonthlyExcel(txnMonth);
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

    svr.Patch(R"(/api/transactions/(\d+))", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        int id = std::stoi(req.matches[1]);
        try {
            auto patch = json::parse(req.body);

            if (patch.contains("type")) {
                std::string t = patch["type"];
                if (t != "income" && t != "expense") {
                    sendError(res, "type 必須是 income 或 expense"); return;
                }
            }
            if (patch.contains("amount")) {
                double a = patch["amount"];
                if (a <= 0) { sendError(res, "金額必須大於 0"); return; }
            }

            // Changing category but not subcategory: auto-clear subcategory_id
            // since the old one no longer belongs to the new parent category.
            if (patch.contains("category_id") && !patch.contains("subcategory_id")) {
                patch["subcategory_id"] = nullptr;
            }

            std::string oldMonth = db->getTransactionMonth(id);
            if (!db->updateTransaction(id, patch)) {
                sendError(res, "更新失敗，可能是欄位無變動或交易不存在"); return;
            }
            std::string newMonth = db->getTransactionMonth(id);

            // Rewrite the affected month(s); if the date moved across months,
            // both old and new files need to be regenerated.
            if (!oldMonth.empty()) updateMonthlyExcel(oldMonth);
            if (!newMonth.empty() && newMonth != oldMonth)
                updateMonthlyExcel(newMonth);

            sendJson(res, {{"success", true}});
        } catch (const std::exception& e) { sendError(res, e.what()); }
    });

    // ── Summary ───────────────────────────────────────────────────────────────
    svr.Get("/api/summary", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        processRecurringIfDue();

        std::string from  = req.has_param("from")  ? req.get_param_value("from")  : "";
        std::string to    = req.has_param("to")    ? req.get_param_value("to")    : "";
        std::string month = req.has_param("month") ? req.get_param_value("month") : "";

        if (from.empty() && to.empty() && month.empty()) month = currentMonth();
        if (!month.empty() && from.empty() && to.empty()) {
            auto r = monthRange(month);
            from = r.first; to = r.second;
        }
        sendJson(res, db->getRangeSummary(from, to));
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

    // ── List on-disk Excel files ──────────────────────────────────────────────
    // Walks the excel_path recursively, returning every .xlsx found. Year/month
    // are populated best-effort by parsing the filename — files that don't
    // follow our naming convention still appear so the user can import legacy
    // data.
    svr.Get("/api/excel/files", [&](const httplib::Request&, httplib::Response& res) {
        if (!requireConfig(res)) return;
        json arr = json::array();
        const auto& excelDir = config.current().excel_path;
        if (excelDir.empty()) { sendJson(res, arr); return; }

        try {
            fs::path base = fs::u8path(excelDir);
            if (!fs::exists(base)) { sendJson(res, arr); return; }

            std::regex monthPattern(R"RX((\d{4})-(\d{2}))RX");
            for (auto& entry : fs::recursive_directory_iterator(base)) {
                if (!entry.is_regular_file()) continue;
                if (entry.path().extension() != ".xlsx") continue;
                std::string fname = entry.path().filename().u8string();
                if (fname.size() >= 2 && fname[0] == '~' && fname[1] == '$') continue;
                std::string year, month;
                std::smatch m;
                if (std::regex_search(fname, m, monthPattern)) {
                    year  = m[1].str();
                    month = year + "-" + m[2].str();
                }
                arr.push_back({
                    {"year",  year},
                    {"month", month},
                    {"name",  fname},
                    {"path",  entry.path().u8string()}
                });
            }
        } catch (const std::exception& e) {
            std::cerr << "/api/excel/files error: " << e.what() << "\n";
        }
        sendJson(res, arr);
    });

    // ── Recurring rules ───────────────────────────────────────────────────────
    svr.Get("/api/recurring", [&](const httplib::Request&, httplib::Response& res) {
        if (!requireConfig(res)) return;
        json arr = json::array();
        for (auto& r : config.current().recurring) {
            arr.push_back({
                {"id",                   r.id},
                {"member_name",          r.member_name},
                {"category_name",        r.category_name},
                {"type",                 r.type},
                {"amount",               r.amount},
                {"note",                 r.note},
                {"frequency",            r.frequency},
                {"start_date",           r.start_date},
                {"last_processed_month", r.last_processed_month}
            });
        }
        sendJson(res, arr);
    });

    svr.Post("/api/recurring", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        try {
            auto body = json::parse(req.body);
            RecurringRule r;
            r.member_name   = body.at("member_name");
            r.category_name = body.at("category_name");
            r.type          = body.at("type");
            r.amount        = body.at("amount");
            r.note          = body.value("note", "");
            r.frequency     = body.value("frequency", "monthly");
            r.start_date    = body.at("start_date");

            if (r.type != "income" && r.type != "expense") {
                sendError(res, "type 必須是 income 或 expense"); return;
            }
            if (r.amount <= 0) { sendError(res, "金額必須大於 0"); return; }
            if (r.frequency != "weekly" && r.frequency != "monthly" &&
                r.frequency != "yearly") {
                sendError(res, "frequency 必須是 weekly/monthly/yearly"); return;
            }
            if (r.start_date.size() < 10) {
                sendError(res, "start_date 必須是 YYYY-MM-DD"); return;
            }

            r.id = config.current().next_recurring_id++;
            config.current().recurring.push_back(r);
            config.save();
            // Backfill: weekly/monthly fill the start month immediately, plus
            // any months between start and today.
            processRecurring();
            sendJson(res, {{"id", r.id}}, 201);
        } catch (const std::exception& e) { sendError(res, e.what()); }
    });

    svr.Delete(R"(/api/recurring/(\d+))", [&](const httplib::Request& req, httplib::Response& res) {
        if (!requireConfig(res)) return;
        int id = std::stoi(req.matches[1]);
        auto& list = config.current().recurring;
        auto before = list.size();
        list.erase(std::remove_if(list.begin(), list.end(),
                                  [id](const RecurringRule& r){ return r.id == id; }),
                   list.end());
        if (list.size() == before) { sendError(res, "找不到該規則", 404); return; }
        if (!config.save()) {
            sendError(res, "規則已從記憶體移除，但設定檔寫入失敗，請檢查檔案權限");
            return;
        }
        sendJson(res, {{"success", true}});
    });

    // ── Native dialogs (folder / file picker) ─────────────────────────────────
    svr.Post("/api/dialog/folder", [&](const httplib::Request& req, httplib::Response& res) {
        std::string title   = "選擇資料夾";
        std::string initial;
        try {
            if (!req.body.empty()) {
                auto body = json::parse(req.body);
                title   = body.value("title",   title);
                initial = body.value("initial", initial);
            }
        } catch (...) {}
        std::string picked = dialogs::pickFolder(title, initial);
        sendJson(res, {{"path", picked}});
    });

    svr.Post("/api/dialog/file", [&](const httplib::Request& req, httplib::Response& res) {
        std::string title       = "選擇檔案";
        std::string initial;
        std::string filterDesc  = "JSON 設定檔";
        std::string filterGlob  = "*.json";
        try {
            if (!req.body.empty()) {
                auto body = json::parse(req.body);
                title      = body.value("title",        title);
                initial    = body.value("initial",      initial);
                filterDesc = body.value("filter_desc",  filterDesc);
                filterGlob = body.value("filter_glob",  filterGlob);
            }
        } catch (...) {}
        std::string picked = dialogs::pickFile(title, initial, filterDesc, filterGlob);
        sendJson(res, {{"path", picked}});
    });

    // ── Import from existing Excel files in excel_path ────────────────────────
    svr.Post("/api/import-existing", [&](const httplib::Request&, httplib::Response& res) {
        if (!requireConfig(res)) return;
        const std::string& excelDir = config.current().excel_path;
        if (excelDir.empty()) { sendError(res, "尚未設定 Excel 匯出路徑"); return; }

        // Count xlsx files first so the response can distinguish "no files"
        // from "files found but unparseable". Excel lock files (~$xxx.xlsx)
        // are skipped — they're not real workbooks and would inflate the count.
        int xlsxFound = 0;
        try {
            fs::path base = fs::u8path(excelDir);
            if (fs::exists(base)) {
                for (auto& e : fs::recursive_directory_iterator(base)) {
                    if (!e.is_regular_file()) continue;
                    if (e.path().extension() != ".xlsx") continue;
                    std::string fn = e.path().filename().u8string();
                    if (fn.size() >= 2 && fn[0] == '~' && fn[1] == '$') continue;
                    xlsxFound++;
                }
            }
        } catch (...) {}

        ExcelReader reader;
        auto rows = reader.scanDirectory(fs::u8path(excelDir));

        int imported = 0;
        std::set<std::string> dirtyMonths;

        for (auto& r : rows) {
            // One-shot data fix: legacy "飲料" expense category becomes
            // category=飲食 with subcategory=飲料. Other rows pass through.
            if (r.type == "expense" && r.category_name == "飲料"
                && r.subcategory_name.empty()) {
                r.category_name    = "飲食";
                r.subcategory_name = "飲料";
            }

            // Auto-create missing member / category / subcategory.
            int memberId = 0, categoryId = 0;
            for (auto& m : db->getMembers())
                if (m.name == r.member_name) { memberId = m.id; break; }
            if (!memberId && !r.member_name.empty())
                memberId = db->addMember(r.member_name);

            for (auto& c : db->getCategories(r.type))
                if (c.name == r.category_name) { categoryId = c.id; break; }
            if (!categoryId && !r.category_name.empty())
                categoryId = db->addCategory(r.category_name, r.type);

            if (!memberId || !categoryId) continue;

            int subcategoryId = 0;
            if (!r.subcategory_name.empty())
                subcategoryId = db->ensureSubcategory(categoryId, r.subcategory_name);

            int id = db->addTransaction(memberId, categoryId, r.type, r.amount,
                                        r.note, r.date,
                                        /*is_recurring=*/false, subcategoryId);
            if (id > 0) {
                imported++;
                dirtyMonths.insert(r.date.substr(0, 7));
            }
        }
        if (imported > 0) {
            snapshotToConfig();
            for (auto& m : dirtyMonths) updateMonthlyExcel(m);
        }
        sendJson(res, {
            {"imported",      imported},
            {"scanned_files", xlsxFound},
            {"parsed_rows",   (int)rows.size()}
        });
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
