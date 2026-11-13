/// @file dbc.cpp
/// WDBC file loading implementation.

#include "ow/db/dbc.hpp"

#include "ow/core/bytes.hpp"

#include <cstring>

namespace ow::db {

static constexpr std::uint32_t kWdbcMagic = 0x43424457; // 'WDBC' little-endian

std::expected<DbcFile, DbcError> DbcFile::load(std::vector<std::uint8_t> data) {
    if (data.size() < sizeof(DbcHeader)) {
        return std::unexpected(DbcError::TooSmall);
    }

    DbcHeader hdr{};
    std::memcpy(&hdr, std::span(data).first(sizeof(hdr)).data(), sizeof(hdr));

    if (hdr.magic != kWdbcMagic) {
        return std::unexpected(DbcError::BadMagic);
    }

    const std::size_t expectedSize =
        sizeof(DbcHeader) + static_cast<std::size_t>(hdr.recordCount) * hdr.recordSize + hdr.stringBlockSize;

    if (data.size() != expectedSize) {
        return std::unexpected(DbcError::SizeMismatch);
    }

    DbcFile file;
    file.m_header = hdr;
    file.m_recordsOffset = sizeof(DbcHeader);
    file.m_stringBlockOffset = sizeof(DbcHeader) + static_cast<std::size_t>(hdr.recordCount) * hdr.recordSize;
    file.m_data = std::move(data);
    return file;
}

RecordView DbcFile::record(std::uint32_t i) const noexcept {
    const auto off = m_recordsOffset + static_cast<std::size_t>(i) * m_header.recordSize;
    return {std::span<const std::uint8_t>(m_data).subspan(off, m_header.recordSize), stringBlock()};
}

std::span<const char> DbcFile::stringBlock() const noexcept {
    const auto text = core::asChars(std::span(m_data).subspan(m_stringBlockOffset, m_header.stringBlockSize));
    return {text.data(), text.size()};
}

} // namespace ow::db
