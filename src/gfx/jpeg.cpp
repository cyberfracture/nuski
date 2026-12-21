// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/image.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>

namespace nuski::gfx {
namespace {
using Byte = std::uint8_t;
using Bytes = std::span<const Byte>;
using Block = std::array<std::int16_t, 64>;
using Quant = std::array<unsigned, 64>;
bool validJpegSize(unsigned w, unsigned h) {
    return w && h && w <= 16384 && h <= 16384 &&
           static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) <= 16777216ULL;
}

constexpr unsigned zigzag[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
                                 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
                                 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
                                 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

struct Invalid {};
void require(bool condition) {
    if (!condition) throw Invalid{};
}

struct Reader {
    Bytes data;
    Bytes take(unsigned count) {
        require(count <= data.size());
        auto result = data.first(count);
        data = data.subspan(count);
        return result;
    }
    unsigned byte() { return take(1)[0]; }
    unsigned word() {
        const auto hi = byte();
        return hi * 256 + byte();
    }
    unsigned marker() {
        require(byte() == 255);
        auto m = byte();
        while (m == 255) m = byte();
        require(m != 0);
        return m;
    }
    Reader segment() {
        unsigned length = word();
        require(length >= 2);
        return {take(length - 2)};
    }
};

struct Bits {
    Reader& input;
    unsigned buffer{}, left{};
    unsigned read(unsigned n) {
        while (left < n) {
            unsigned v = input.byte();
            if (v == 255) require(input.byte() == 0);
            buffer = (buffer << 8) | v;
            left += 8;
        }
        left -= n;
        return (buffer >> left) & ((1u << n) - 1);
    }
    int extend(unsigned size) {
        if (!size) return 0;
        int v = int(read(size));
        return v < (1 << (size - 1)) ? v + 1 - (1 << size) : v;
    }
};

struct Huffman {
    std::array<unsigned, 16> first{}, count{}, base{};
    Bytes symbols;
    void parse(Reader& r) {
        unsigned total = 0, code = 0;
        for (unsigned i = 0; i < 16; ++i) {
            first[i] = code;
            base[i] = total;
            count[i] = r.byte();
            total += count[i];
            code += count[i];
            require(code < (2u << i));
            code *= 2;
        }
        require(total && total <= 256);
        symbols = r.take(total);
    }
    unsigned decode(Bits& bits) const {
        unsigned code = 0;
        for (unsigned i = 0; i < 16; ++i) {
            code = code * 2 + bits.read(1);
            auto offset = code - first[i];
            if (offset < count[i]) return symbols[base[i] + offset];
        }
        throw Invalid{};
    }
};

std::int16_t coefficient(std::int64_t n) {
    require(n >= -32768 && n <= 32767);
    return static_cast<std::int16_t>(n);
}

struct Component {
    unsigned id{}, h{}, v{}, table{}, stride{}, rows{}, width{}, height{};
    int predictor{};
    std::array<int, 64> precision{};
    Quant quant{};
    std::vector<Block> blocks;
    std::vector<Byte> samples;
    void allocate(unsigned nx, unsigned ny, unsigned w, unsigned ht, unsigned maxH, unsigned maxV) {
        stride = nx * h;
        rows = ny * v;
        width = (w * h + maxH - 1) / maxH;
        height = (ht * v + maxV - 1) / maxV;
        precision.fill(-1);
        blocks.resize(stride * rows);
    }
    void reconstruct();
    int sample(unsigned x, unsigned y, unsigned maxH, unsigned maxV) const;
};

struct Channel {
    Component* plane{};
    const Huffman *dc{}, *ac{};
};

struct Scan {
    Bits bits;
    std::array<Channel, 3> channels{};
    unsigned count{}, start{}, end{}, high{}, low{}, eob{};
    bool progressive{};
    void validate(bool progressiveFrame);
    void block(Channel&, Block&);
    void dcBlock(Channel&, Block&);
    void initialAc(const Huffman&, Block&);
    void refineAc(const Huffman&, Block&);
    void refine(std::int16_t&);
    void corrections(Block&, unsigned);
    void decodeGrid(unsigned cols, unsigned rows, unsigned interval);
    void restart(unsigned index);
    void mcu(unsigned x, unsigned y);
};

void Scan::validate(bool progressiveFrame) {
    progressive = progressiveFrame;
    if (!progressive) {
        require(!start && end == 63 && !high && !low);
    } else {
        require(start <= end && end <= 63);
        require(start ? count == 1 : end == 0);
        require(low <= 13 && (!high || high == low + 1));
    }
}

void Scan::dcBlock(Channel& ch, Block& block) {
    if (high) {
        block[0] = coefficient(block[0] | int(bits.read(1) << low));
        return;
    }
    const auto size = ch.dc->decode(bits);
    require(size <= 11);
    auto& predictor = ch.plane->predictor;
    predictor += bits.extend(size);
    block[0] = coefficient(std::int64_t(predictor) * (std::int64_t{1} << low));
}

void Scan::initialAc(const Huffman& table, Block& block) {
    if (eob) {
        --eob;
        return;
    }
    unsigned k = std::max(start, 1u);
    while (k <= end) {
        const auto code = table.decode(bits), run = code >> 4, size = code & 15;
        if (size) {
            k += run;
            require(k <= end && size <= 10);
            block[zigzag[k++]] = coefficient(bits.extend(size) * (1 << low));
        } else if (run == 15) {
            k += 16;
            require(k <= end + 1);
        } else {
            require(progressive || !run);
            eob = (1u << run) + bits.read(run) - 1;
            return;
        }
    }
}

void Scan::refine(std::int16_t& v) {
    const int delta = 1 << low;
    if (bits.read(1) && !(std::abs(int(v)) & delta)) v = coefficient(v + (v < 0 ? -delta : delta));
}

void Scan::refineAc(const Huffman& table, Block& block) {
    unsigned k = start;
    while (k <= end && !eob) {
        const auto code = table.decode(bits), size = code & 15;
        unsigned run = code >> 4;
        require(size <= 1);
        if (!size && run < 15) {
            eob = (1u << run) + bits.read(run);
            break;
        }
        const auto value = bits.extend(size) * (1 << low);
        // Existing coefficients consume correction bits but do not count
        // toward the run. A ZRL consumes exactly sixteen zero positions.
        for (;;) {
            require(k <= end);
            auto& v = block[zigzag[k++]];
            if (v)
                refine(v);
            else if (run)
                --run;
            else {
                v = coefficient(value);
                break;
            }
        }
    }
    if (eob) corrections(block, k);
}

void Scan::corrections(Block& block, unsigned k) {
    for (; k <= end; ++k) {
        auto& v = block[zigzag[k]];
        if (v) refine(v);
    }
    --eob;
}

void Scan::block(Channel& ch, Block& block) {
    if (!start) dcBlock(ch, block);
    if (!end) return;
    if (high)
        refineAc(*ch.ac, block);
    else
        initialAc(*ch.ac, block);
}

void Scan::restart(unsigned index) {
    require(!eob && bits.input.marker() == 0xd0 + (index & 7));
    bits.left = 0;
    for (unsigned i = 0; i < count; ++i) channels[i].plane->predictor = 0;
}

void Scan::mcu(unsigned x, unsigned y) {
    for (unsigned c = 0; c < count; ++c) {
        auto& channel = channels[c];
        auto& p = *channel.plane;
        const unsigned w = count == 1 ? 1 : p.h, h = count == 1 ? 1 : p.v;
        for (unsigned j = 0; j < h; ++j) {
            for (unsigned i = 0; i < w; ++i) {
                auto index = (y * h + j) * p.stride + x * w + i;
                require(index < p.blocks.size());
                block(channel, p.blocks[index]);
            }
        }
    }
}

struct Decoder {
    Reader input;
    unsigned width{}, height{}, maxH{}, maxV{}, nx{}, ny{}, interval{}, scans{};
    std::uint64_t remainingWork{16777216};
    bool progressive{};
    std::array<Quant, 4> quant{};
    std::array<Huffman, 8> tables{};
    std::vector<Component> planes;
    void frame(Reader&, bool);
    void dqt(Reader&);
    void dht(Reader&);
    Channel channel(Reader&);
    void prepare(Channel&, const Scan&);
    void scan(Reader&);
    void segment(unsigned, Reader);
    gfx::Image decode();
    gfx::Image render();
};

void Decoder::frame(Reader& r, bool progressiveFrame) {
    require(planes.empty() && r.byte() == 8);
    progressive = progressiveFrame;
    height = r.word();
    width = r.word();
    require(validJpegSize(width, height));
    auto count = r.byte();
    require(count == 1 || count == 3);
    std::array<bool, 256> seen{};
    for (unsigned i = 0; i < count; ++i) {
        auto& p = planes.emplace_back();
        p.id = r.byte();
        require(!seen[p.id]);
        seen[p.id] = true;
        const unsigned sampling = r.byte();
        p.h = sampling >> 4;
        p.v = sampling & 15;
        p.table = r.byte();
        require(p.h >= 1 && p.h <= 2 && p.v >= 1 && p.v <= 2);
        require(p.table < 4);
        maxH = std::max(maxH, p.h);
        maxV = std::max(maxV, p.v);
    }
    nx = (width + 8 * maxH - 1) / (8 * maxH);
    ny = (height + 8 * maxV - 1) / (8 * maxV);
    for (auto& p : planes) p.allocate(nx, ny, width, height, maxH, maxV);
}

void Decoder::dqt(Reader& r) {
    while (!r.data.empty()) {
        auto info = r.byte();
        require(info < 20 && (info & 15) < 4);
        for (auto index : zigzag) {
            auto v = info >= 16 ? r.word() : r.byte();
            require(v != 0);
            quant[info & 15][index] = v;
        }
    }
}
void Decoder::dht(Reader& r) {
    while (!r.data.empty()) {
        auto info = r.byte();
        require(info < 20 && (info & 15) < 4);
        tables[(info & 15) + 4 * (info >> 4)].parse(r);
    }
}
Channel Decoder::channel(Reader& r) {
    const auto id = r.byte(), selector = r.byte();
    require(selector < 64 && (selector & 15) < 4);
    for (auto& p : planes) {
        if (p.id == id) return {&p, &tables[selector >> 4], &tables[4 + (selector & 15)]};
    }
    throw Invalid{};
}
void Decoder::prepare(Channel& ch, const Scan& scan) {
    auto& p = *ch.plane;
    if (!p.quant[0]) p.quant = quant[p.table];
    require(p.quant[0] != 0);
    p.predictor = 0;
    if (scan.start) require(p.precision[0] >= 0);
    for (unsigned k = scan.start; k <= scan.end; ++k) {
        require(p.precision[k] == (scan.high ? int(scan.high) : -1));
        p.precision[k] = int(scan.low);
    }
}
void Decoder::scan(Reader& r) {
    Scan scan{{input}};
    scan.count = r.byte();
    require(scan.count && scan.count <= planes.size() && ++scans <= 256);
    for (unsigned i = 0; i < scan.count; ++i) scan.channels[i] = channel(r);
    scan.start = r.byte();
    scan.end = r.byte();
    const unsigned approx = r.byte();
    scan.high = approx >> 4;
    scan.low = approx & 15;
    scan.validate(progressive);
    for (unsigned i = 0; i < scan.count; ++i) prepare(scan.channels[i], scan);
    auto& first = *scan.channels[0].plane;
    const auto cols = scan.count == 1 ? (first.width + 7) / 8 : nx;
    const auto rows = scan.count == 1 ? (first.height + 7) / 8 : ny;
    require(cols * rows <= remainingWork);
    remainingWork -= cols * rows;
    scan.decodeGrid(cols, rows, interval);
}

void Scan::decodeGrid(unsigned cols, unsigned rows, unsigned interval) {
    unsigned index = 0;
    for (unsigned i = 0; i < cols * rows; ++i) {
        if (interval && i && i % interval == 0) restart(index++);
        mcu(i % cols, i / cols);
    }
    require(!eob);
}

void Decoder::segment(unsigned marker, Reader r) {
    switch (marker) {
    case 0xc0:
    case 0xc2:
        frame(r, marker == 0xc2);
        break;
    case 0xc4:
        dht(r);
        break;
    case 0xdb:
        dqt(r);
        break;
    case 0xdd:
        interval = r.word();
        break;
    case 0xda:
        scan(r);
        break;
    default:
        require(marker == 0xfe || (marker >= 0xe0 && marker <= 0xef));
        return;
    }
    require(r.data.empty());
}

gfx::Image Decoder::decode() {
    require(input.word() == 0xffd8);
    for (unsigned n = 0; n < 4096; ++n) {
        auto marker = input.marker();
        if (marker == 0xd9) {
            require(scans > 0);
            return render();
        }
        segment(marker, input.segment());
    }
    throw Invalid{};
}

// Q14 inverse DCT basis, including the DC normalization and 1/2 factor.
// Both passes accumulate in signed 64 bits, with one rounding at output.
constexpr int basis[8][8] = {
    {5793, 8035, 7568, 6811, 5793, 4551, 3135, 1598},     {5793, 6811, 3135, -1598, -5793, -8035, -7568, -4551},
    {5793, 4551, -3135, -8035, -5793, 1598, 7568, 6811},  {5793, 1598, -7568, -4551, 5793, 6811, -3135, -8035},
    {5793, -1598, -7568, 4551, 5793, -6811, -3135, 8035}, {5793, -4551, -3135, 8035, -5793, -1598, 7568, -6811},
    {5793, -6811, 3135, 1598, -5793, 8035, -7568, 4551},  {5793, -8035, 7568, -6811, 5793, -4551, 3135, -1598}};

Byte clampByte(std::int64_t value) { return Byte(std::clamp<std::int64_t>(value, 0, 255)); }

void idct(const Block& b, const Quant& q, Byte* out, unsigned stride) {
    std::int64_t tmp[8][8]{};
    for (unsigned y = 0; y < 8; ++y) {
        for (unsigned k = 0; k < 8; ++k) {
            auto v = std::int64_t(b[y * 8 + k]) * q[y * 8 + k];
            if (!v) continue;
            for (unsigned x = 0; x < 8; ++x) tmp[y][x] += v * basis[x][k];
        }
    }
    for (unsigned y = 0; y < 8; ++y) {
        for (unsigned x = 0; x < 8; ++x) {
            std::int64_t sum = 1 << 27;
            for (unsigned k = 0; k < 8; ++k) sum += tmp[k][x] * basis[y][k];
            out[y * stride + x] = clampByte(128 + (sum >> 28));
        }
    }
}

void Component::reconstruct() {
    require(precision[0] >= 0);
    samples.resize(stride * rows * 64);
    for (unsigned i = 0; i < blocks.size(); ++i) {
        auto offset = (i / stride) * stride * 64 + (i % stride) * 8;
        idct(blocks[i], quant, samples.data() + offset, stride * 8);
    }
    blocks.clear();
}

int Component::sample(unsigned x, unsigned y, unsigned maxH, unsigned maxV) const {
    const int a = x * h / maxH, b = y * v / maxV;
    auto get = [&](int i, int j) { return samples[j * stride * 8 + i]; };
    if (h == maxH && v == maxV) return get(a, b);
    int c = h == maxH ? a : std::clamp(a + (x % 2 ? 1 : -1), 0, int(width) - 1);
    int d = v == maxV ? b : std::clamp(b + (y % 2 ? 1 : -1), 0, int(height) - 1);
    return (9 * get(a, b) + 3 * get(c, b) + 3 * get(a, d) + get(c, d) + 8) / 16;
}

gfx::Image Decoder::render() {
    for (auto& p : planes) p.reconstruct();
    gfx::Image image{width, height, std::vector<Byte>(width * height * 4)};
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            auto sample = [&](unsigned i) { return planes[i].sample(x, y, maxH, maxV); };
            int l = sample(0), cb = 0, cr = 0;
            if (planes.size() == 3) {
                cb = sample(1) - 128;
                cr = sample(2) - 128;
            }
            auto* p = image.pixels.data() + 4 * (y * width + x);
            p[0] = clampByte(l + ((91881 * cr + 32768) >> 16));
            p[1] = clampByte(l + ((-22554 * cb - 46802 * cr + 32768) >> 16));
            p[2] = clampByte(l + ((116130 * cb + 32768) >> 16));
            p[3] = 255;
        }
    }
    return image;
}
} // namespace

std::optional<gfx::Image> decodeJpeg(std::span<const std::uint8_t> input) {
    if (input.size() > 128 * 1024 * 1024) return {};
    try {
        Decoder decoder{};
        decoder.input.data = input;
        return decoder.decode();
    } catch (const Invalid&) {
        return {};
    }
}
} // namespace nuski::gfx
