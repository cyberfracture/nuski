#include <nuski/store/store.h>
#include <nuski/core/file_lock.h>
#include <nuski/core/fs.h>

#include <cstdio>
#include <fstream>
#include <limits>
#include <mutex>
#include <stdexcept>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace nuski::store {
namespace {

using Index = Snapshot::Index;
using Path = std::filesystem::path;
using View = std::string_view;
using U32 = std::uint32_t;
using U64 = std::uint64_t;

enum Record : unsigned { Put = 1, Json, Delete, Commit };
constexpr std::size_t headerSize = 32;

void check(bool ok, const char* message = "Corrupt store WAL") {
    if (!ok) throw std::runtime_error(message);
}

void append(std::string& out, U64 value, unsigned size = 4) {
    for (unsigned i = 0; i < size; ++i) {
        out.push_back(static_cast<char>(value & 255));
        value >>= 8;
    }
}

U64 number(View bytes, std::size_t offset, unsigned size = 4) {
    U64 value = 0;
    for (unsigned i = 0; i < size; ++i)
        value |= U64(static_cast<unsigned char>(bytes[offset + i])) << (8 * i);
    return value;
}

// The first 28 bytes cover length, type, version, generation, txId and sequence.
// The final word checks those bytes and the entire payload.
U32 checksum(View header, View payload) {
    return crc32c(payload, crc32c(header.substr(0, 28)));
}

struct Encoder {
    U64 generation;
    U64 id;
    U32 sequence = 0;
    std::string bytes;

    void frame(Record type, std::string payload) {
        check(payload.size() <= UINT32_MAX - 4, "Store record too large");
        U32 length = static_cast<U32>(payload.size() + 4);
        std::string header;
        append(header, length);
        append(header, type, 2);
        append(header, 1, 2);
        append(header, generation, 8);
        append(header, id, 8);
        append(header, sequence);
        // A length bit flip must never disguise interior damage as a short tail.
        std::string body;
        append(body, ~length);
        body += payload;
        append(header, checksum(header, body));
        bytes += header;
        bytes += body;
    }

    void change(View key, const StoreEntry* entry) {
        check(key.size() <= UINT32_MAX && sequence < UINT32_MAX, "Store batch too large");
        std::string payload;
        append(payload, key.size());
        payload += key;
        if (entry) payload += entry->value;
        frame(!entry ? Delete : entry->json ? Json : Put, std::move(payload));
        ++sequence;
    }

    void finish() {
        std::string payload;
        append(payload, sequence);
        append(payload, crc32c(bytes));
        frame(Commit, std::move(payload));
    }
};

void decodeChange(Transaction& tx, U64 type, View data) {
    auto size = number(data, 0);
    check(size <= data.size() - 4);
    std::string key(data.substr(4, size));
    auto value = data.substr(4 + size);
    if (type == Delete) {
        check(value.empty());
        tx.erase(std::move(key));
    } else if (type == Json) {
        auto doc = core::JsonValue::parse(value);
        check(doc.has_value());
        tx.putJson(std::move(key), *doc);
    } else {
        check(type == Put);
        tx.put(std::move(key), std::string(value));
    }
}

struct Recovery {
    U64 generation = 1;
    U64 id = 1;
    U32 sequence = 0;
    std::size_t committed = 0;
    Transaction pending;

    void validate(View frame) {
        if (id == 1 && sequence == 0) generation = number(frame, 8, 8);
        check(generation && generation == number(frame, 8, 8));
        check(number(frame, 6, 2) == 1 && number(frame, 16, 8) == id);
        check(number(frame, 24) == sequence);
        check(number(frame, 28) == checksum(frame, frame.substr(headerSize)));
    }

    template<class Apply>
    void replay(View wal, Apply apply) {
        std::size_t pos = 0;
        while (wal.size() - pos >= headerSize + 4) {
            auto tail = wal.substr(pos);
            auto size = static_cast<U32>(number(tail, 0));
            check(size >= 8 && number(tail, headerSize) == ~size);
            if (size > tail.size() - headerSize) break;
            auto frame = tail.substr(0, headerSize + size);
            validate(frame);
            if (record(frame, wal.substr(committed, pos - committed))) {
                apply(pending);
                pending = {};
                committed = pos + frame.size();
                ++id;
                sequence = 0;
            }
            pos += frame.size();
        }
        check(generation == 1 || committed != 0, "Incomplete checkpoint");
    }

