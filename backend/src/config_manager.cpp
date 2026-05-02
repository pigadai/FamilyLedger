#include "config_manager.h"
#include <algorithm>
#include <cctype>
#include <fstream>

namespace fs = std::filesystem;
using json = nlohmann::json;

ConfigManager::ConfigManager(fs::path configsDir, fs::path lastConfigFile)
    : configsDir_(std::move(configsDir)),
      lastConfigFile_(std::move(lastConfigFile))
{
    fs::create_directories(configsDir_);
    if (lastConfigFile_.has_parent_path())
        fs::create_directories(lastConfigFile_.parent_path());
}

bool ConfigManager::isValidName(const std::string& name) {
    if (name.empty() || name.size() > 100) return false;
    if (name.find("..") != std::string::npos) return false;
    for (unsigned char c : name) {
        if (c < 32) return false;
        switch (c) {
            case '/': case '\\': case ':': case '*': case '?':
            case '<': case '>': case '|': case '"':
                return false;
            default: break;
        }
    }
    return true;
}

fs::path ConfigManager::dbPath() const {
    fs::path p = currentPath_;
    p.replace_extension(".db");
    return p;
}

void ConfigManager::persistLast() {
    try {
        std::ofstream f(lastConfigFile_);
        if (f) f << currentPath_.u8string();
    } catch (...) {}
}

bool ConfigManager::loadLast() {
    std::ifstream f(lastConfigFile_);
    if (!f) return false;
    std::string raw;
    std::getline(f, raw);
    while (!raw.empty() &&
           (raw.back() == '\r' || raw.back() == '\n' || raw.back() == ' '))
        raw.pop_back();
    if (raw.empty()) return false;

    // Try as full path first (current format), fall back to legacy "stem only".
    fs::path candidate = fs::u8path(raw);
    if (fs::exists(candidate)) return loadByPath(candidate);
    return loadByName(raw);
}

bool ConfigManager::loadByName(const std::string& name) {
    if (!isValidName(name)) return false;
    return loadByPath(configsDir_ / fs::u8path(name + ".json"));
}

bool ConfigManager::loadByPath(const fs::path& path) {
    if (!fs::exists(path)) return false;
    try {
        std::ifstream f(path);
        json j;
        f >> j;

        FamilyConfig c;
        c.family_name = j.value("family_name", "家庭記帳");
        c.excel_path  = j.value("excel_path",  "");
        if (j.contains("members") && j["members"].is_array())
            c.members = j["members"].get<std::vector<std::string>>();
        if (j.contains("expense_categories") && j["expense_categories"].is_array())
            c.expense_categories = j["expense_categories"].get<std::vector<std::string>>();
        if (j.contains("income_categories") && j["income_categories"].is_array())
            c.income_categories = j["income_categories"].get<std::vector<std::string>>();
        c.next_recurring_id = j.value("next_recurring_id", 1);
        if (j.contains("recurring") && j["recurring"].is_array()) {
            for (auto& r : j["recurring"]) {
                RecurringRule rr;
                rr.id            = r.value("id", 0);
                rr.member_name   = r.value("member_name", "");
                rr.category_name = r.value("category_name", "");
                rr.type          = r.value("type", "expense");
                rr.amount        = r.value("amount", 0.0);
                rr.note          = r.value("note", "");
                rr.frequency     = r.contains("frequency")
                                     ? r.value("frequency", "monthly")
                                     : r.value("interval",  "monthly");
                rr.start_date    = r.value("start_date", "");

                // last_processed_month is YYYY-MM. Older configs stored a full
                // YYYY-MM-DD string under `last_processed_date` or `last_run_date`;
                // truncate to month for backward compat.
                if (r.contains("last_processed_month")) {
                    rr.last_processed_month = r.value("last_processed_month", "");
                } else {
                    std::string legacy = r.contains("last_processed_date")
                                           ? r.value("last_processed_date", "")
                                           : r.value("last_run_date",       "");
                    if (legacy.size() >= 7) rr.last_processed_month = legacy.substr(0, 7);
                }
                c.recurring.push_back(std::move(rr));
            }
        }

        config_      = std::move(c);
        currentPath_ = path;
        currentName_ = path.stem().u8string();
        loaded_      = true;
        persistLast();
        return true;
    } catch (...) {
        return false;
    }
}

bool ConfigManager::createNew(const std::string& name, const std::string& familyName) {
    if (!isValidName(name)) return false;
    return createNewAtPath(configsDir_ / fs::u8path(name + ".json"), familyName);
}

bool ConfigManager::createNewAtPath(const fs::path& path, const std::string& familyName) {
    if (fs::exists(path)) return false;
    try {
        if (path.has_parent_path())
            fs::create_directories(path.parent_path());
    } catch (...) { return false; }

    FamilyConfig c;
    c.family_name = familyName;

    config_      = std::move(c);
    currentPath_ = path;
    currentName_ = path.stem().u8string();
    loaded_      = true;

    if (!save()) {
        loaded_ = false;
        currentPath_.clear();
        currentName_.clear();
        return false;
    }
    persistLast();
    return true;
}

bool ConfigManager::save() {
    if (!loaded_) return false;

    json j;
    j["family_name"]         = config_.family_name;
    j["excel_path"]          = config_.excel_path;
    j["members"]             = config_.members;
    j["expense_categories"]  = config_.expense_categories;
    j["income_categories"]   = config_.income_categories;
    j["next_recurring_id"]   = config_.next_recurring_id;
    j["recurring"]           = json::array();
    for (auto& r : config_.recurring) {
        j["recurring"].push_back({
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

    try {
        std::ofstream f(currentPath_);
        if (!f) return false;
        f << j.dump(2);
        return true;
    } catch (...) {
        return false;
    }
}

std::vector<std::string> ConfigManager::listConfigs() {
    std::vector<std::string> out;
    if (!fs::exists(configsDir_)) return out;
    for (auto& entry : fs::directory_iterator(configsDir_)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json")
            out.push_back(entry.path().stem().u8string());
    }
    std::sort(out.begin(), out.end());
    return out;
}
