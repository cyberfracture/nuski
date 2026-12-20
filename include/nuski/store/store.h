// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/event_loop.h>
#include <nuski/core/json.h>
#include <nuski/core/reactive.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nuski::store {

// Pass the previous result to continue a checksum over disjoint buffers.
std::uint32_t crc32c(std::string_view bytes, std::uint32_t previous = 0) noexcept;

struct StoreEntry {
    std::string key;
    std::string value;
    bool json = false;
    bool operator==(const StoreEntry&) const = default;
};

using Entries = std::vector<StoreEntry>;
using Documents = core::JsonValue::Object;

class Snapshot {
public:
    using Index = std::map<std::string, StoreEntry, std::less<>>;
    std::optional<std::string> get(std::string_view key) const;
    std::optional<core::JsonValue> getJson(std::string_view key) const;
    Entries prefix(std::string_view keyPrefix) const;
    Documents jsonPrefix(std::string_view keyPrefix) const;

private:
    friend class Store;
    explicit Snapshot(std::shared_ptr<const Index> data) : data_(std::move(data)) {}
    std::shared_ptr<const Index> data_;
};

// A detached write batch. Later operations on the same key win.
class Transaction {
public:
    Transaction& put(std::string key, std::string bytes);
    Transaction& putJson(std::string key, const core::JsonValue& document);
    Transaction& erase(std::string key);

private:
    friend class Store;
    std::map<std::string, std::optional<StoreEntry>, std::less<>> changes_;
};

// The parent directory must exist. Open, recovery and I/O failures throw.
// After an ambiguous durability failure, reopen before writing again.
class Store {
public:
    explicit Store(std::filesystem::path wal);
    ~Store();
    Snapshot snapshot() const;
    void commit(const Transaction& batch);
    void checkpoint();

    // Subscribe and read on the loop thread. Dropping the handle stops updates.
    template<class T> using Query = std::shared_ptr<const Observable<T>>;
    Query<Entries> watchPrefix(std::string prefix, EventLoop& loop);
    Query<Documents> watchJsonPrefix(std::string prefix, EventLoop& loop);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace nuski::store
