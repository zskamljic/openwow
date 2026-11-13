#pragma once
/// @file dbc.hpp
/// Generic WDBC file reader with zero-copy record views.
///
/// The WDBC format (used in WoW 3.3.5a build 12340) is:
///   20-byte header: magic('WDBC'), recordCount, fieldCount, recordSize, stringBlockSize
///   recordCount × recordSize bytes of records
///   stringBlockSize bytes of zero-terminated strings
///
/// String fields are uint32_t offsets into the string block.
/// Localised strings use 16 locale offsets + 1 uint32_t flags mask = 17 fields.
///
/// Reference: https://wowdev.wiki/DBC

#include <cstdint>
#include <cstring>
#include <expected>
#include <span>
#include <string_view>
#include <vector>

namespace ow::db {

/// Locale indices for localised string fields (WotLK order).
/// Reference: https://wowdev.wiki/Localization
enum class Locale : std::uint8_t {
    EnUs = 0, // also enGB
    KoKr = 1,
    FrFr = 2,
    DeDe = 3,
    EnCn = 4, // also zhCN
    EnTw = 5, // also zhTW
    EsEs = 6,
    EsMx = 7,
    RuRu = 8,
    JaJp = 9,
    PtPt = 10, // also ptBR
    ItIt = 11,
    Unknown12 = 12,
    Unknown13 = 13,
    Unknown14 = 14,
    Unknown15 = 15,
    Count = 16,
};

/// Number of uint32 fields a localised string occupies: 16 locales + 1 flags.
inline constexpr std::size_t kLocStringFieldCount = 17;
/// Byte size of a localised string block within a record.
inline constexpr std::size_t kLocStringSize = kLocStringFieldCount * sizeof(std::uint32_t); // 68

/// Errors that can occur when loading a DBC file.
enum class DbcError : std::uint8_t {
    TooSmall,        ///< File is smaller than the 20-byte header.
    BadMagic,        ///< Magic bytes are not 'WDBC'.
    SizeMismatch,    ///< Total file size doesn't match header fields.
    BadStringOffset, ///< A string offset points outside the string block.
};

/// On-disk WDBC header layout.
struct DbcHeader {
    std::uint32_t magic; ///< 'WDBC' = 0x43424457
    std::uint32_t recordCount;
    std::uint32_t fieldCount;
    std::uint32_t recordSize; ///< Bytes per record.
    std::uint32_t stringBlockSize;
};
static_assert(sizeof(DbcHeader) == 20);

/// Zero-copy view of a single DBC record. All field access uses byte offsets.
class RecordView {
public:
    RecordView(std::span<const std::uint8_t> record, std::span<const char> stringBlock) noexcept
        : m_record(record), m_stringBlock(stringBlock) {}

    /// Read a uint32 field at the given byte offset within the record. An offset past the end reads
    /// nothing and gives 0: a wrong schema offset must not read past the record (the caller cannot
    /// tell a packed record from a wrong constant).
    [[nodiscard]] std::uint32_t getUInt32(std::size_t offset) const noexcept {
        std::uint32_t v = 0;
        if (offset > m_record.size() || m_record.size() - offset < sizeof(v)) {
            return v;
        }
        std::memcpy(&v, m_record.subspan(offset, sizeof(v)).data(), sizeof(v));
        return v;
    }

    /// Read a signed int32 field at the given byte offset (see getUInt32 for the bounds).
    [[nodiscard]] std::int32_t getInt32(std::size_t offset) const noexcept {
        std::int32_t v = 0;
        if (offset > m_record.size() || m_record.size() - offset < sizeof(v)) {
            return v;
        }
        std::memcpy(&v, m_record.subspan(offset, sizeof(v)).data(), sizeof(v));
        return v;
    }

    /// Read a float field at the given byte offset (see getUInt32 for the bounds).
    [[nodiscard]] float getFloat(std::size_t offset) const noexcept {
        float v = 0.0f;
        if (offset > m_record.size() || m_record.size() - offset < sizeof(v)) {
            return v;
        }
        std::memcpy(&v, m_record.subspan(offset, sizeof(v)).data(), sizeof(v));
        return v;
    }

