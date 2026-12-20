// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gfx/draw_list.h>
#include <nuski/gfx/types.h>

namespace nuski::gfx {
using PointF = Vec2;
} // namespace nuski::gfx

#include <nuski/gfx/vector_sink.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nuski::pdf {

struct PdfMetadata {
    std::string title;
    std::string author;
    std::string subject;
    std::string creator{"Nuski"};
    std::string producer{"Nuski Vector PDF 1.4"};
};

struct PdfOptions {
    bool compressStreams{true};
    PdfMetadata metadata{};
};

// Zero-dependency RFC 1950 zlib (Adler-32 + RFC 1951 deflate/inflate) helpers.
std::vector<std::uint8_t> zlibCompress(std::span<const std::uint8_t> input,
                                       bool useFixedHuffman = true);
std::optional<std::vector<std::uint8_t>> zlibDecompress(std::span<const std::uint8_t> input);

class PdfDocument {
public:
    explicit PdfDocument(PdfOptions options = {});
    ~PdfDocument();
    PdfDocument(const PdfDocument&) = delete;
    PdfDocument& operator=(const PdfDocument&) = delete;
    PdfDocument(PdfDocument&&) noexcept;
    PdfDocument& operator=(PdfDocument&&) noexcept;

    void setMetadata(PdfMetadata metadata);
    void setCompressStreams(bool compress) noexcept;

    // Register a TrueType (.ttf) font by logical name for CIDFontType2 + Identity-H + ToUnicode embedding.
    bool registerTrueTypeFont(std::string_view fontName, std::span<const std::uint8_t> ttfBytes);
    bool registerTrueTypeFontFile(std::string_view fontName, const std::filesystem::path& path,
                                  std::string* error = nullptr);

    // Append a page from a VectorRecording, raw VectorCommand span, or gfx::DrawList.
    void addPage(const gfx::VectorRecording& recording);
    void addPage(float width, float height, std::span<const gfx::VectorCommand> commands,
                 gfx::Rgba8 background = {});
    void addDrawListPage(float width, float height, const gfx::DrawList& drawList,
                         gfx::Rgba8 background = {});

    std::size_t pageCount() const noexcept;

    // Emit complete standards-compliant PDF 1.4 bytes with exact 10-digit xref table.
    std::vector<std::uint8_t> finalize() const;

    // Atomically write finalized PDF 1.4 bytes to disk via nuski::core::AtomicFile.
    bool writeToFile(const std::filesystem::path& path, std::string* error = nullptr) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

using PdfWriter = PdfDocument;

} // namespace nuski::pdf
