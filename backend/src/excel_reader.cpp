#include "excel_reader.h"
#include "miniz.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

// ── XML helpers ───────────────────────────────────────────────────────────────

static std::string xmlUnescape(std::string s) {
    auto replace = [&](const std::string& from, const std::string& to) {
        size_t pos = 0;
        while ((pos = s.find(from, pos)) != std::string::npos) {
            s.replace(pos, from.size(), to);
            pos += to.size();
        }
    };
    replace("&lt;",   "<");
    replace("&gt;",   ">");
    replace("&quot;", "\"");
    replace("&apos;", "'");
    replace("&amp;",  "&");
    return s;
}

// Reads the named file from a zip archive into a std::string.
static bool zipReadEntry(mz_zip_archive* zip, const char* name, std::string& out) {
    int idx = mz_zip_reader_locate_file(zip, name, nullptr, 0);
    if (idx < 0) return false;
    size_t size = 0;
    void* p = mz_zip_reader_extract_to_heap(zip, idx, &size, 0);
    if (!p) return false;
    out.assign(static_cast<const char*>(p), size);
    mz_free(p);
    return true;
}

// Extracts text between `<tag ...>` and `</tag>`. Stops at first match.
static std::string extractTagContent(const std::string& s, const std::string& tag,
                                      size_t& pos) {
    std::string open  = "<"  + tag;
    std::string close = "</" + tag + ">";
    size_t a = s.find(open, pos);
    if (a == std::string::npos) return {};
    size_t gt = s.find('>', a);
    if (gt == std::string::npos) return {};
    size_t b = s.find(close, gt + 1);
    if (b == std::string::npos) return {};
    pos = b + close.size();
    return s.substr(gt + 1, b - gt - 1);
}

// Pull the column letter prefix from a cell ref like "A12" -> "A".
static std::string columnLetter(const std::string& cellRef) {
    std::string out;
    for (char c : cellRef) {
        if (std::isalpha(static_cast<unsigned char>(c))) out += c;
        else break;
    }
    return out;
}

// ── ExcelReader ───────────────────────────────────────────────────────────────

// Parse xl/sharedStrings.xml into a flat string table. Excel always uses the
// shared strings table for text cells (our own writer uses inline strings, so
// the table is empty for files we generated, but we still need it for files
// from real Excel / LibreOffice).
static std::vector<std::string> loadSharedStrings(mz_zip_archive* zip) {
    std::vector<std::string> out;
    std::string sst;
    if (!zipReadEntry(zip, "xl/sharedStrings.xml", sst)) return out;

    std::regex siPat(R"RX(<si\b[^>]*>([\s\S]*?)</si>)RX");
    std::regex tPat (R"RX(<t\b[^>]*>([\s\S]*?)</t>)RX");
    auto siBegin = std::sregex_iterator(sst.begin(), sst.end(), siPat);
    auto siEnd   = std::sregex_iterator();
    for (auto it = siBegin; it != siEnd; ++it) {
        std::string body = (*it)[1].str();
        std::string text;
        // <si> may contain one <t>, or many <r><t>...</t></r> rich-text runs.
        auto tBegin = std::sregex_iterator(body.begin(), body.end(), tPat);
        auto tEnd   = std::sregex_iterator();
        for (auto tIt = tBegin; tIt != tEnd; ++tIt)
            text += xmlUnescape((*tIt)[1].str());
        out.push_back(std::move(text));
    }
    return out;
}

// Locate the first worksheet xml in the archive. Files we write live at
// `xl/worksheets/sheet1.xml`, but Excel can use other names — fall back to
// scanning the zip directory.
static std::string findSheetXml(mz_zip_archive* zip) {
    std::string sheet;
    if (zipReadEntry(zip, "xl/worksheets/sheet1.xml", sheet)) return sheet;

    mz_uint n = mz_zip_reader_get_num_files(zip);
    for (mz_uint i = 0; i < n; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(zip, i, &st)) continue;
        std::string name = st.m_filename;
        if (name.rfind("xl/worksheets/", 0) != 0) continue;
        if (name.size() < 4 || name.substr(name.size() - 4) != ".xml") continue;
        if (zipReadEntry(zip, name.c_str(), sheet)) return sheet;
    }
    return {};
}

