// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/store/store.h>
#include <nuski/core/file_lock.h>
#include <nuski/core/fs.h>

#include <cstdio>
#include <deque>
#include <fstream>
#include <limits>
#include <mutex>
#include <stdexcept>
#ifdef _WIN32
#include <io.h>
#include <share.h>
#else
#include <cerrno>
#include <fcntl.h>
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

// The length check occupies exactly four bytes, even when read into a U64.
constexpr U32 lengthCheck(U32 length) { return ~length; }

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
        append(body, lengthCheck(length));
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

bool decodeChange(Transaction& tx, U64 type, View data) {
    if (data.size() < 4) return false;
    auto size = number(data, 0);
    if (size > data.size() - 4) return false;
    std::string key(data.substr(4, size));
    auto value = data.substr(4 + size);
    if (type == Delete) {
        if (!value.empty()) return false;
        tx.erase(std::move(key));
        return true;
    }
    if (type == Json) {
        auto doc = core::JsonValue::parse(value);
        if (!doc.has_value()) return false;
        tx.putJson(std::move(key), *doc);
        return true;
    }
    if (type != Put) return false;
    tx.put(std::move(key), std::string(value));
    return true;
}

struct Recovery {
    U64 generation = 1;
    U64 id = 1;
    U32 sequence = 0;
    std::size_t committed = 0;
    Transaction pending;

    bool isInitialFrame() const noexcept { return id == 1 && sequence == 0; }

    bool matchesTransaction(View frame) const {
        return number(frame, 6, 2) == 1 && number(frame, 16, 8) == id &&
               number(frame, 24) == sequence;
    }

    bool validate(View frame) {
        const auto frameGen = number(frame, 8, 8);
        const bool initial = isInitialFrame();
        if (!frameGen || (!initial && frameGen != generation)) return false;
        if (!matchesTransaction(frame)) return false;
        if (number(frame, 28) != checksum(frame, frame.substr(headerSize))) return false;
        if (initial) generation = frameGen;
        return true;
    }

    bool isValidCommitAt(View wal, std::size_t off) const {
        constexpr std::size_t commitFrameSize = headerSize + 12;
        if (wal.size() - off < commitFrameSize) return false;
        const auto frame = wal.substr(off, commitFrameSize);
        if (number(frame, headerSize) != lengthCheck(12)) return false;
        const auto frameGen = number(frame, 8, 8);
        if (!frameGen || (committed > 0 && frameGen != generation)) return false;
        if (number(frame, 16, 8) < id) return false;
        if (number(frame, headerSize + 4) != number(frame, 24)) return false;
        return number(frame, 28) == checksum(frame, frame.substr(headerSize));
    }

    bool hasValidCommitAfter(View wal, std::size_t start) const {
        constexpr char commitPrefix[8] = {12, 0, 0, 0, static_cast<char>(Commit), 0, 1, 0};
        const View prefix(commitPrefix, sizeof(commitPrefix));
        for (std::size_t pos = wal.find(prefix, start); pos != View::npos;
             pos = wal.find(prefix, pos + 1)) {
            if (isValidCommitAt(wal, pos)) return true;
        }
        return false;
    }

    static bool extractFrame(View tail, View& frame) {
        const auto size = static_cast<U32>(number(tail, 0));
        if (size < 8 || number(tail, headerSize) != lengthCheck(size)) return false;
        if (size > tail.size() - headerSize) return false;
        frame = tail.substr(0, headerSize + size);
        return true;
    }

    template<class Apply>
    bool replayStep(View wal, std::size_t& pos, Apply& apply) {
        View frame;
        if (!extractFrame(wal.substr(pos), frame) || !validate(frame)) return false;
        bool commit = false;
        if (!record(frame, wal.substr(committed, pos - committed), commit)) return false;
        if (commit) {
            apply(pending);
            pending = {};
            committed = pos + frame.size();
            ++id;
            sequence = 0;
        }
        pos += frame.size();
        return true;
    }