    /// Read a uint8 field at the given byte offset (see getUInt32 for the bounds).
    [[nodiscard]] std::uint8_t getUInt8(std::size_t offset) const noexcept {
        return offset < m_record.size() ? m_record[offset] : 0;
    }

    /// Read a string field (offset into string block) at the given byte offset. The view stops at the
    /// string block's end as well as at its terminator: a block with no NUL after the offset must not
    /// send the caller scanning past the file.
    [[nodiscard]] std::string_view getString(std::size_t offset) const noexcept { return atString(getUInt32(offset)); }

    /// Read a localised string for the given locale at the given byte offset.
    /// The offset points to the first of the 17 uint32s (16 locales + flags).
    [[nodiscard]] std::string_view getLocString(std::size_t offset, Locale locale = Locale::EnUs) const noexcept {
        return atString(getUInt32(offset + static_cast<std::size_t>(locale) * 4));
    }

    /// Read the flags field of a localised string at the given byte offset.
    [[nodiscard]] std::uint32_t getLocStringFlags(std::size_t offset) const noexcept {
        return getUInt32(offset + (16UZ * 4));
    }

    /// Raw bytes of this record.
    [[nodiscard]] std::span<const std::uint8_t> raw() const noexcept { return m_record; }

    /// Size in bytes.
    [[nodiscard]] std::size_t size() const noexcept { return m_record.size(); }

private:
    // The string at `strOff` in the block, up to its terminator or the block's end, whichever comes
    // first. Empty when the offset is outside the block.
    [[nodiscard]] std::string_view atString(std::uint32_t strOff) const noexcept {
        if (strOff >= m_stringBlock.size()) {
            return {};
        }
        const auto tail = m_stringBlock.subspan(strOff);
        const std::string_view rest(tail.data(), tail.size());
        const auto nul = rest.find('\0');
        return nul == std::string_view::npos ? rest : rest.substr(0, nul);
    }

    std::span<const std::uint8_t> m_record;
    std::span<const char> m_stringBlock;
};

/// A loaded DBC file. Owns the backing data and provides indexed record access.
///
/// Usage:
///   auto data = vfs.read("DBFilesClient\\Map.dbc");
///   auto dbc = DbcFile::load(std::move(*data));
///   for (std::uint32_t i = 0; i < dbc->recordCount(); ++i) {
///       auto rec = dbc->record(i);
///       auto name = rec.getLocString(4, Locale::enUS);
///   }
class DbcFile {
public:
    /// Load a DBC from raw file bytes. The DbcFile takes ownership of the data.
    [[nodiscard]] static std::expected<DbcFile, DbcError> load(std::vector<std::uint8_t> data);

    /// Header accessors.
    [[nodiscard]] std::uint32_t recordCount() const noexcept { return m_header.recordCount; }
    [[nodiscard]] std::uint32_t fieldCount() const noexcept { return m_header.fieldCount; }
    [[nodiscard]] std::uint32_t recordSize() const noexcept { return m_header.recordSize; }
    [[nodiscard]] std::uint32_t stringBlockSize() const noexcept { return m_header.stringBlockSize; }

    /// Get a zero-copy view of record at index `i`. Index must be < recordCount().
    [[nodiscard]] RecordView record(std::uint32_t i) const noexcept;

    /// Raw string block.
    [[nodiscard]] std::span<const char> stringBlock() const noexcept;

    /// The underlying raw data.
    [[nodiscard]] std::span<const std::uint8_t> rawData() const noexcept { return m_data; }

private:
    DbcFile() = default;

    std::vector<std::uint8_t> m_data;
    DbcHeader m_header{};
    std::size_t m_recordsOffset = 0;
    std::size_t m_stringBlockOffset = 0;
};

} // namespace ow::db
