#include "dnt_export.hpp"

#include "dnt_util.hpp"
#include "dnt_view.hpp"

#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace dnt {

namespace {

inline void putU16(std::string& out, uint32_t v) {
    out.push_back(char(v & 0xFF));
    out.push_back(char((v >> 8) & 0xFF));
}

inline void putU32(std::string& out, uint32_t v) {
    out.push_back(char(v & 0xFF));
    out.push_back(char((v >> 8) & 0xFF));
    out.push_back(char((v >> 16) & 0xFF));
    out.push_back(char((v >> 24) & 0xFF));
}

/** Minimal ZIP writer: stored (method 0) entries with CRC32 - enough for a valid OOXML package. */
class ZipWriter {
public:
    void add(const std::string& name, std::string_view data) {
        Entry e;
        e.name = name;
        e.crc = crc32(reinterpret_cast<const uint8_t*>(data.data()), data.size());
        e.size = uint32_t(data.size());
        e.offset = uint32_t(out_.size());
        // Local file header
        putU32(out_, 0x04034b50u);
        putU16(out_, 20);    // version needed
        putU16(out_, 0x0800); // general purpose flags: UTF-8 names
        putU16(out_, 0);     // method: stored
        putU16(out_, 0);     // mod time
        putU16(out_, kDosDate);
        putU32(out_, e.crc);
        putU32(out_, e.size);
        putU32(out_, e.size);
        putU16(out_, uint32_t(name.size()));
        putU16(out_, 0); // extra length
        out_ += name;
        out_.append(data.data(), data.size());
        entries_.push_back(std::move(e));
    }

    std::string finish() {
        uint32_t cdOffset = uint32_t(out_.size());
        for (const Entry& e : entries_) {
            putU32(out_, 0x02014b50u);
            putU16(out_, 20); // version made by
            putU16(out_, 20); // version needed
            putU16(out_, 0x0800);
            putU16(out_, 0);
            putU16(out_, 0);
            putU16(out_, kDosDate);
            putU32(out_, e.crc);
            putU32(out_, e.size);
            putU32(out_, e.size);
            putU16(out_, uint32_t(e.name.size()));
            putU16(out_, 0); // extra
            putU16(out_, 0); // comment
            putU16(out_, 0); // disk start
            putU16(out_, 0); // internal attrs
            putU32(out_, 0); // external attrs
            putU32(out_, e.offset);
            out_ += e.name;
        }
        uint32_t cdSize = uint32_t(out_.size()) - cdOffset;
        putU32(out_, 0x06054b50u);
        putU16(out_, 0);
        putU16(out_, 0);
        putU16(out_, uint32_t(entries_.size()));
        putU16(out_, uint32_t(entries_.size()));
        putU32(out_, cdSize);
        putU32(out_, cdOffset);
        putU16(out_, 0); // comment length
        return std::move(out_);
    }

private:
    struct Entry {
        std::string name;
        uint32_t crc = 0;
        uint32_t size = 0;
        uint32_t offset = 0;
    };
    static constexpr uint16_t kDosDate = uint16_t(((2026 - 1980) << 9) | (1 << 5) | 1); // 2026-01-01
    std::string out_;
    std::vector<Entry> entries_;
};

std::string cleanHeaderName(std::string_view name) { return DntView::cleanHeader(name); }

/** XML text content: escapes &, <, >, \r and drops characters that are illegal in XML 1.0. */
std::string xmlText(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '\r': out += "&#13;"; break;
            default:
                if (c < 0x20 && c != '\t' && c != '\n') break; // drop illegal control chars
                out.push_back(char(c));
        }
    }
    return out;
}

/** XML attribute value: like xmlText plus quote / whitespace normalisation characters. */
std::string xmlAttr(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\r': out += "&#13;"; break;
            case '\n': out += "&#10;"; break;
            case '\t': out += "&#9;"; break;
            default:
                if (c < 0x20) break;
                out.push_back(char(c));
        }
    }
    return out;
}

std::string truncateUtf8(std::string_view s, size_t maxBytes) {
    if (s.size() <= maxBytes) return std::string(s);
    size_t n = maxBytes;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) --n;
    return std::string(s.substr(0, n));
}

std::string xlsxNumberText(long long v) { return std::to_string(v); }

std::string xlsxNumberText(double v) {
    if (std::isfinite(v) && v == std::rint(v) && std::fabs(v) < 1e15) return std::to_string((long long)v);
    char buf[64];
    auto res = std::to_chars(buf, buf + sizeof(buf), v);
    if (res.ec == std::errc()) return std::string(buf, res.ptr);
    std::snprintf(buf, sizeof(buf), "%.17g", v);
    return buf;
}

