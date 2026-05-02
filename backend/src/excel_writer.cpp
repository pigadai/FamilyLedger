#include "excel_writer.h"
#include "miniz.h"
#include <sstream>
#include <iomanip>
#include <stdexcept>

using json = nlohmann::json;

// ── Helpers ───────────────────────────────────────────────────────────────────

std::string ExcelWriter::xmlEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&':  out += "&amp;";  break;
            case '<':  out += "&lt;";   break;
            case '>':  out += "&gt;";   break;
            case '"':  out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default:   out += c;
        }
    }
    return out;
}

std::string ExcelWriter::colLetter(int col) {
    std::string r;
    while (col > 0) {
        col--;
        r = char('A' + col % 26) + r;
        col /= 26;
    }
    return r;
}

std::string ExcelWriter::cellRef(int col, int row) {
    return colLetter(col) + std::to_string(row);
}

// ── ZIP helper ────────────────────────────────────────────────────────────────

static void zipAdd(mz_zip_archive* zip, const char* path, const std::string& content) {
    if (!mz_zip_writer_add_mem(zip, path, content.data(), content.size(),
                               MZ_DEFAULT_COMPRESSION)) {
        throw std::runtime_error(std::string("Failed to add to ZIP: ") + path);
    }
}

// ── XML parts ─────────────────────────────────────────────────────────────────

std::string ExcelWriter::buildContentTypes() {
    return R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
  <Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
  <Default Extension="xml"  ContentType="application/xml"/>
  <Override PartName="/xl/workbook.xml"
    ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/>
  <Override PartName="/xl/worksheets/sheet1.xml"
    ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/>
  <Override PartName="/xl/worksheets/sheet2.xml"
    ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/>
  <Override PartName="/xl/styles.xml"
    ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml"/>
</Types>)";
}

std::string ExcelWriter::buildRels() {
    return R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
  <Relationship Id="rId1"
    Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument"
    Target="xl/workbook.xml"/>
</Relationships>)";
}

std::string ExcelWriter::buildWorkbook() {
    return R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<workbook xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"
          xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships">
  <sheets>
    <sheet name="交易明細" sheetId="1" r:id="rId1"/>
    <sheet name="月份摘要" sheetId="2" r:id="rId2"/>
  </sheets>
</workbook>)";
}

std::string ExcelWriter::buildWorkbookRels() {
    return R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
  <Relationship Id="rId1"
    Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet"
    Target="worksheets/sheet1.xml"/>
  <Relationship Id="rId2"
    Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet"
    Target="worksheets/sheet2.xml"/>
  <Relationship Id="rId3"
    Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles"
    Target="styles.xml"/>
</Relationships>)";
}

std::string ExcelWriter::buildStyles() {
    return R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<styleSheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">
  <numFmts count="1">
    <numFmt numFmtId="164" formatCode="#,##0"/>
  </numFmts>
  <fonts count="2">
    <font><sz val="11"/><name val="Calibri"/></font>
    <font><b/><sz val="11"/><color rgb="FFFFFFFF"/><name val="Calibri"/></font>
  </fonts>
  <fills count="3">
    <fill><patternFill patternType="none"/></fill>
    <fill><patternFill patternType="gray125"/></fill>
    <fill><patternFill patternType="solid">
      <fgColor rgb="FF2563EB"/><bgColor indexed="64"/>
    </patternFill></fill>
  </fills>
  <borders count="1">
    <border><left/><right/><top/><bottom/><diagonal/></border>
  </borders>
  <cellStyleXfs count="1">
    <xf numFmtId="0" fontId="0" fillId="0" borderId="0"/>
  </cellStyleXfs>
  <cellXfs count="3">
    <xf numFmtId="0"   fontId="0" fillId="0" borderId="0" xfId="0"/>
    <xf numFmtId="0"   fontId="1" fillId="2" borderId="0" xfId="0" applyFont="1" applyFill="1"/>
    <xf numFmtId="164" fontId="0" fillId="0" borderId="0" xfId="0" applyNumberFormat="1"/>
  </cellXfs>
</styleSheet>)";
}

// style indices: 0=default, 1=header(bold/blue), 2=currency
static std::string strCell(int col, int row, const std::string& val, int style = 0) {
    std::string ref = (std::string(1, 'A' + col - 1)) + std::to_string(row);
    // For columns > 26 this is simplified but enough for our 6-column sheet
    std::string s = style > 0 ? " s=\"" + std::to_string(style) + "\"" : "";
    return "<c r=\"" + ref + "\" t=\"inlineStr\"" + s + "><is><t>" + val + "</t></is></c>";
}

static std::string numCell(int col, int row, double val) {
    std::string ref = (std::string(1, 'A' + col - 1)) + std::to_string(row);
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(0) << val;
    return "<c r=\"" + ref + "\" s=\"2\"><v>" + oss.str() + "</v></c>";
}

