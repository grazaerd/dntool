// DNT exporters: CSV (UTF-8 BOM, RFC 4180), XLSX (minimal valid OOXML zip, stored entries with
// CRC32) and XML (raw values, same schema as DntViewer.writeXml in the viewer).
#pragma once

#include "dnt_table.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dnt {

class DntView;

enum class ExportFormat { Csv, Xlsx, Xml };

/** Lower-case base name used for exports: file name without directory and ".dnt"/".ext" suffix. */
std::string exportBaseName(std::string_view fileName);

/**
 * rows: optional list of row indices to export (nullptr = all rows in order).
 * view: supplies displayText()/text modes (CSV + XLSX). When null, raw format() values are used.
 *       XML always writes raw values.
 */
std::string exportCsv(const DntTable& table, const DntView* view, const std::vector<uint32_t>* rows = nullptr);
std::string exportXlsx(const DntTable& table, const DntView* view, const std::vector<uint32_t>* rows = nullptr,
                       std::string_view tableName = "table");
std::string exportXml(const DntTable& table, const std::vector<uint32_t>* rows = nullptr, std::string_view tableName = "table");

/** Dispatches to the writer above. */
std::string exportDnt(ExportFormat format, const DntTable& table, const DntView* view, const std::vector<uint32_t>* rows,
                      std::string_view tableName);

bool writeFileBytes(const std::string& path, std::string_view bytes);

// Lower-level helpers (also used by tests).
std::string csvEscapeCell(std::string_view s);
std::string xmlEscape(std::string_view s, bool attribute);
uint32_t crc32(const uint8_t* data, size_t len, uint32_t seed = 0);
std::string xlsxColumnRef(int col, int row);

} // namespace dnt