void xlsxInline(std::string& out, const std::string& ref, const char* style, std::string_view text) {
    out += "<c r=\"";
    out += ref;
    out += '"';
    if (style) {
        out += " s=\"";
        out += style;
        out += '"';
    }
    out += " t=\"inlineStr\"><is><t xml:space=\"preserve\">";
    out += xmlText(text);
    out += "</t></is></c>";
}

void xlsxNumber(std::string& out, const std::string& ref, std::string_view value) {
    out += "<c r=\"";
    out += ref;
    out += "\"><v>";
    out += value;
    out += "</v></c>";
}

std::string xmlSafeSheetName(std::string_view s) {
    if (s.empty()) return "Sheet1";
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '\\':
            case '/':
            case '?':
            case '*':
            case '[':
            case ']':
            case ':': out.push_back('_'); break;
            default: out.push_back(c);
        }
    }
    if (out.size() > 31) {
        size_t n = 31;
        while (n > 0 && ((unsigned char)out[n] & 0xC0) == 0x80) --n;
        out.resize(n);
    }
    return out;
}

} // namespace

std::string exportBaseName(std::string_view fileName) {
    size_t slash = fileName.find_last_of("\\/");
    std::string_view base = slash == std::string_view::npos ? fileName : fileName.substr(slash + 1);
    std::string s(base);
    if (util::endsWith(util::asciiLower(s), ".dnt")) s.resize(s.size() - 4);
    return s.empty() ? "table" : s;
}

std::string csvEscapeCell(std::string_view s) {
    if (s.empty()) return {};
    bool quote = false;
    for (char ch : s) {
        if (ch == ',' || ch == '"' || ch == '\n' || ch == '\r') {
            quote = true;
            break;
        }
    }
    if (!quote) return std::string(s);
    std::string out;
    out.reserve(s.size() + 8);
    out.push_back('"');
    for (char ch : s) {
        if (ch == '"') out += "\"\"";
        else out.push_back(ch);
    }
    out.push_back('"');
    return out;
}

std::string exportCsv(const DntTable& t, const DntView* view, const std::vector<uint32_t>* rows) {
    const size_t ncols = t.fieldCount();
    const size_t nrows = rows ? rows->size() : t.rowCount();
    std::string out;
    out.reserve(64 + ncols * 16 + nrows * (ncols * 8 + 8));
    out += "\xEF\xBB\xBF"; // UTF-8 BOM
    out += "id";
    for (size_t c = 0; c < ncols; ++c) {
        out.push_back(',');
        out += csvEscapeCell(cleanHeaderName(t.column(c).name));
    }
    out += "\r\n";
    for (size_t i = 0; i < nrows; ++i) {
        uint32_t r = rows ? (*rows)[i] : uint32_t(i);
        out += std::to_string(t.rowId(r));
        for (size_t c = 0; c < ncols; ++c) {
            out.push_back(',');
            std::string cell = view ? view->displayText(r, c) : t.format(r, c);
            out += csvEscapeCell(cell);
        }
        out += "\r\n";
    }
    return out;
}

std::string exportXlsx(const DntTable& t, const DntView* view, const std::vector<uint32_t>* rows, std::string_view tableName) {
    const size_t ncols = t.fieldCount();
    const size_t nrows = rows ? rows->size() : t.rowCount();

    static const char* const kContentTypes =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
        "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
        "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>"
        "</Types>";
    static const char* const kRootRels =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
        "</Relationships>";
    static const char* const kWorkbookRels =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
        "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
        "</Relationships>";
    static const char* const kStyles =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<fonts count=\"2\"><font><sz val=\"11\"/><name val=\"Calibri\"/></font>"
        "<font><b/><sz val=\"11\"/><name val=\"Calibri\"/></font></fonts>"
        "<fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill></fills>"
        "<borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
        "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>"
        "<cellXfs count=\"2\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>"
        "<xf numFmtId=\"0\" fontId=\"1\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyFont=\"1\"/></cellXfs>"
        "</styleSheet>";

    std::string workbook = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                           "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
                           "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
                           "<sheets><sheet name=\"";
    workbook += xmlAttr(xmlSafeSheetName(tableName));
    workbook += "\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>";

    std::string sheet;
    sheet.reserve(256 + nrows * (ncols + 1) * 24);
    sheet += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
             "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetData>";
    // header row (bold)
    sheet += "<row r=\"1\">";
    xlsxInline(sheet, xlsxColumnRef(0, 1), "1", "id");
    for (size_t c = 0; c < ncols; ++c) xlsxInline(sheet, xlsxColumnRef(int(c) + 1, 1), "1", cleanHeaderName(t.column(c).name));
    sheet += "</row>";
    for (size_t i = 0; i < nrows; ++i) {
        uint32_t r = rows ? (*rows)[i] : uint32_t(i);
        int rowNum = int(i) + 2;
        sheet += "<row r=\"";
        sheet += std::to_string(rowNum);
        sheet += "\">";
        xlsxNumber(sheet, xlsxColumnRef(0, rowNum), std::to_string(t.rowId(r)));
        for (size_t c = 0; c < ncols; ++c) {
            uint8_t type = t.columnType(c);
            std::string ref = xlsxColumnRef(int(c) + 1, rowNum);
            bool rawNumeric = type != TYPE_STRING && (view ? view->isRawNumericCell(r, c) : true);
            if (rawNumeric) {
                if (DntView::isFloatType(type)) xlsxNumber(sheet, ref, xlsxNumberText(t.getDouble(r, c)));
                else xlsxNumber(sheet, ref, xlsxNumberText(t.getLong(r, c)));
            } else {
                std::string v = view ? view->displayText(r, c) : t.format(r, c);
                if (!v.empty()) xlsxInline(sheet, ref, "0", truncateUtf8(v, 32000));
            }
        }
        sheet += "</row>";
    }
    sheet += "</sheetData></worksheet>";

    ZipWriter zip;
    zip.add("[Content_Types].xml", kContentTypes);
    zip.add("_rels/.rels", kRootRels);
    zip.add("xl/workbook.xml", workbook);
    zip.add("xl/_rels/workbook.xml.rels", kWorkbookRels);
    zip.add("xl/styles.xml", kStyles);
    zip.add("xl/worksheets/sheet1.xml", sheet);
    return zip.finish();
}

