// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "../probe.h"

#include <algorithm>
#include <imgui.h>
#include <stdexcept>
#include <vector>

namespace {
// Minimal CPU backend for this opaque, integer-aligned quad workload only.
// Consume the indexed output of ImGui::Render(), never the original scene.
struct Surface {
    std::vector<ImU32> pixels = std::vector<ImU32>(probe::width * probe::height);

    Surface() {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(probe::width, probe::height);
        io.Fonts->Build();
    }
    ~Surface() { ImGui::DestroyContext(); }

    void raster(const ImDrawList& list) {
        if (list.IdxBuffer.Size % 6) throw std::runtime_error("Expected quads");
        for (int i = 0; i < list.IdxBuffer.Size; i += 6) {
            const auto& a = list.VtxBuffer[list.IdxBuffer[i]];
            const auto& b = list.VtxBuffer[list.IdxBuffer[i + 2]];
            for (int y = int(a.pos.y); y < int(b.pos.y); ++y) {
                auto* row = pixels.data() + y * probe::width;
                std::fill(row + int(a.pos.x), row + int(b.pos.x), a.col);
            }
        }
    }

    const unsigned char* draw(int count, int phase) {
        ImGui::NewFrame();
        auto* list = ImGui::GetBackgroundDrawList();
        probe::scene(count, phase, [&](int x, int y, int w, int h, std::uint32_t color) {
            list->AddRectFilled({float(x), float(y)}, {float(x + w), float(y + h)}, color);
        });
        ImGui::Render();
        std::fill(pixels.begin(), pixels.end(), probe::clear);
        for (const auto* commands : ImGui::GetDrawData()->CmdLists) raster(*commands);
        return reinterpret_cast<const unsigned char*>(pixels.data());
    }
};
} // namespace

int main() {
    return probe::run<Surface>(IMGUI_VERSION);
}
