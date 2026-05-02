#pragma once
#include <string>

namespace dialogs {

// Show a native folder picker. Returns the selected path in UTF-8, or "" if
// the user cancelled or the platform is unsupported.
std::string pickFolder(const std::string& title = "選擇資料夾",
                       const std::string& initial = "");

// Show a native file picker. `filterDesc` and `filterPattern` are paired,
// e.g. ("JSON 設定檔", "*.json"). Returns the selected file path in UTF-8.
std::string pickFile(const std::string& title       = "選擇檔案",
                     const std::string& initial     = "",
                     const std::string& filterDesc  = "All Files",
                     const std::string& filterGlob  = "*.*");

} // namespace dialogs