    bool record(View frame, View previous) {
        auto type = number(frame, 4, 2);
        auto payload = frame.substr(headerSize + 4);
        if (type == Commit) {
            check(payload.size() == 8 && number(payload, 0) == sequence);
            check(number(payload, 4) == crc32c(previous));
            return true;
        }
        check(sequence < UINT32_MAX);
        decodeChange(pending, type, payload);
        ++sequence;
        return false;
    }
};

std::string readWal(const Path& path) {
    if (!std::filesystem::exists(path))
        check(core::AtomicFile::write(path, {}, nullptr, true), "Cannot create WAL");
    const auto size = std::filesystem::file_size(path);
    check(size <= static_cast<U64>(std::numeric_limits<std::streamsize>::max()), "WAL too large");
    std::string data(size, '\0');
    std::ifstream in(path, std::ios::binary);
    check(bool(in.read(data.data(), static_cast<std::streamsize>(size))), "Cannot read WAL");
    return data;
}

void durableAppend(const Path& path, View bytes) {
#ifdef _WIN32
    auto file = _wfopen(path.c_str(), L"r+b");
#else
    auto file = std::fopen(path.c_str(), "r+b");
#endif
    check(file, "Cannot open WAL for append");
    std::unique_ptr<std::FILE, int (*)(std::FILE*)> close(file, std::fclose);
    check(std::fseek(file, 0, SEEK_END) == 0, "Cannot seek WAL");
    check(std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size(), "WAL write failed");
    check(std::fflush(file) == 0, "WAL flush failed");
#ifdef _WIN32
    auto handle = reinterpret_cast<void*>(_get_osfhandle(_fileno(file)));
#else
    auto handle = fileno(file);
#endif
    check(core::syncFileDurable(handle), "WAL sync failed");
    check(std::fclose(close.release()) == 0, "WAL close failed");
}

struct Watch {
    std::string prefix;
    EventLoop* identity;
    EventLoop::Poster poster;
    std::weak_ptr<void> lifetime;
    std::function<void(const Snapshot&)> refresh;
};

void deliver(std::vector<Watch> group, Snapshot snapshot) {
    auto poster = group.front().poster;
    poster.post([group = std::move(group), snapshot] {
        ReactiveBatch batch;
        for (const auto& watch : group) watch.refresh(snapshot);
    });
}

} // namespace

std::optional<std::string> Snapshot::get(View key) const {
    auto it = data_->find(key);
    if (it == data_->end()) return {};
    return it->second.value;
}

std::optional<core::JsonValue> Snapshot::getJson(View key) const {
    auto it = data_->find(key);
    if (it == data_->end() || !it->second.json) return {};
    return core::JsonValue::parse(it->second.value);
}

Entries Snapshot::prefix(View prefix) const {
    Entries result;
    for (auto it = data_->lower_bound(prefix); it != data_->end(); ++it) {
        if (!it->first.starts_with(prefix)) break;
        result.push_back(it->second);
    }
    return result;
}

Documents Snapshot::jsonPrefix(View prefix) const {
    Documents docs;
    for (const auto& row : this->prefix(prefix))
        if (row.json) docs.emplace(row.key, core::JsonValue::parse(row.value).value());
    return docs;
}

Transaction& Transaction::put(std::string key, std::string value) {
    changes_[key] = StoreEntry{key, std::move(value)};
    return *this;
}

Transaction& Transaction::putJson(std::string key, const core::JsonValue& value) {
    changes_[key] = StoreEntry{key, value.serialize(), true};
    return *this;
}

Transaction& Transaction::erase(std::string key) {
    changes_[key].reset();
    return *this;
}