    template<class Apply>
    void replay(View wal, Apply apply) {
        std::size_t pos = 0;
        while (wal.size() - pos >= headerSize + 4) {
            if (!replayStep(wal, pos, apply)) {
                check(!hasValidCommitAfter(wal, pos + 1));
                break;
            }
        }
        check(generation == 1 || committed != 0, "Incomplete checkpoint");
    }

    bool record(View frame, View previous, bool& commit) {
        const auto type = number(frame, 4, 2);
        const auto payload = frame.substr(headerSize + 4);
        if (type == Commit) {
            if (payload.size() != 8 || number(payload, 0) != sequence) return false;
            if (number(payload, 4) != crc32c(previous)) return false;
            commit = true;
            return true;
        }
        if (sequence >= UINT32_MAX || !decodeChange(pending, type, payload)) return false;
        ++sequence;
        commit = false;
        return true;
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

#ifdef _WIN32
void updateWal(const Path& path, View bytes = {}) {
    auto file = _wfsopen(path.c_str(), L"r+b", _SH_DENYNO);
    check(file, "Cannot open WAL");
    std::unique_ptr<std::FILE, int (*)(std::FILE*)> close(file, std::fclose);
    if (!bytes.empty()) {
        check(std::fseek(file, 0, SEEK_END) == 0, "Cannot seek WAL");
        check(std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size(), "WAL write failed");
        check(std::fflush(file) == 0, "WAL flush failed");
    }
    auto handle = reinterpret_cast<void*>(_get_osfhandle(_fileno(file)));
    check(core::syncFileDurable(handle), "WAL sync failed");
    check(std::fclose(close.release()) == 0, "WAL close failed");
}
#else
int openRetry(const char* path, int flags) {
    int fd = -1;
    do { fd = ::open(path, flags); } while (fd < 0 && errno == EINTR);
    return fd;
}

struct ScopedFd {
    int fd = -1;
    ~ScopedFd() { (void)close(); }
    int close() noexcept {
        if (fd < 0) return 0;
        const int value = fd;
        fd = -1;
        const int rc = ::close(value);
        return (rc == 0 || errno == EINTR) ? 0 : -1;
    }
};

void writeAll(int fd, View bytes) {
    while (!bytes.empty()) {
        const auto written = ::write(fd, bytes.data(), bytes.size());
        if (written < 0 && errno == EINTR) continue;
        check(written > 0, "WAL write failed");
        bytes.remove_prefix(static_cast<std::size_t>(written));
    }
}

void updateWal(const Path& path, View bytes = {}) {
    ScopedFd file{openRetry(path.c_str(), O_WRONLY | O_APPEND | O_CLOEXEC)};
    check(file.fd >= 0, "Cannot open WAL");
    writeAll(file.fd, bytes);
    check(core::syncFileDurable(file.fd), "WAL sync failed");
    check(file.close() == 0, "WAL close failed");
}
#endif

template<class Visit>
void forEachPrefix(const Index& data, View prefix, Visit visit) {
    for (auto it = data.lower_bound(prefix); it != data.end(); ++it) {
        if (!it->first.starts_with(prefix)) break;
        visit(it->second);
    }
}

struct Watch {
    std::string prefix;
    EventLoop* identity;
    EventLoop::Poster poster;
    std::weak_ptr<void> lifetime;
    std::function<void(const Snapshot&)> refresh;
    bool active = true;
};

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
    forEachPrefix(*data_, prefix, [&](const StoreEntry& row) { result.push_back(row); });
    return result;
}

Documents Snapshot::jsonPrefix(View prefix) const {
    Documents docs;
    forEachPrefix(*data_, prefix, [&](const StoreEntry& row) {
        if (row.json)
            docs.emplace_hint(docs.end(), row.key, core::JsonValue::parse(row.value).value());
    });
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
    using Group = std::vector<std::shared_ptr<Watch>>;
    struct Notification {
        Snapshot snapshot;
        std::shared_ptr<const Group> group;
    };
    Group watches;
    std::deque<Notification> pending;
    bool dispatching = false;

    static void apply(Index& data, const Transaction& batch) {
        for (const auto& [key, row] : batch.changes_) {
            if (row) data.insert_or_assign(key, *row);
            else data.erase(key);
        }
    }

    explicit Impl(Path file) : path(std::filesystem::absolute(file)), lock(Path(path) += ".lock") {
        check(lock.tryLock(), "Cannot acquire store lock");
        auto bytes = readWal(path);
        Recovery recovery;
        recovery.replay(bytes, [&](const Transaction& batch) { apply(*index, batch); });
        if (recovery.committed != bytes.size()) {
            std::filesystem::resize_file(path, recovery.committed);
            updateWal(path);
        }
        generation = recovery.generation;
        id = recovery.id;
    }

    template<class T>
    Query<T> watch(std::string prefix, EventLoop& loop, T (Snapshot::*read)(View) const) {
        std::lock_guard guard(mutex);
        auto node = std::make_shared<Observable<T>>((Snapshot(index).*read)(prefix));
        watches.push_back(std::make_shared<Watch>(Watch{prefix, &loop, loop.poster(), node,
            [weak = std::weak_ptr(node), prefix, read](const Snapshot& snapshot) {
                if (auto target = weak.lock()) target->set((snapshot.*read)(prefix));
            }}));
        return node;
    }

    static std::size_t deliverGroup(const Notification& notification) {
        const auto& group = *notification.group;
        for (std::size_t start = 0; start < group.size(); ++start) {
            // A new loop can reuse a dead loop's address. Skip failed posters
            // without copying the remaining callbacks on each attempt.
            if (group[start]->poster.post([notification, start] {
                    ReactiveBatch batch;
                    const auto& callbacks = *notification.group;
                    for (auto i = start; i < callbacks.size(); ++i)
                        callbacks[i]->refresh(notification.snapshot);
                })) return start;
        }
        return group.size();
    }

    void prepareNotifications(const Transaction& tx) {
        std::erase_if(watches, [](const auto& w) { return !w->active || w->lifetime.expired(); });
        std::map<EventLoop*, Group> groups;
        for (const auto& w : watches) {
            auto it = tx.changes_.lower_bound(w->prefix);
            if (it != tx.changes_.end() && it->first.starts_with(w->prefix))
                groups[w->identity].push_back(w);
        }
        for (auto& item : groups)
            pending.push_back({Snapshot(index), std::make_shared<const Group>(std::move(item.second))});
    }

    void dispatchNotifications(std::unique_lock<std::mutex>& guard) {
        // One writer drains in commit order. A synchronous wake hook may itself
        // commit, in which case it only appends to the queue.
        if (dispatching) return;
        dispatching = true;
        while (!pending.empty()) {
            auto notification = std::move(pending.front());
            pending.pop_front();
            guard.unlock();
            std::size_t skipped;
            try {
                skipped = deliverGroup(notification);
            } catch (...) {
                guard.lock();
                dispatching = false;
                throw;
            }
            guard.lock();
            for (std::size_t i = 0; i < skipped; ++i)
                (*notification.group)[i]->active = false;
        }
        dispatching = false;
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
    std::unique_lock guard(s.mutex);
    check(!s.failed && s.id < UINT64_MAX, "Reopen or checkpoint store before writing");
    if (tx.changes_.empty()) return;
    Encoder log{s.generation, s.id, 0, {}};
    for (const auto& [key, row] : tx.changes_) log.change(key, row ? &*row : nullptr);
    log.finish();
    // Published indexes stay immutable, including after the last reader releases one.
    auto next = std::make_shared<Index>(*s.index);
    Impl::apply(*next, tx);
    s.failed = true;
    updateWal(s.path, log.bytes);
    s.index = std::move(next);
    ++s.id;
    s.failed = false;
    s.prepareNotifications(tx);
    s.dispatchNotifications(guard);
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
