// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gfx/painter.h>

namespace nuski::gfx::detail {

// A range is always a balanced subtree. Record every push, including intern hits
// and empty clips, so a changed sibling can introduce or remove any clip IDs.
struct DrawReplay {
    struct Position {
        std::size_t prim{}, clip{};
    };

    std::vector<std::uint16_t> previous, current, remap;

    void begin(Painter& p, const DrawList& source, bool reuse) {
        current.swap(previous);
        current.clear();
        if (reuse) remap.assign(source.clips_.size(), 0);
        p.clipLog_ = &current;
    }

    static void end(Painter& p) { p.clipLog_ = nullptr; }

    bool parentClip(const Painter& p, RectF& bounds) const {
        if (p.clipLog_ != &current) return false;
        auto& list = p.list_;
        const auto id = list.stack_.back();
        if (id == DrawList::emptyClip || list.clipHasRoundedAncestor(id)) return false;
        bounds = list.clipBounds(id);
        return true;
    }

    Position position(const Painter& p) const {
        return {p.list_.prims_.size(), current.size()};
    }

    std::uint16_t importClip(DrawList& dest, const DrawList& src, std::uint16_t id) {
        if (id == DrawList::emptyClip || !id) return id;
        auto& result = remap[id];
        if (!result) {
            const auto parent = importClip(dest, src, src.parents_[id]);
            result = dest.internClip(src.clips_[id], src.bounds_[id], parent);
        }
        return result;
    }

    void append(Painter& p, const DrawList& src, Position first, Position last) {
        auto& dest = p.list_;
        for (auto i = first.clip; i < last.clip; ++i)
            current.push_back(importClip(dest, src, previous[i]));
        const auto start = dest.prims_.size();
        dest.prims_.insert(dest.prims_.end(), src.prims_.begin() + first.prim,
                          src.prims_.begin() + last.prim);
        for (auto i = start; i < dest.prims_.size(); ++i) {
            auto& id = dest.prims_[i].clip_id;
            id = remap[id];
        }
    }
};

} // namespace nuski::gfx::detail
