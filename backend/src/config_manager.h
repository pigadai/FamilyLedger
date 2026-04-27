#pragma once
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

struct FamilyConfig {
    std::string family_name = "家庭記帳";
    std::string excel_path;
    std::vector<std::string> members;
    std::vector<std::string> expense_categories;
    std::vector<std::string> income_categories;
};

class ConfigManager {
public:
    ConfigManager(std::filesystem::path configsDir,
                  std::filesystem::path lastConfigFile);

    bool isLoaded() const { return loaded_; }

    // Try loading the config pointed to by last_config.txt.
    bool loadLast();

    // Load a config by its name (filename without .json extension).
    bool loadByName(const std::string& name);

    // Create a new config file. Fails if it already exists or name invalid.
    bool createNew(const std::string& name,
                   const std::string& familyName = "家庭記帳");

    // Persist the in-memory config back to disk.
    bool save();

    // Directory scan for existing configs.
    std::vector<std::string> listConfigs();

    const FamilyConfig& current() const { return config_; }
    FamilyConfig&       current()       { return config_; }

    std::string             currentName() const { return currentName_; }
    std::filesystem::path   dbPath() const;

    static bool isValidName(const std::string& name);

private:
    std::filesystem::path configsDir_;
    std::filesystem::path lastConfigFile_;
    std::string           currentName_;
    FamilyConfig          config_;
    bool                  loaded_ = false;

    std::filesystem::path configPathFor(const std::string& name) const;
    std::filesystem::path dbPathFor(const std::string& name) const;
    void persistLast();
};
