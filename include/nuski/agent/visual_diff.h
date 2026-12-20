// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/agent/agent_bridge.h>
#include <nuski/gfx/image.h>

#include <list>
#include <span>

namespace nuski::agent {

gfx::Image copyUnpremultipliedRgba(const gfx::SoftwareBackend& backend);
std::size_t maskSensitivePixels(gfx::Image& rgba, const ui::SemanticSnapshot& snapshot,
                                float scale, bool maskSensitiveNodes = true);

// Both rectangles are logical coordinates relative to the output image.
struct SomMark {
    std::string ref;
    ui::NodeId nodeId{ui::kInvalidNodeId};
    std::string semanticId;
    ui::SemanticRole role{ui::SemanticRole::Panel};
    gfx::RectF bounds{};
    gfx::RectF badgeBounds{};
};

std::vector<SomMark> renderSomOverlay(gfx::Image& rgba, const std::vector<RefEntry>& refs,
                                      ui::UiContext& context, float scale, std::size_t maxMarks = 24);
std::size_t renderAuditOverlay(gfx::Image& rgba, const AuditReport& report,
                               ui::UiContext& context, float scale);
std::optional<gfx::Image> cropRgba(const gfx::Image& rgba, gfx::RectF logicalOrPhysicalRect,
                                   float scale = 1.0f);

struct ImageDiffResult {
    bool identical{true};
    bool dimensionMismatch{false};
    std::uint64_t changedPixels{};
    std::uint64_t totalPixels{};
    double changedFraction{};
    unsigned maxChannelDelta{};
    gfx::RectF diffBounds{};
    std::optional<gfx::Image> diffImage;
    core::JsonValue toJson() const;
};

ImageDiffResult compareImages(const gfx::Image& before, const gfx::Image& after,
                              bool generateDiffImage = false, unsigned channelTolerance = 0);

struct DrawNodeSummary {
    ui::NodeId nodeId{ui::kInvalidNodeId};
    std::string semanticId;
    std::uint32_t primCount{};
    std::uint32_t glyphCount{};
    gfx::RectF bounds{};
};

struct DrawDiffResult {
    bool identical{true};
    std::size_t beforePrimCount{};
    std::size_t afterPrimCount{};
    std::vector<DrawNodeSummary> added;
    std::vector<DrawNodeSummary> removed;
    std::vector<DrawNodeSummary> changed;
    core::JsonValue toJson() const;
};

std::vector<DrawNodeSummary> summarizeDrawList(const gfx::DrawList& list, const ui::UiContext& ctx);
DrawDiffResult diffDrawLists(const gfx::DrawList& before, const ui::UiContext& beforeCtx,
                             const gfx::DrawList& after, const ui::UiContext& afterCtx);
DrawDiffResult diffDrawLists(const std::vector<DrawNodeSummary>& before,
                             const std::vector<DrawNodeSummary>& after,
                             std::size_t beforePrims, std::size_t afterPrims);

class CheckpointStore {
public:
    static constexpr std::size_t maxEntries = 4;
    static constexpr std::size_t maxBytes = 32 * 1024 * 1024;

    struct Entry {
        std::string id;
        unsigned width{}, height{};
        float scale{1};
        std::uint64_t frameDigest{};
        std::vector<std::uint8_t> pngBytes;
        std::size_t primCount{};
        std::vector<DrawNodeSummary> drawSummaries;
        bool includeOverlays{};
    };

    // A lookup promotes the entry. Pointers survive until replacement or eviction.
    const Entry* get(std::string_view id);
    const Entry* put(Entry entry);
    std::size_t size() const noexcept { return entries_.size(); }
    std::size_t bytes() const noexcept;

private:
    std::list<Entry> entries_;
    std::uint64_t nextId_{1};
};

std::string encodeBase64(std::span<const std::uint8_t> data);

} // namespace nuski::agent
