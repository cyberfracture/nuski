// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/ui/widget.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace nuski::ui {

using NodeId = std::uint64_t;
inline constexpr NodeId kInvalidNodeId = 0;
inline constexpr NodeId kVirtualNodeBit = std::uint64_t{1} << 63;
inline constexpr NodeId kVirtualCellBit = std::uint64_t{1} << 62;

constexpr NodeId makeVirtualNodeId(std::uint32_t ownerSlot, std::uint32_t row) noexcept {
    return kVirtualNodeBit | (static_cast<NodeId>(ownerSlot & 0x7FFFFFFFu) << 32) |
           static_cast<NodeId>(row);
}

constexpr NodeId makeVirtualCellNodeId(std::uint32_t ownerSlot, std::uint32_t row,
                                       std::uint32_t col) noexcept {
    return kVirtualNodeBit | kVirtualCellBit |
           (static_cast<NodeId>(ownerSlot & 0x3FFFFFFFu) << 32) |
           ((static_cast<NodeId>(col & 0xFFFu)) << 20) |
           static_cast<NodeId>(row & 0xFFFFFu);
}

constexpr bool isVirtualNodeId(NodeId id) noexcept {
    return (id & kVirtualNodeBit) != 0;
}

constexpr bool isVirtualCellNodeId(NodeId id) noexcept {
    return (id & (kVirtualNodeBit | kVirtualCellBit)) == (kVirtualNodeBit | kVirtualCellBit);
}

enum class SemanticAction : std::uint32_t {
    None = 0,
    Click = 1u << 0,
    Focus = 1u << 1,
    Toggle = 1u << 2,
    Select = 1u << 3,
    Expand = 1u << 4,
    Collapse = 1u << 5,
    Increment = 1u << 6,
    Decrement = 1u << 7,
    SetValue = 1u << 8,
    SetTextSelection = 1u << 9,
    ScrollIntoView = 1u << 10,
};

constexpr std::uint32_t actionBit(SemanticAction action) noexcept {
    return static_cast<std::uint32_t>(action);
}

struct A11yRangeValue {
    double value{};
    double min{};
    double max{};
    double step{1.0};

    bool operator==(const A11yRangeValue&) const = default;
};

struct A11yTextRange {
    std::size_t startByte{};
    std::size_t endByte{};
    bool bold{false};
    bool italic{false};
    bool underline{false};
    bool code{false};
    bool link{false};

    bool operator==(const A11yTextRange&) const = default;
};

struct A11yTextInfo {
    std::size_t caretByte{};
    std::size_t anchorByte{};
    std::size_t lengthBytes{};
    bool password{false};
    bool readOnly{false};
    bool multiline{false};
    std::vector<A11yTextRange> ranges{}; // Half-open UTF-8 byte ranges in A11yNode::value.

    bool operator==(const A11yTextInfo&) const = default;
};

struct A11yTableCellInfo {
    std::uint32_t rowIndex{};
    std::uint32_t colIndex{};
    std::uint32_t rowSpan{1};
    std::uint32_t colSpan{1};
    std::string headerText;
    bool multiSelected{false};

    bool operator==(const A11yTableCellInfo&) const = default;
};

struct A11yAnnouncement {
    NodeId sourceId{kInvalidNodeId};
    std::string title;
    std::string detail;
    bool polite{true};
};

struct A11yNode {
    NodeId id{kInvalidNodeId};
    NodeId parentId{kInvalidNodeId};
    std::vector<NodeId> children;
    std::string semanticId;
    SemanticRole role{SemanticRole::Panel};
    std::string name;
    std::string description;
    std::string value; // Scrubbed to empty for password inputs.
    SemanticStates states{};
    std::uint32_t actions{};
    RectF bounds{};
    RectF clippedBounds{};
    std::optional<A11yRangeValue> range;
    std::optional<A11yTextInfo> text;
    std::uint32_t posInSet{};
    std::uint32_t setSize{};
    std::uint32_t level{};
    std::string rowKey;
    bool textTruncated{false};
    bool sensitive{false};
    std::optional<A11yTableCellInfo> tableCell{};
};

struct SemanticSnapshot {
    std::uint64_t windowGeneration{1};
    std::uint64_t revision{};
    std::uint64_t layoutRevision{};
    NodeId rootId{kInvalidNodeId};
    NodeId focusedId{kInvalidNodeId};
    std::vector<A11yNode> nodes; // Preorder traversal.

    const A11yNode* find(NodeId id) const noexcept {
        for (const auto& node : nodes) {
            if (node.id == id) return &node;
        }
        return nullptr;
    }
};

struct SemanticDelta {
    std::uint64_t baseRevision{};
    std::uint64_t nextRevision{};
    std::vector<A11yNode> upserts;
    std::vector<NodeId> removed;
    std::optional<NodeId> focusedId;
    std::vector<A11yAnnouncement> announcements;
};

struct SemanticActionRequest {
    std::uint64_t windowGeneration{};
    std::uint64_t expectedRevision{};
    NodeId targetId{kInvalidNodeId};
    SemanticAction action{SemanticAction::None};
    std::string stringArg;
    double numberArg{};
    std::size_t selAnchor{};
    std::size_t selCaret{};
};

using SemanticActionDispatcher = std::function<bool(const SemanticActionRequest&)>;

class SemanticSnapshotObserver : public WeakAnchor {
public:
    virtual ~SemanticSnapshotObserver() = default;
    // delta is null on initial attach or full resynchronization.
    virtual void onSnapshot(const std::shared_ptr<const SemanticSnapshot>& snapshot,
                            const SemanticDelta* delta) = 0;
};

} // namespace nuski::ui
