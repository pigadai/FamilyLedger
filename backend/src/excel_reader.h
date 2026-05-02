#pragma once
#include <filesystem>
#include <string>
#include <vector>

struct ImportedTransaction {
    std::string date;          // YYYY-MM-DD
    std::string member_name;
    std::string type;          // "income" | "expense"
    std::string category_name;
    std::string subcategory_name;   // "" when none
    double      amount = 0;
    std::string note;
};

class ExcelReader {
public:
    // Parses a single xlsx written by our ExcelWriter. Returns parsed
    // transactions (header row stripped). Returns empty on any error.
    std::vector<ImportedTransaction>
    readWorkbook(const std::filesystem::path& path);

    // Recursively scans `excelDir` for {YYYY}/{name}_{YYYY}-{MM}.xlsx files
    // and returns merged transactions from all of them.
    std::vector<ImportedTransaction>
    scanDirectory(const std::filesystem::path& excelDir);
};