std::string ExcelWriter::buildSheet1(const std::vector<Transaction>& txns) {
    std::ostringstream ss;
    ss << R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">
  <sheetData>)";

    // Header row — 7 columns now.
    ss << "\n    <row r=\"1\">";
    const char* headers[] = {"日期","成員","類型","分類","子分類","金額","備註"};
    for (int c = 1; c <= 7; c++)
        ss << strCell(c, 1, headers[c-1], 1);
    ss << "</row>";

    int row = 2;
    for (auto& t : txns) {
        ss << "\n    <row r=\"" << row << "\">";
        ss << strCell(1, row, xmlEscape(t.date));
        ss << strCell(2, row, xmlEscape(t.member_name));
        ss << strCell(3, row, t.type == "income" ? "收入" : "支出");
        ss << strCell(4, row, xmlEscape(t.category_name));
        ss << strCell(5, row, xmlEscape(t.subcategory_name));
        ss << numCell(6, row, t.amount);
        ss << strCell(7, row, xmlEscape(t.note));
        ss << "</row>";
        row++;
    }

    ss << R"(
  </sheetData>
</worksheet>)";
    return ss.str();
}

std::string ExcelWriter::buildSheet2(const json& summary, const std::string& month) {
    double income  = summary.value("total_income",  0.0);
    double expense = summary.value("total_expense", 0.0);
    double surplus = summary.value("surplus",        0.0);

    std::ostringstream ss;
    ss << R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">
  <sheetData>)";

    // Title
    ss << "\n    <row r=\"1\">" << strCell(1, 1, month + " 月份摘要", 1) << "</row>";

    // Totals
    ss << "\n    <row r=\"3\">" << strCell(1,3,"總收入",1) << numCell(2,3,income)  << "</row>";
    ss << "\n    <row r=\"4\">" << strCell(1,4,"總支出",1) << numCell(2,4,expense) << "</row>";
    ss << "\n    <row r=\"5\">" << strCell(1,5,"月盈餘",1) << numCell(2,5,surplus) << "</row>";

    // Category breakdown header
    ss << "\n    <row r=\"7\">"
       << strCell(1,7,"分類",1) << strCell(2,7,"類型",1) << strCell(3,7,"金額",1)
       << "</row>";

    int row = 8;
    if (summary.contains("by_category")) {
        for (auto& item : summary["by_category"]) {
            std::string cat  = item.value("category", "");
            std::string type = item.value("type", "") == "income" ? "收入" : "支出";
            double amt       = item.value("amount", 0.0);
            ss << "\n    <row r=\"" << row << "\">"
               << strCell(1, row, xmlEscape(cat))
               << strCell(2, row, type)
               << numCell(3, row, amt)
               << "</row>";
            row++;
        }
    }

    // Member breakdown header
    row += 2;
    ss << "\n    <row r=\"" << row << "\">"
       << strCell(1,row,"成員",1) << strCell(2,row,"類型",1) << strCell(3,row,"金額",1)
       << "</row>";
    row++;
    if (summary.contains("by_member")) {
        for (auto& item : summary["by_member"]) {
            std::string member = item.value("member", "");
            std::string type   = item.value("type", "") == "income" ? "收入" : "支出";
            double amt         = item.value("amount", 0.0);
            ss << "\n    <row r=\"" << row << "\">"
               << strCell(1, row, xmlEscape(member))
               << strCell(2, row, type)
               << numCell(3, row, amt)
               << "</row>";
            row++;
        }
    }

    ss << R"(
  </sheetData>
</worksheet>)";
    return ss.str();
}

// ── Public entry point ────────────────────────────────────────────────────────

void ExcelWriter::exportToFile(
    const std::vector<Transaction>& transactions,
    const json& summary,
    const std::string& month,
    const std::string& outPath)
{
    mz_zip_archive zip;
    memset(&zip, 0, sizeof(zip));
    if (!mz_zip_writer_init_file(&zip, outPath.c_str(), 0))
        throw std::runtime_error("Cannot create xlsx file: " + outPath);

    zipAdd(&zip, "[Content_Types].xml",          buildContentTypes());
    zipAdd(&zip, "_rels/.rels",                  buildRels());
    zipAdd(&zip, "xl/workbook.xml",              buildWorkbook());
    zipAdd(&zip, "xl/_rels/workbook.xml.rels",   buildWorkbookRels());
    zipAdd(&zip, "xl/styles.xml",                buildStyles());
    zipAdd(&zip, "xl/worksheets/sheet1.xml",     buildSheet1(transactions));
    zipAdd(&zip, "xl/worksheets/sheet2.xml",     buildSheet2(summary, month));

    mz_zip_writer_finalize_archive(&zip);
    mz_zip_writer_end(&zip);
}