std::vector<ImportedTransaction>
ExcelReader::readWorkbook(const fs::path& path) {
    std::vector<ImportedTransaction> out;

    // Skip Excel lock/temp files (`~$xxx.xlsx`) — these aren't real workbooks.
    std::string fname = path.filename().u8string();
    if (fname.size() >= 2 && fname[0] == '~' && fname[1] == '$') return out;

    // Read the file via std::ifstream (the fs::path overload uses the wide
    // Win32 API internally on Windows, which avoids any code-page tripping
    // that would trip up miniz's fopen-based init_file path).
    std::ifstream fin(path, std::ios::binary | std::ios::ate);
    if (!fin.is_open()) {
        std::cerr << "[import] open failed (locked by Excel? path encoding?): "
                  << path.u8string() << "\n";
        return out;
    }
    std::streamsize sz = fin.tellg();
    if (sz <= 0) { std::cerr << "[import] empty file: " << path.u8string() << "\n"; return out; }
    fin.seekg(0, std::ios::beg);
    std::vector<char> buf(static_cast<size_t>(sz));
    if (!fin.read(buf.data(), sz)) {
        std::cerr << "[import] read failed: " << path.u8string() << "\n";
        return out;
    }
    fin.close();

    mz_zip_archive zip;
    memset(&zip, 0, sizeof(zip));
    if (!mz_zip_reader_init_mem(&zip, buf.data(), buf.size(), 0)) {
        std::cerr << "[import] not a valid xlsx (zip): " << path.u8string() << "\n";
        return out;
    }

    auto sharedStrings = loadSharedStrings(&zip);
    std::string sheet  = findSheetXml(&zip);
    mz_zip_reader_end(&zip);
    if (sheet.empty()) {
        std::cerr << "[import] no worksheet found in: " << path.u8string() << "\n";
        return out;
    }

    // Iterate <row r="N"> ... </row>.
    std::regex rowOpen(R"RX(<row\s+[^>]*r="(\d+)"[^>]*>)RX");
    // Capture full attribute string + body so we can pull `r=` and `t=` no
    // matter the attribute order.
    std::regex cellPat(R"RX(<c\b([^>]*)>([\s\S]*?)</c>)RX");
    std::regex rAttr  (R"RX(\br="([^"]*)")RX");
    std::regex tAttr  (R"RX(\bt="([^"]*)")RX");

    auto decodeCell = [&](const std::string& attrs, const std::string& content)
            -> std::pair<std::string,std::string> {
        std::smatch am;
        std::string ref, ctype;
        if (std::regex_search(attrs, am, rAttr)) ref   = am[1].str();
        if (std::regex_search(attrs, am, tAttr)) ctype = am[1].str();

        std::string value;
        if (ctype == "inlineStr") {
            size_t p = 0;
            std::string is = extractTagContent(content, "is", p);
            size_t p2 = 0;
            value = xmlUnescape(extractTagContent(is, "t", p2));
        } else if (ctype == "s") {
            size_t p = 0;
            std::string idxStr = extractTagContent(content, "v", p);
            try {
                size_t idx = (size_t)std::stoul(idxStr);
                if (idx < sharedStrings.size()) value = sharedStrings[idx];
            } catch (...) {}
        } else {
            size_t p = 0;
            value = extractTagContent(content, "v", p);
        }
        return { ref, value };
    };

    auto rowsBegin = std::sregex_iterator(sheet.begin(), sheet.end(), rowOpen);
    auto rowsEnd   = std::sregex_iterator();

    // ── Parse header row first to map header text → column letter ─────────────
    // This way we accept any column order and both the legacy 6-column layout
    // (no 子分類) and the 7-column layout.
    std::map<std::string, std::string> headerToCol;
    for (auto it = rowsBegin; it != rowsEnd; ++it) {
        if (std::stoi((*it)[1]) != 1) continue;
        size_t rowStart = it->position() + it->length();
        size_t rowEnd   = sheet.find("</row>", rowStart);
        if (rowEnd == std::string::npos) break;
        std::string rowXml = sheet.substr(rowStart, rowEnd - rowStart);
        auto cBegin = std::sregex_iterator(rowXml.begin(), rowXml.end(), cellPat);
        auto cEnd   = std::sregex_iterator();
        for (auto ci = cBegin; ci != cEnd; ++ci) {
            auto [ref, value] = decodeCell((*ci)[1].str(), (*ci)[2].str());
            if (ref.empty() || value.empty()) continue;
            headerToCol[value] = columnLetter(ref);
        }
        break;
    }

    // Fallback: if no recognisable headers, assume our default 7-col order.
    auto colFor = [&](const std::string& header,
                      const std::string& fallback) -> std::string {
        auto it = headerToCol.find(header);
        return it != headerToCol.end() ? it->second : fallback;
    };
    const std::string colDate    = colFor("日期",   "A");
    const std::string colMember  = colFor("成員",   "B");
    const std::string colType    = colFor("類型",   "C");
    const std::string colCat     = colFor("分類",   "D");
    const std::string colSubcat  = colFor("子分類",  "");   // optional
    const std::string colAmount  = colFor("金額",   headerToCol.count("子分類") ? "F" : "E");
    const std::string colNote    = colFor("備註",   headerToCol.count("子分類") ? "G" : "F");

    // ── Parse data rows ───────────────────────────────────────────────────────
    for (auto it = rowsBegin; it != rowsEnd; ++it) {
        int rowNum = std::stoi((*it)[1]);
        if (rowNum == 1) continue;

        size_t rowStart = it->position() + it->length();
        size_t rowEnd   = sheet.find("</row>", rowStart);
        if (rowEnd == std::string::npos) continue;
        std::string rowXml = sheet.substr(rowStart, rowEnd - rowStart);

        auto cBegin = std::sregex_iterator(rowXml.begin(), rowXml.end(), cellPat);
        auto cEnd   = std::sregex_iterator();

        ImportedTransaction t;
        bool anyData = false;

        for (auto ci = cBegin; ci != cEnd; ++ci) {
            auto [ref, value] = decodeCell((*ci)[1].str(), (*ci)[2].str());
            if (ref.empty()) continue;
            std::string col = columnLetter(ref);

            if      (col == colDate)   t.date            = value;
            else if (col == colMember) t.member_name     = value;
            else if (col == colType)   t.type            = (value == "收入" || value == "income") ? "income" : "expense";
            else if (col == colCat)    t.category_name   = value;
            else if (!colSubcat.empty() && col == colSubcat) t.subcategory_name = value;
            else if (col == colAmount) {
                try { t.amount = std::stod(value); } catch (...) { t.amount = 0; }
            }
            else if (col == colNote)   t.note            = value;
            anyData = true;
        }
        if (anyData && !t.date.empty() && t.amount > 0)
            out.push_back(std::move(t));
    }
    return out;
}

std::vector<ImportedTransaction>
ExcelReader::scanDirectory(const fs::path& excelDir) {
    std::vector<ImportedTransaction> all;
    if (excelDir.empty() || !fs::exists(excelDir)) {
        std::cerr << "[import] excel_path empty or missing: "
                  << excelDir.u8string() << "\n";
        return all;
    }

    int scannedFiles = 0, parsedFiles = 0;
    try {
        // Recursive: tolerate both `{root}/{file}.xlsx` and our own
        // `{root}/{YYYY}/{name}_{YYYY-MM}.xlsx` layout.
        for (auto& entry : fs::recursive_directory_iterator(excelDir)) {
            if (!entry.is_regular_file()) continue;
            if (entry.path().extension() != ".xlsx") continue;
            // Skip Excel lock/temp files (~$xxx.xlsx); they're hidden in
            // Explorer but show up via the iterator and confuse the count.
            std::string fname = entry.path().filename().u8string();
            if (fname.size() >= 2 && fname[0] == '~' && fname[1] == '$') continue;
            scannedFiles++;
            auto rows = readWorkbook(entry.path());
            std::cerr << "[import] " << entry.path().u8string()
                      << " -> " << rows.size() << " row(s)\n";
            if (!rows.empty()) parsedFiles++;
            for (auto& r : rows) all.push_back(std::move(r));
        }
    } catch (const std::exception& e) {
        std::cerr << "[import] scanDirectory exception: " << e.what() << "\n";
    }

    std::cerr << "[import] scanned " << scannedFiles << " xlsx, parsed "
              << parsedFiles << ", total rows=" << all.size() << "\n";
    return all;
}
