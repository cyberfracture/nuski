// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <nuski/core/dbus_wire.h>
#include <system_error>
#include <utility>
#ifdef _WIN32
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif
#ifdef __linux__
#include <poll.h>
#include <sys/socket.h>
#endif

namespace nuski::core::dbus {
using V = Value;
using Values = std::vector<V>;
namespace {
std::string signatures(const Values& items) {
    std::string result;
    for (auto& item : items)
        result += item.signature;
    return result;
}
} // namespace
OwnedFd::~OwnedFd() {
    if (!valid())
        return;
#ifdef _WIN32
    ::_close(fd_);
#else
    ::close(fd_);
#endif
}
OwnedFd& OwnedFd::operator=(OwnedFd&& other) noexcept {
    OwnedFd previous(std::move(other));
    std::swap(fd_, previous.fd_);
    return *this;
}
int OwnedFd::release() noexcept {
    return std::exchange(fd_, -1);
}
OwnedFd OwnedFd::duplicate(int fd) noexcept {
    if (fd < 0)
        return {};
#ifdef _WIN32
    return OwnedFd(::_dup(fd));
#else
    return OwnedFd(::fcntl(fd, F_DUPFD_CLOEXEC, 0));
#endif
}
V V::number(char type, std::uint64_t value) {
    return {{type}, value, {}, {}};
}
V V::integer(std::int32_t v) {
    return number('i', static_cast<std::uint32_t>(v));
}
V V::unixFd(std::uint32_t index) {
    return number('h', index);
}
V V::boolean(bool v) {
    return number('b', v);
}
V V::real(double v) {
    return number('d', std::bit_cast<std::uint64_t>(v));
}
V V::text(std::string v, char t) {
    return {{t}, 0, std::move(v), {}};
}
V V::array(std::string element, Values items) {
    return {"a" + element, 0, {}, std::move(items)};
}
V V::structure(Values items) {
    return {"(" + signatures(items) + ")", 0, {}, std::move(items)};
}
V V::variant(V value) {
    V result{"v", 0, {}, {}};
    result.items.push_back(std::move(value));
    return result;
}
V V::entry(std::string key, V value) {
    return {"{sv}", 0, {}, {text(std::move(key)), variant(std::move(value))}};
}
std::int32_t V::asInt() const {
    return static_cast<std::int32_t>(bits);
}
double V::asDouble() const {
    return std::bit_cast<double>(bits);
}
Message::Message(const Message& other)
    : type(other.type), flags(other.flags), serial(other.serial), replySerial(other.replySerial),
      path(other.path), interface(other.interface), member(other.member), error(other.error),
      destination(other.destination), sender(other.sender), body(other.body) {
    fds.reserve(other.fds.size());
    for (const auto& fd : other.fds) {
        auto copy = OwnedFd::duplicate(fd.get());
        if (fd.valid() && !copy.valid())
            throw std::system_error(errno, std::generic_category(), "Duplicating D-Bus descriptor");
        fds.push_back(std::move(copy));
    }
}
Message& Message::operator=(const Message& other) {
    if (this != &other)
        *this = Message(other);
    return *this;
}
std::string Message::signature() const {
    return signatures(body);
}
Message Message::call(std::string dest, std::string p, std::string iface, std::string name,
                      Values args) {
    Message m;
    m.destination = std::move(dest);
    m.path = std::move(p);
    m.interface = std::move(iface);
    m.member = std::move(name);
    m.body = std::move(args);
    return m;
}
Message Message::reply(Values result) const {
    Message m;
    m.type = Type::Return;
    m.replySerial = serial;
    m.destination = sender;
    m.body = std::move(result);
    return m;
}

namespace {
using View = std::string_view;
using Span = std::span<const std::uint8_t>;
struct Invalid {};
void require(bool ok) {
    if (!ok)
        throw Invalid{};
}
bool in(char c, View set) {
    return set.find(c) != View::npos;
}
constexpr View basic = "ybnqiuxtdsogh";
char take(View& s) {
    require(!s.empty());
    char c = s.front();
    s.remove_prefix(1);
    return c;
}
View one(View& s, int depth = 0, bool dict = false);
void fields(View& s, int depth) {
    require(!s.empty() && s.front() != ')');
    while (!s.empty() && s.front() != ')')
        one(s, depth + 1);
    require(take(s) == ')');
}
View one(View& s, int depth, bool dict) {
    require(depth <= 32);
    auto start = s;
    char c = take(s);
    if (c == 'a')
        one(s, depth + 1, true);
    else if (c == '(')
        fields(s, depth);
    else if (c == '{') {
        require(dict && in(take(s), basic));
        one(s, depth + 1);
        require(take(s) == '}');
    } else
        require(c == 'v' || in(c, basic));
    return start.substr(0, start.size() - s.size());
}
void signature(View s, bool single = false) {
    require(s.size() <= 255);
    if (single) {
        one(s);
        require(s.empty());
        return;
    }
    while (!s.empty())
        one(s);
}
unsigned alignment(char t) {
    if (in(t, "ygv"))
        return 1;
    if (in(t, "nq"))
        return 2;
    if (in(t, "xtd({"))
        return 8;
    return 4;
}
bool identifier(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}
void objectPath(View path) {
    require(path.starts_with('/'));
    if (path.size() == 1)
        return;
    require(!path.ends_with('/') && path.find("//") == View::npos);
    for (char c : path)
        require(c == '/' || identifier(c));
}
void unicode(View s) {
    while (!s.empty()) {
        unsigned c = static_cast<unsigned char>(take(s));
        require(c != 0);
        if (c < 128)
            continue;
        require(c >= 194 && c <= 244);
        int n = c < 224 ? 1 : c < 240 ? 2 : 3;
        unsigned cp = c & (63u >> n);
        for (int i = 0; i < n; ++i) {
            unsigned b = static_cast<unsigned char>(take(s));
            require((b & 192) == 128);
            cp = cp * 64 + (b & 63);
        }
        constexpr unsigned minimum[] = {0, 128, 2048, 65536};
        require(cp >= minimum[n] && cp <= 0x10ffff);
        require(cp < 0xd800 || cp > 0xdfff);
    }
}
void checkText(char t, View s) {
    if (t == 'g')
        signature(s);
    else if (t == 'o')
        objectPath(s);
    else
        unicode(s);
}
std::size_t aligned(std::size_t p, unsigned a) {
    return (p + a - 1) & ~std::size_t(a - 1);
}
void checkFds(const std::vector<OwnedFd>& fds) {
    require(fds.size() <= maxUnixFds);
    for (const auto& fd : fds)
        require(fd.valid());
}
void checkNumber(char t, std::uint64_t bits, std::size_t fdCount) {
    require(t != 'b' || bits <= 1);
    require(t != 'h' || bits < fdCount);
}

struct Writer {
    Bytes bytes;
    std::size_t fdCount{};
    void pad(unsigned a) { bytes.resize(aligned(bytes.size(), a)); }
    void put(std::uint64_t x, unsigned n) {
        pad(n);
        for (unsigned i = 0; i < n; ++i)
            bytes.push_back(static_cast<std::uint8_t>(x >> (8 * i)));
    }
    void patch(std::size_t pos, std::size_t n) {
        for (unsigned i = 0; i < 4; ++i)
            bytes[pos + i] = static_cast<std::uint8_t>(n >> (8 * i));
    }
    void text(char t, View s) {
        require(s.size() < maxMessageSize);
        checkText(t, s);
        put(s.size(), t == 'g' ? 1 : 4);
        bytes.insert(bytes.end(), s.begin(), s.end());
        bytes.push_back(0);
    }
    void array(View elem, const Values& items, int depth) {
        put(0, 4);
        auto mark = bytes.size();
        pad(alignment(elem.front()));
        auto start = bytes.size();
        for (auto& item : items)
            value(elem, item, depth + 1);
        patch(mark - 4, bytes.size() - start);
    }
    void sequence(View sig, const Values& items, int depth) {
        for (auto& item : items)
            value(one(sig), item, depth + 1);
        require(sig.empty());
    }
    void variant(const V& v, int depth) {
        require(v.items.size() == 1);
        auto& item = v.items.front();
        signature(item.signature, true);
        text('g', item.signature);
        value(item.signature, item, depth + 1);
    }
    void value(View sig, const V& v, int depth) {
        require(sig == v.signature && depth <= 64);
        char t = sig.front();
        unsigned a = alignment(t);
        pad(a);
        if (t == 'a')
            array(sig.substr(1), v.items, depth);
        else if (in(t, "({"))
            sequence(sig.substr(1, sig.size() - 2), v.items, depth);
        else if (t == 'v')
            variant(v, depth);
        else if (in(t, "sog"))
            text(t, v.string);
        else {
            checkNumber(t, v.bits, fdCount);
            put(v.bits, a);
        }
        require(bytes.size() <= maxMessageSize);
    }
};
struct Reader {
    Span bytes;
    bool little;
    std::size_t pos{}, count{}, fdCount{};
    void pad(unsigned a) {
        auto end = aligned(pos, a);
        require(end <= bytes.size());
        while (pos < end)
            require(bytes[pos++] == 0);
    }
    std::uint64_t get(unsigned n) {
        pad(n);
        require(n <= bytes.size() - pos);
        std::uint64_t v = 0;
        for (unsigned i = 0; i < n; i++) {
            auto shift = 8 * (little ? i : n - 1 - i);
            v |= std::uint64_t(bytes[pos++]) << shift;
        }
        return v;
    }
    std::string text(char t) {
        auto n = get(t == 'g' ? 1 : 4);
        require(n < bytes.size() - pos);
        View s(reinterpret_cast<const char*>(bytes.data() + pos), n);
        pos += n;
        require(bytes[pos++] == 0);
        checkText(t, s);
        return std::string(s);
    }
    Values sequence(View s, int depth) {
        Values items;
        while (!s.empty())
            items.push_back(value(one(s), depth + 1));
        return items;
    }
    Values array(View elem, int depth) {
        auto n = get(4);
        pad(alignment(elem.front()));
        require(n <= bytes.size() - pos);
        auto end = pos + n;
        Values items;
        while (pos < end)
            items.push_back(value(elem, depth + 1));
        require(pos == end);
        return items;
    }
    V value(View sig, int depth) {
        // Bound allocation amplification for dense arrays and nested variants.
        require(++count <= maxMessageSize / 16 && depth <= 64);
        char t = sig.front();
        auto a = alignment(t);
        pad(a);
        V v;
        v.signature = sig;
        if (t == 'a')
            v.items = array(sig.substr(1), depth);
        else if (in(t, "({"))
            v.items = sequence(sig.substr(1, sig.size() - 2), depth);
        else if (t == 'v') {
            auto inner = text('g');
            signature(inner, true);
            v.items.push_back(value(inner, depth + 1));
        } else if (in(t, "sog"))
            v.string = text(t);
        else {
            v.bits = get(a);
            checkNumber(t, v.bits, fdCount);
        }
        return v;
    }
};
struct Header {
    Message m;
    std::string sig;
    std::size_t body{}, end{}, total{}, fdCount{};
};
void fixed(Reader& r, Header& h) {
    auto order = r.get(1);
    require(order == 'l' || order == 'B');
    r.little = order == 'l';
    auto type = r.get(1);
    require(type >= 1 && type <= 4);
    h.m.type = static_cast<Type>(type);
    h.m.flags = static_cast<std::uint8_t>(r.get(1));
    require(r.get(1) == 1);
    h.body = r.get(4);
    h.m.serial = static_cast<std::uint32_t>(r.get(4));
    require(h.m.serial != 0);
    auto fieldsSize = r.get(4);
    require(fieldsSize <= maxMessageSize);
    h.end = 16 + fieldsSize;
    require(h.body <= maxMessageSize);
    h.total = aligned(h.end, 8) + h.body;
    require(h.total <= maxMessageSize);
}
using Field = std::string Message::*;
constexpr Field names[] = {nullptr,         &Message::path, &Message::interface,   &Message::member,
                           &Message::error, nullptr,        &Message::destination, &Message::sender};
void required(const Message& m) {
    require(m.type >= Type::Call && m.type <= Type::Signal);
    require(m.serial != 0);
    if (m.type == Type::Call || m.type == Type::Signal) {
        require(!m.path.empty() && !m.member.empty());
        if (m.type == Type::Signal)
            require(!m.interface.empty());
    } else {
        require(m.replySerial != 0);
        if (m.type == Type::Error)
            require(!m.error.empty());
    }
}
void assign(Header& h, unsigned id, const V& v) {
    // Indexed by header field code, from PATH (1) through UNIX_FDS (9).
    constexpr View types = " osssussgu";
    if (id > 9)
        return;
    require(v.signature.size() == 1 && v.signature.front() == types[id]);
    if (id == 5)
        h.m.replySerial = static_cast<std::uint32_t>(v.bits);
    else if (id == 8)
        h.sig = v.string;
    else if (id == 9)
        h.fdCount = static_cast<std::size_t>(v.bits);
    else
        h.m.*names[id] = v.string;
}
void readFields(Reader& r, Header& h) {
    std::array<bool, 256> seen{};
    while (r.pos < h.end) {
        r.pad(8);
        auto id = static_cast<unsigned>(r.get(1));
        require(id > 0 && !seen[id]);
        seen[id] = true;
        auto field = r.value("v", 0);
        assign(h, id, field.items.front());
    }
    require(r.pos == h.end);
    r.pad(8);
    required(h.m);
}
void field(Writer& w, unsigned id, V v) {
    w.pad(8);
    w.put(id, 1);
    w.value("v", V::variant(std::move(v)), 0);
}
void header(Writer& w, const Message& m, View sig) {
    required(m);
    w.put('l', 1);
    w.put(static_cast<unsigned>(m.type), 1);
    w.put(m.flags, 1);
    w.put(1, 1);
    w.put(0, 4);
    w.put(m.serial, 4);
    w.put(0, 4);
    for (unsigned i = 1; i < std::size(names); ++i) {
        if (names[i] && !(m.*names[i]).empty())
            field(w, i, V::text(m.*names[i], i == 1 ? 'o' : 's'));
    }
    if (m.replySerial)
        field(w, 5, V::number('u', m.replySerial));
    if (!sig.empty())
        field(w, 8, V::text(std::string(sig), 'g'));
    if (!m.fds.empty())
        field(w, 9, V::number('u', m.fds.size()));
    w.patch(12, w.bytes.size() - 16);
    w.pad(8);
}
} // namespace
bool validSignature(View s) {
    try {
        signature(s);
        return true;
    } catch (Invalid&) {
        return false;
    }
}
Bytes encode(const Message& m) {
    try {
        auto sig = m.signature();
        signature(sig);
        Writer w;
        checkFds(m.fds);
        w.fdCount = m.fds.size();
        header(w, m, sig);
        auto start = w.bytes.size();
        w.sequence(sig, m.body, 0);
        w.patch(4, w.bytes.size() - start);
        require(w.bytes.size() <= maxMessageSize);
        return std::move(w.bytes);
    } catch (Invalid&) {
        return {};
    }
}
std::optional<Message> decode(Span frame, std::vector<OwnedFd> fds) {
    try {
        Reader r{frame, true};
        checkFds(fds);
        r.fdCount = fds.size();
        Header h;
        fixed(r, h);
        require(frame.size() == h.total);
        readFields(r, h);
        require(h.fdCount == fds.size());
        h.m.fds = std::move(fds);
        h.m.body = r.sequence(h.sig, 0);
        require(r.pos == frame.size());
        return std::move(h.m);
    } catch (Invalid&) {
        return {};
    }
}
void StreamParser::reset() {
    pending_.clear();
    target_ = 16;
    failed_ = false;
}
bool StreamParser::feed(Span data, std::vector<Message>& out) {
    std::vector<OwnedFd> empty;
    return feed(data, out, empty);
}
bool StreamParser::feed(Span data, std::vector<Message>& out, std::vector<OwnedFd>& frameFds) {
    if (failed_)
        return false;
    try {
        while (!data.empty()) {
            auto n = std::min(target_ - pending_.size(), data.size());
            pending_.insert(pending_.end(), data.begin(), data.begin() + n);
            data = data.subspan(n);
            if (pending_.size() != target_)
                continue;
            if (target_ == 16) {
                Reader r{pending_, true};
                Header h;
                fixed(r, h);
                target_ = h.total;
                if (target_ > 16)
                    continue;
            }
            auto m = frameFds.empty() ? decode(pending_) : decode(pending_, std::exchange(frameFds, {}));
            require(m.has_value());
            out.push_back(std::move(*m));
            reset();
        }
        return true;
    } catch (Invalid&) {
        frameFds.clear();
        failed_ = true;
        return false;
    }
}

namespace {
View part(View& s, char delim) {
    auto p = s.find(delim);
    auto result = s.substr(0, p);
    s = p == View::npos ? View{} : s.substr(p + 1);
    return result;
}
std::string unescape(View s) {
    std::string name;
    while (!s.empty()) {
        char c = take(s);
        if (c == '%') {
            require(s.size() >= 2);
            unsigned n = 0;
            auto end = s.data() + 2;
            auto parsed = std::from_chars(s.data(), end, n, 16);
            require(parsed.ptr == end);
            s.remove_prefix(2);
            c = static_cast<char>(n);
        }
        require(c != 0);
        name += c;
    }
    require(!name.empty());
    return name;
}
std::optional<UnixAddress> parseSingleUnixEntry(View entry) {
    if (!entry.starts_with("unix:"))
        return {};
    entry.remove_prefix(5);
    try {
        std::optional<UnixAddress> found;
        while (!entry.empty()) {
            auto item = part(entry, ',');
            if (item.find('=') == View::npos)
                return {};
            auto key = part(item, '=');
            if (key == "path" || key == "abstract") {
                auto name = unescape(item);
                if (!found)
                    found = UnixAddress{std::move(name), key == "abstract"};
            } else if (!item.empty()) {
                (void)unescape(item);
            }
        }
        return found;
    } catch (Invalid&) {
        return {};
    }
}
} // namespace
std::vector<UnixAddress> parseUnixAddresses(View s) {
    std::vector<UnixAddress> out;
    while (!s.empty()) {
        if (auto parsed = parseSingleUnixEntry(part(s, ';')))
            out.push_back(std::move(*parsed));
    }
    return out;
}
std::optional<UnixAddress> parseUnixAddress(View s) {
    while (!s.empty()) {
        if (auto parsed = parseSingleUnixEntry(part(s, ';')))
            return parsed;
    }
    return {};
}
std::string externalAuth(std::uint32_t uid) {
    std::string s(1, '\0');
    s += "AUTH EXTERNAL ";
    for (auto c : std::to_string(uid)) {
        s += '3';
        s += c;
    }
    return s + "\r\n";
}
bool authAccepted(View s) {
    if (!s.starts_with("OK ") || !s.ends_with("\r\n") || s.size() != 37)
        return false;
    for (auto c : s.substr(3, 32))
        if (!in(c, "0123456789abcdefABCDEF"))
            return false;
    return true;
}
#ifdef __linux__
namespace {
using Clock = std::chrono::steady_clock;
bool ready(int fd, short events, Clock::time_point until) {
    pollfd p{fd, events, 0};
    int result;
    do {
        auto ms = std::chrono::ceil<std::chrono::milliseconds>(until - Clock::now()).count();
        if (ms <= 0)
            return false;
        result = poll(&p, 1, static_cast<int>(ms));
    } while (result < 0 && errno == EINTR);
    return result > 0;
}
bool isTransientErrno(int err) noexcept {
    return err == EINTR || err == EAGAIN || err == EWOULDBLOCK;
}
bool sendFrame(int fd, Span frame, Clock::time_point until) {
    while (!frame.empty()) {
        if (!ready(fd, POLLOUT, until))
            return false;
        auto n = send(fd, frame.data(), frame.size(), MSG_DONTWAIT | MSG_NOSIGNAL);
        if (n < 0 && isTransientErrno(errno))
            continue;
        if (n <= 0)
            return false;
        frame = frame.subspan(n);
    }
    return true;
}
bool isReply(const Message& m, std::uint32_t serial) {
    return m.replySerial == serial && (m.type == Type::Return || m.type == Type::Error);
}
std::optional<std::uint32_t> scheme(const Message& m) {
    if (m.type != Type::Return || m.signature() != "v")
        return {};
    auto* v = &m.body.front().items.front();
    if (v->signature == "v")
        v = &v->items.front();
    if (v->signature != "u" || v->bits > 2)
        return {};
    return static_cast<std::uint32_t>(v->bits);
}
} // namespace
std::optional<std::uint32_t> queryPortalColorScheme(int fd) {
    auto m = Message::call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                           "org.freedesktop.portal.Settings", "Read",
                           {V::text("org.freedesktop.appearance"), V::text("color-scheme")});
    m.serial = 2;
    auto until = Clock::now() + std::chrono::seconds(2);
    if (!sendFrame(fd, encode(m), until))
        return {};
    StreamParser parser;
    while (ready(fd, POLLIN, until)) {
        std::uint8_t bytes[4096];
        auto n = recv(fd, bytes, sizeof bytes, MSG_DONTWAIT);
        if (n < 0 && isTransientErrno(errno))
            continue;
        std::vector<Message> messages;
        if (n <= 0 || !parser.feed({bytes, static_cast<std::size_t>(n)}, messages))
            return {};
        for (auto& reply : messages)
            if (isReply(reply, m.serial))
                return scheme(reply);
    }
    return {};
}
#else
std::optional<std::uint32_t> queryPortalColorScheme(int) {
    return {};
}
#endif
} // namespace nuski::core::dbus
