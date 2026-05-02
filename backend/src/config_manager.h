#pragma once
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

struct RecurringRule {
    int          id                  = 0;     // local-to-this-config id
    std::string  member_name;
    std::string  category_name;
    std::string  type;                        // "income" | "expense"
    double       amount              = 0;
    std::string  note;
    std::string  frequency;                   // "weekly" | "monthly" | "yearly"
    std::string  start_date;                  // YYYY-MM-DD
    std::string  last_processed_month;        // YYYY-MM ; "" means never expanded
};

struct FamilyConfig {
    std::string family_name = "家庭記帳";
    std::string excel_path;
    std::vector<std::string> members;
    std::vector<std::string> expense_categories;
    std::vector<std::string> income_categories;
    std::vector<RecurringRule> recurring;
    int next_recurring_id = 1;
};

class ConfigManager {
public:
    ConfigManager(std::filesystem::path configsDir,
                  std::filesystem::path lastConfigFile);

    bool isLoaded() const { return loaded_; }

    // Try loading the config pointed to by last_config.txt.
    bool loadLast();

    // Load a config in the default configs directory by stem name.
    bool loadByName(const std::string& name);
    // Load a config from any path on disk.
    bool loadByPath(const std::filesystem::path& path);

    // Create a new config in the default directory.
    bool createNew(const std::string& name,
                   const std::string& familyName = "家庭記帳");
    // Create a new config at an arbitrary path.
    bool createNewAtPath(const std::filesystem::path& path,
                         const std::string& familyName = "家庭記帳");

    // Persist the in-memory config back to disk.
    bool save();

    // Directory scan for existing configs (default dir only).
    std::vector<std::string> listConfigs();

    const FamilyConfig& current() const { return config_; }
    FamilyConfig&       current()       { return config_; }

    std::string             currentName() const { return currentName_; }
    std::filesystem::path   currentPath() const { return currentPath_; }
    std::filesystem::path   dbPath() const;

    static bool isValidName(const std::string& name);

private:
    std::filesystem::path configsDir_;
    std::filesystem::path lastConfigFile_;
    std::filesystem::path currentPath_;        // full path to active .json file
    std::string           currentName_;        // stem of currentPath_
    FamilyConfig          config_;
    bool                  loaded_ = false;

    void persistLast();
};