std::string exportXml(const DntTable& t, const std::vector<uint32_t>* rows, std::string_view tableName) {
    const size_t ncols = t.fieldCount();
    const size_t nrows = rows ? rows->size() : t.rowCount();
    std::string out;
    out.reserve(256 + ncols * 40 + nrows * (ncols * 12 + 16));
    out += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    out += "<dnt name=\"";
    out += xmlAttr(tableName);
    out += "\" layout=\"";
    out += t.isExt() ? "ext" : "dnt";
    out += "\" version=\"";
    out += std::to_string(t.version());
    out += "\" columns=\"";
    out += std::to_string(ncols);
    out += "\" rows=\"";
    out += std::to_string(nrows);
    out += "\">\n<columns>\n";
    for (size_t c = 0; c < ncols; ++c) {
        out += "<column name=\"";
        out += xmlAttr(t.column(c).name);
        out += "\" type=\"";
        out += t.column(c).typeName();
        out += "\"/>\n";
    }
    out += "</columns>\n<rows>\n";
    for (size_t i = 0; i < nrows; ++i) {
        uint32_t r = rows ? (*rows)[i] : uint32_t(i);
        out += "<row id=\"";
        out += std::to_string(t.rowId(r));
        out += "\">";
        for (size_t c = 0; c < ncols; ++c) {
            std::string v = t.format(r, c);
            if (v.empty()) continue;
            out += "<v>";
            out += xmlText(v);
            out += "</v>";
        }
        out += "</row>\n";
    }
    out += "</rows>\n</dnt>";
    return out;
}

std::string exportDnt(ExportFormat format, const DntTable& table, const DntView* view, const std::vector<uint32_t>* rows,
                      std::string_view tableName) {
    switch (format) {
        case ExportFormat::Csv: return exportCsv(table, view, rows);
        case ExportFormat::Xlsx: return exportXlsx(table, view, rows, tableName.empty() ? "table" : tableName);
        case ExportFormat::Xml: return exportXml(table, rows, tableName.empty() ? "table" : tableName);
    }
    return {};
}

bool writeFileBytes(const std::string& path, std::string_view bytes) {
    std::ofstream out((std::filesystem::path(path)), std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(bytes.data(), std::streamsize(bytes.size()));
    return bool(out);
}

std::string xmlEscape(std::string_view s, bool attribute) { return attribute ? xmlAttr(s) : xmlText(s); }

uint32_t crc32(const uint8_t* data, size_t len, uint32_t seed) {
    static const auto table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[i] = c;
        }
        return t;
    }();
    uint32_t crc = ~seed;
    for (size_t i = 0; i < len; ++i) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

std::string xlsxColumnRef(int col, int row) {
    char buf[16];
    int n = 0;
    int c = col;
    while (c >= 0 && n < 8) {
        buf[n++] = char('A' + (c % 26));
        c = c / 26 - 1;
    }
    std::string out;
    out.reserve(size_t(n) + 8);
    for (int i = n - 1; i >= 0; --i) out.push_back(buf[i]);
    out += std::to_string(row);
    return out;
}

} // namespace dnt