struct Store::Impl {
    Path path;
    core::FileLock lock;
    std::mutex mutex;
    std::shared_ptr<Index> index = std::make_shared<Index>();
    U64 generation = 1;
    U64 id = 1;
    bool failed = false;
    std::vector<Watch> watches;

    static void apply(Index& data, const Transaction& batch) {
        for (const auto& [key, row] : batch.changes_) {
            if (row) data.insert_or_assign(key, *row);
            else data.erase(key);
        }
    }

    explicit Impl(Path file) : path(std::move(file)), lock(Path(path) += ".lock") {
        check(lock.tryLock(), "Cannot acquire store lock");
        auto bytes = readWal(path);
        Recovery recovery;
        recovery.replay(bytes, [&](const Transaction& batch) { apply(*index, batch); });
        if (recovery.committed != bytes.size())
            std::filesystem::resize_file(path, recovery.committed);
        generation = recovery.generation;
        id = recovery.id;
    }

    template<class T>
    Query<T> watch(std::string prefix, EventLoop& loop, T (Snapshot::*read)(View) const) {
        std::lock_guard guard(mutex);
        auto node = std::make_shared<Observable<T>>((Snapshot(index).*read)(prefix));
        watches.push_back({prefix, &loop, loop.poster(), node,
            [weak = std::weak_ptr(node), prefix, read](const Snapshot& snapshot) {
                if (auto target = weak.lock()) target->set((snapshot.*read)(prefix));
            }});
        return node;
    }

    void publish(const Transaction& tx) {
        std::erase_if(watches, [](const Watch& w) { return w.lifetime.expired(); });
        std::map<EventLoop*, std::vector<Watch>> groups;
        for (const auto& w : watches) {
            auto it = tx.changes_.lower_bound(w.prefix);
            if (it != tx.changes_.end() && it->first.starts_with(w.prefix))
                groups[w.identity].push_back(w);
        }
        for (auto& item : groups) deliver(std::move(item.second), Snapshot(index));
    }
};

Store::Store(Path file) : impl_(std::make_unique<Impl>(std::move(file))) {}
Store::~Store() = default;

Snapshot Store::snapshot() const {
    std::lock_guard guard(impl_->mutex);
    return Snapshot(impl_->index);
}

void Store::commit(const Transaction& tx) {
    auto& s = *impl_;
    std::lock_guard guard(s.mutex);
    check(!s.failed && s.id < UINT64_MAX, "Reopen or checkpoint store before writing");
    if (tx.changes_.empty()) return;
    Encoder log{s.generation, s.id, 0, {}};
    for (const auto& [key, row] : tx.changes_) log.change(key, row ? &*row : nullptr);
    log.finish();
    // Published indexes stay immutable, including after the last reader releases one.
    auto next = std::make_shared<Index>(*s.index);
    Impl::apply(*next, tx);
    s.failed = true;
    durableAppend(s.path, log.bytes);
    s.index = std::move(next);
    ++s.id;
    s.failed = false;
    s.publish(tx);
}

void Store::checkpoint() {
    auto& s = *impl_;
    std::lock_guard guard(s.mutex);
    check(!s.failed && s.generation < UINT64_MAX, "Cannot checkpoint store");
    // Replace the entire log with one committed generation. No second file
    // or manifest can get out of sync with the checkpoint during a crash.
    Encoder log{s.generation + 1, 1, 0, {}};
    for (const auto& [key, row] : *s.index) log.change(key, &row);
    log.finish();
    core::AtomicFile file(s.path);
    check(file.append(log.bytes), "Cannot write checkpoint");
    s.failed = true;
    check(file.commit(true), "Cannot commit checkpoint");
    ++s.generation;
    s.id = 2;
    s.failed = false;
}

Store::Query<Entries> Store::watchPrefix(std::string prefix, EventLoop& loop) {
    return impl_->watch(std::move(prefix), loop, &Snapshot::prefix);
}

Store::Query<Documents> Store::watchJsonPrefix(std::string prefix, EventLoop& loop) {
    return impl_->watch(std::move(prefix), loop, &Snapshot::jsonPrefix);
}

} // namespace nuski::store
