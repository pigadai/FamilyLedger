#include "config_manager.h"
#include <algorithm>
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

fs::path ConfigManager::configPathFor(const std::string& name) const {
    // fs::u8path so Traditional Chinese names round-trip correctly on Windows.
    return configsDir_ / fs::u8path(name + ".json");
}

fs::path ConfigManager::dbPathFor(const std::string& name) const {
    return configsDir_ / fs::u8path(name + ".db");
}

fs::path ConfigManager::dbPath() const {
    return dbPathFor(currentName_);
}

bool ConfigManager::loadLast() {
    std::ifstream f(lastConfigFile_);
    if (!f) return false;
    std::string name;
    std::getline(f, name);
    while (!name.empty() && (name.back() == '\r' || name.back() == '\n' || name.back() == ' '))
        name.pop_back();
    if (name.empty()) return false;
    return loadByName(name);
}

bool ConfigManager::loadByName(const std::string& name) {
    if (!isValidName(name)) return false;
    auto path = configPathFor(name);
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

        config_      = std::move(c);
        currentName_ = name;
        loaded_      = true;
        persistLast();
        return true;
    } catch (...) {
        return false;
    }
}

bool ConfigManager::createNew(const std::string& name, const std::string& familyName) {
    if (!isValidName(name)) return false;
    auto path = configPathFor(name);
    if (fs::exists(path)) return false;

    FamilyConfig c;
    c.family_name = familyName;
    // members & categories left empty; DB will seed defaults and a snapshot
    // will sync them back into the JSON after applyConfig() runs.

    config_      = std::move(c);
    currentName_ = name;
    loaded_      = true;

    if (!save()) {
        loaded_ = false;
        currentName_.clear();
        return false;
    }
    persistLast();
    return true;
}

bool ConfigManager::save() {
    if (!loaded_) return false;
    auto path = configPathFor(currentName_);

    json j;
    j["family_name"]         = config_.family_name;
    j["excel_path"]          = config_.excel_path;
    j["members"]             = config_.members;
    j["expense_categories"]  = config_.expense_categories;
    j["income_categories"]   = config_.income_categories;

    try {
        std::ofstream f(path);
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

void ConfigManager::persistLast() {
    try {
        std::ofstream f(lastConfigFile_);
        if (f) f << currentName_;
    } catch (...) {}
}
