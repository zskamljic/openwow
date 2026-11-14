#pragma once

// Loading DBCs from the client's archives: loadDbc() reads one table, Database keeps every table
// it has loaded so each DBC is read once per process and shared by everything that needs it.
//
//   db::Database db(fs);
//   auto maps = db.table<db::schema::Map>();            // std::expected<ref to DbcStore, error>
//   if (maps) if (auto row = maps->get().find(0)) ...
//
//   // several at once: all of them, or the first error
//   auto t = db.tables<db::schema::Light, db::schema::LightParams>();
//   if (!t) return std::unexpected(t.error());
//   const auto& [lights, params] = *t;

#include "ow/db/dbc_store.hpp"
#include "ow/vfs/filesystem.hpp"

#include <expected>
#include <format>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <tuple>
#include <typeindex>
#include <unordered_map>

namespace ow::db {

inline const char* toString(StoreError e) {
    switch (e) {
    case StoreError::ReadFailed: return "cannot be read";
    case StoreError::LoadFailed: return "is not a valid DBC";
    case StoreError::FieldCountMismatch: return "has an unexpected field count";
    case StoreError::RecordSizeMismatch: return "has an unexpected record size";
    }
    return "failed to load";
}

// Reads DBFilesClient\<Schema::kDbcFile> and checks it against the schema.
template <typename Schema> std::expected<DbcStore<Schema>, std::string> loadDbc(const vfs::FileSystem& fs) {
    auto bytes = fs.read(std::string("DBFilesClient\\") + Schema::kDbcFile);
    if (!bytes) {
        return std::unexpected(std::format("{} not found", Schema::kDbcFile));
    }
    DbcStore<Schema> store;
    if (auto r = store.load(std::move(*bytes)); !r) {
        return std::unexpected(std::format("{} {}", Schema::kDbcFile, toString(r.error())));
    }
    return store;
}

// Load-once cache of DBC tables. Thread-safe; tables are immutable once loaded and the references
// handed out stay valid for the Database's lifetime. A table that failed to load is remembered as
// failed (the archives don't change while we run).
class Database {
public:
    explicit Database(const vfs::FileSystem& fs) : m_fs(fs) {}
    ~Database() = default;
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    Database(Database&&) = delete;
    Database& operator=(Database&&) = delete;

    template <typename Schema>
    std::expected<std::reference_wrapper<const DbcStore<Schema>>, std::string> table() const {
        std::scoped_lock const lock(m_mutex);
        auto [it, inserted] = m_tables.try_emplace(std::type_index(typeid(Schema)));
        Entry& entry = it->second;
        if (inserted) {
            if (auto store = loadDbc<Schema>(m_fs)) {
                entry.table = std::make_unique<Table<Schema>>(std::move(*store));
            } else {
                entry.error = std::move(store.error());
            }
        }
        if (!entry.table) {
            return std::unexpected(entry.error);
        }
        return std::cref(static_cast<const Table<Schema>&>(*entry.table).store);
    }

    // Every table in `Schemas`, or the first error.
    template <typename... Schemas> std::expected<std::tuple<const DbcStore<Schemas>&...>, std::string> tables() const {
        std::string error;
        const auto get = [&]<typename S> -> const DbcStore<S>* {
            auto t = table<S>();
            if (!t) {
                if (error.empty()) {
                    error = std::move(t.error());
                }
                return nullptr;
            }
            return &t->get();
        };
        std::tuple<const DbcStore<Schemas>*...> found{get.template operator()<Schemas>()...};
        if (!error.empty()) {
            return std::unexpected(std::move(error));
        }
        return std::apply([](const auto*... p) { return std::tuple<const DbcStore<Schemas>&...>(*p...); }, found);
    }

private:
    struct TableBase {
        TableBase() = default;
        virtual ~TableBase() = default;
        TableBase(const TableBase&) = delete;
        TableBase& operator=(const TableBase&) = delete;
        TableBase(TableBase&&) = delete;
        TableBase& operator=(TableBase&&) = delete;
    };
    template <typename Schema> struct Table final : TableBase {
        explicit Table(DbcStore<Schema> s) : store(std::move(s)) {}
        DbcStore<Schema> store;
    };
    struct Entry {
        std::unique_ptr<TableBase> table; // null when loading failed
        std::string error;
    };

    const vfs::FileSystem& m_fs;
    mutable std::mutex m_mutex;
    mutable std::unordered_map<std::type_index, Entry> m_tables;
};

} // namespace ow::db
