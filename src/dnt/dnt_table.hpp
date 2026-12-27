// Lazy Dragon Nest data table (.dnt v0 + legacy .ext) parser.
//
// Layout (little-endian):
//   .dnt: int16 Version, int16 ReversionLen (bytes to skip), int16 FieldCount, int32 DataCount
//         FieldCount x { uint16 nameLen, name[nameLen] (UTF-8), uint8 type }
//         DataCount x { int32 ItemID, fields... }
//         trailer: 0x05 "THEND"
//   .ext: int32 Version, int32 FieldCount, int32 DataCount
//         FieldCount x { char name[64] (NUL padded), int32 type }
//         same rows, same trailer
//   fields: STRING(1) = uint16 len + bytes; BOOL(2)/INT(3)/PER(4)/FLOAT(5) = 4 bytes; INT64(6) = 8 bytes
//           (PER/FLOAT are IEEE-754 float32; BOOL/INT are int32; type 6 is x64-client only)
//
// Rows are stored as offsets into the owned byte buffer; cells are decoded on demand, so huge
// tables (enchanttable 46 MB / 207k rows, maptable 491 columns) open quickly.
#pragma once

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dnt {

enum ColumnType : uint8_t {
    TYPE_NA = 0,
    TYPE_STRING = 1,
    TYPE_BOOL = 2,
    TYPE_INT = 3,
    TYPE_PER = 4,   // percentage, stored as float32
    TYPE_FLOAT = 5, // float32
    TYPE_INT64 = 6, // 8-byte little-endian signed int (x64 client)
};

struct Column {
    std::string name;
    uint8_t type = TYPE_NA;

    bool isString() const { return type == TYPE_STRING; }
    bool isFloat() const { return type == TYPE_PER || type == TYPE_FLOAT; }
    std::string_view typeName() const {
        switch (type) {
            case TYPE_STRING: return "STRING";
            case TYPE_BOOL: return "BOOL";
            case TYPE_INT: return "INT";
            case TYPE_PER: return "PER";
            case TYPE_FLOAT: return "FLOAT";
            case TYPE_INT64: return "INT64";
            case TYPE_NA: return "NA";
            default: return "UNKNOWN";
        }
    }
};

class DntFormatException : public std::runtime_error {
public:
    explicit DntFormatException(const std::string& msg) : std::runtime_error(msg) {}
};

class DntTable {
public:
    static constexpr size_t TRAILER_LEN = 6;

    DntTable() = default;
    DntTable(DntTable&&) noexcept = default;
    DntTable& operator=(DntTable&&) noexcept = default;
    DntTable(const DntTable&) = delete;
    DntTable& operator=(const DntTable&) = delete;

    /** Parse from an owned buffer (no extra copy). Throws DntFormatException. */
    static DntTable parse(std::vector<uint8_t> bytes, std::optional<bool> extHint = std::nullopt);
    /** Parse from a borrowed buffer (copies the bytes once). Throws DntFormatException. */
    static DntTable parse(const uint8_t* data, size_t len, std::optional<bool> extHint = std::nullopt);

    bool isExt() const { return ext_; }
    int version() const { return version_; }
    int reversionLen() const { return reversionLen_; }
    size_t fieldCount() const { return columns_.size(); }
    size_t rowCount() const { return rowIds_.size(); }
    bool hasTrailer() const { return trailerOk_; }
    uint64_t rowsEnd() const { return rowsEnd_; }
    size_t byteSize() const { return data_.size(); }
    const std::vector<uint8_t>& bytes() const { return data_; }

    const std::vector<Column>& columns() const { return columns_; }
    const Column& column(size_t col) const { return columns_[col]; }
    uint8_t columnType(size_t col) const { return types_[col]; }

    /** Case-insensitive column lookup (tolerates a missing/extra leading underscore); -1 if absent. */
    int columnIndex(std::string_view name) const;

    /** Row key (ItemID) of row index (0-based); rows are not re-sorted. */
    int32_t rowId(size_t row) const { return rowIds_[row]; }
    uint32_t rowOffset(size_t row) const { return rowOffsets_[row]; }
    /** Index of the row whose ItemID equals rowId, or -1 (binary search; O(log n) after parse). */
    int indexOfRowId(int32_t rowId) const;
    bool isRowIdSorted() const { return rowIdSorted_; }

    /** True when both tables have the same FieldCount and identical column names/types. */
    bool sameSchema(const DntTable& other) const;

    /** Raw STRING bytes (view into the owned buffer); empty view for non-string columns. */
    const uint8_t* rawStringData(size_t row, size_t col, size_t* lenOut) const;
    /** STRING cell decoded as UTF-8, falling back to CP949/EUC-KR for legacy Korean text. */
    std::string getString(size_t row, size_t col) const;
    /** Raw integer value: INT64 as 64-bit, every other non-string type as raw int32 (float = its bit pattern). */
    long long getLong(size_t row, size_t col) const;
    double getDouble(size_t row, size_t col) const;
    /** Display formatting: strings as-is, ints decimal, bool true/false, floats integral or %.6g. */
    std::string format(size_t row, size_t col) const;
    /** True when the cell's text contains needleLower (which must already be lower-case). */
    bool cellContains(size_t row, size_t col, std::string_view needleLower) const;

    static std::string decodeString(const uint8_t* p, size_t len);

private:
    static DntTable parseDnt(std::vector<uint8_t>& d);
    static DntTable parseExt(std::vector<uint8_t>& d);
    static DntTable parseImpl(std::vector<uint8_t>& d, bool ext);
    size_t cellOffset(size_t row, size_t col) const;

    std::vector<uint8_t> data_;
    bool ext_ = false;
    int version_ = 0;
    int reversionLen_ = 0;
    std::vector<Column> columns_;
    std::vector<uint8_t> types_;
    std::unordered_map<std::string, int> columnIndex_;
    std::vector<int32_t> rowIds_;
    std::vector<uint32_t> rowOffsets_;
    uint64_t rowsEnd_ = 0;
    bool trailerOk_ = false;
    bool rowIdSorted_ = true;
    std::vector<uint32_t> rowOrder_; // only built when row ids are not ascending
};

} // namespace dnt
