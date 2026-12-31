// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "probe.h"

#include <nuski/core/version.h>
#include <nuski/gfx/painter.h>
#include <nuski/gfx/software_backend.h>
#include <stdexcept>

namespace {
using namespace nuski::gfx;

struct Surface {
    DrawList list;
    SoftwareBackend backend;
    SkylineAtlas masks{AtlasFormat::R8}, sprites{AtlasFormat::RGBA8};

    Surface() {
        if (!backend.resize(probe::width, probe::height, FramebufferFormat::RGBA8))
            throw std::runtime_error("Framebuffer allocation failed");
    }

    const unsigned char* draw(int count, int phase) {
        list.clear();
        Painter painter(list);
        probe::scene(count, phase, [&](int x, int y, int w, int h, std::uint32_t color) {
            painter.fillRoundedRect({float(x), float(y), float(w), float(h)}, {}, Rgba8::unpack(color));
        });
        backend.render(list, masks, sprites, Rgba8::unpack(probe::clear));
        return backend.pixels().data();
    }
};
} // namespace

int main() {
    return probe::run<Surface>(nuski::core::versionString());
}
