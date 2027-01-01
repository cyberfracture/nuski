// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/app_icon.h>
#include <nuski/core/fs.h>
#include <nuski/ui/ui_context.h>
#include <nuski/window/window.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <utility>

namespace nuski::ui {
namespace fs = std::filesystem;

gfx::Image loadIconImage(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return {};
    const auto count = fs::file_size(path, ec);
    if (ec || !count || count > 2 * 1024 * 1024) return {};
    std::ifstream input(path, std::ios::binary);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(count));
    if (!input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(count))) return {};
    auto image = gfx::decodeImage(bytes, 1024, 1024 * 1024);
    return image ? std::move(*image) : gfx::Image{};
}

namespace {

gfx::Image variant(const fs::path& assets, const std::string& name, unsigned side) {
    const auto n = std::to_string(side);
    const auto hicolor = assets.parent_path() / "icons/hicolor" / (n + "x" + n) / "apps";
    for (const auto& path : {assets / "icons" / (n + ".png"), assets / (name + "-" + n + ".png"),
                             hicolor / (name + ".png")}) {
        auto image = loadIconImage(path);
        if (image.width == side && image.height == side) return image;
    }
    return {};
}

bool validName(std::string_view name) {
    return !name.empty() && std::ranges::all_of(name, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
               (c >= 'A' && c <= 'Z') || c == '-' || c == '_' || c == '.';
    });
}

} // namespace

void AppIcon::load(const fs::path& assets, std::string name) {
    sizes_.clear();
    if (assets.empty() || !validName(name)) return;
    // Each load can have different pixel data, even for the same application.
    key_ = "app-icon/" + name + "/" + core::uuidV4() + "/";
    for (unsigned side : {16, 20, 22, 24, 32, 40, 48, 64, 96, 128, 192, 256, 512}) {
        auto image = variant(assets, name, side);
        if (image.width) sizes_.push_back(std::move(image));
    }
    if (!sizes_.empty()) return;
    auto fallback = loadIconImage(assets / (name + ".png"));
    if (fallback.width && fallback.width == fallback.height) sizes_.push_back(std::move(fallback));
}

void AppIcon::apply(UiContext& context) const {
    if (context.window) context.window->setIcon(sizes_);
}

const gfx::Image& AppIcon::image(unsigned pixels) const noexcept {
    static const gfx::Image empty;
    for (const auto& raster : sizes_) {
        if (raster.width >= pixels) return raster;
    }
    return sizes_.empty() ? empty : sizes_.back();
}

void AppIcon::draw(gfx::Painter& painter, UiContext& context, gfx::RectF box) const {
    if (sizes_.empty()) return;
    const auto dst = context.physical(box);
    const auto side = std::max(dst.width, dst.height);
    if (!(side > 0) || !std::isfinite(side)) return;
    const auto& best = image(static_cast<unsigned>(std::ceil(std::min(side, 1024.f))));
    if (auto sprite = context.sprites.get(key_ + std::to_string(best.width), best))
        painter.drawSprite(dst, *sprite);
}

} // namespace nuski::ui
