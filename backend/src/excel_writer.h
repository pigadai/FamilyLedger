#pragma once
#include "database.h"
#include <string>
#include <vector>

class ExcelWriter {
public:
    void exportToFile(
        const std::vector<Transaction>& transactions,
        const nlohmann::json& summary,
        const std::string& month,
        const std::string& outPath
    );

private:
    std::string xmlEscape(const std::string& s);
    std::string colLetter(int col); // 1-based → "A","B",...
    std::string cellRef(int col, int row);

    std::string buildContentTypes();
    std::string buildRels();
    std::string buildWorkbook();
    std::string buildWorkbookRels();
    std::string buildStyles();
    std::string buildSheet1(const std::vector<Transaction>& txns);
    std::string buildSheet2(const nlohmann::json& summary, const std::string& month);
};
