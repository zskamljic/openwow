#pragma once
/// @file dbc_store.hpp
/// Typed, ID-indexed DBC store.
///
/// DbcStore<Schema> loads a DBC file and provides O(1) lookup by the first column (ID).
/// The Schema type defines the DBC name and field count for validation.
///
/// Load tables through db::loadDbc / db::Database (ow/db/database.hpp), which read them from the
/// archives; load(bytes) is the low-level entry point. Usage:
///   if (auto maps = db.table<schema::Map>())
///       if (auto rec = maps->get().find(0)) auto dir = rec->getString(schema::Map::kDirectory);

#include "ow/db/dbc.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ow::db {

/// Error type for store loading.
enum class StoreError : std::uint8_t {
    ReadFailed,         ///< Could not read the file from VFS.
    LoadFailed,         ///< DbcFile::load failed.
    FieldCountMismatch, ///< Header field_count doesn't match schema.
    RecordSizeMismatch, ///< Header record_size doesn't match schema.
};

/// A typed DBC store that owns a DbcFile and indexes records by their first
/// uint32 column (the ID). The Schema template parameter must provide:
///   - static constexpr const char* kName: the DBC filename (for diagnostics)
///   - static constexpr uint32_t kFieldCount: expected field count
///   - static constexpr uint32_t kRecordSize: expected record size in bytes
///
/// If kFieldCount or kRecordSize is 0, the corresponding check is skipped
/// (useful when the schema is not yet fully verified).
template <typename Schema> class DbcStore {
public:
    DbcStore() = default;

    /// Load the DBC from raw file data.
    [[nodiscard]] std::expected<void, StoreError> load(std::vector<std::uint8_t> data) {
        auto result = DbcFile::load(std::move(data));
        if (!result) {
            return std::unexpected(StoreError::LoadFailed);
        }

        auto& file = *result;

        // Validate field count if the schema specifies one.
        if constexpr (Schema::kFieldCount != 0) {
            if (file.fieldCount() != Schema::kFieldCount) {
                return std::unexpected(StoreError::FieldCountMismatch);
            }
        }

        // Validate record size if the schema specifies one.
        if constexpr (Schema::kRecordSize != 0) {
            if (file.recordSize() != Schema::kRecordSize) {
                return std::unexpected(StoreError::RecordSizeMismatch);
            }
        }

        m_file = std::move(file);

        // Build the ID index. The ID is always the first uint32 field.
        m_index.clear();
        m_index.reserve(m_file->recordCount());
        for (std::uint32_t i = 0; i < m_file->recordCount(); ++i) {
            auto const rec = m_file->record(i);
            const auto id = rec.getUInt32(0);
            m_index.emplace(id, i);
        }

        return {};
    }

    /// Look up a record by ID. Returns nullptr if not found.
    [[nodiscard]] std::optional<RecordView> find(std::uint32_t id) const noexcept {
        if (!m_file) {
            return std::nullopt;
        }
        auto const it = m_index.find(id);
        if (it == m_index.end()) {
            return std::nullopt;
        }
        return m_file->record(it->second);
    }

    /// Number of records in the store.
    [[nodiscard]] std::uint32_t size() const noexcept { return m_file ? m_file->recordCount() : 0; }

    /// Whether the store has been loaded.
    [[nodiscard]] bool loaded() const noexcept { return m_file.has_value(); }

    /// Get the underlying file (for iteration).
    [[nodiscard]] const DbcFile* file() const noexcept { return m_file ? &*m_file : nullptr; }

    /// Iterator support: iterate over all records.
    class Iterator {
    public:
        Iterator(const DbcFile* file, std::uint32_t index) : m_file(file), m_index(index) {}

        RecordView operator*() const { return m_file->record(m_index); }
        Iterator& operator++() {
            ++m_index;
            return *this;
        }
        bool operator!=(const Iterator& other) const { return m_index != other.m_index; }

    private:
        const DbcFile* m_file;
        std::uint32_t m_index;
    };

    [[nodiscard]] Iterator begin() const { return Iterator(m_file ? &*m_file : nullptr, 0); }
    [[nodiscard]] Iterator end() const { return Iterator(m_file ? &*m_file : nullptr, size()); }

private:
    std::optional<DbcFile> m_file;
    std::unordered_map<std::uint32_t, std::uint32_t> m_index; // ID → record index
};

} // namespace ow::db
