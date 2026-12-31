// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "samples.h"
#include <imgui.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_metal.h>
#define GLFW_INCLUDE_NONE
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

namespace {
CAMetalLayer* attach(GLFWwindow* window, unsigned depth) {
    NSWindow* native = glfwGetCocoaWindow(window);
    auto* layer = [CAMetalLayer layer];
    layer.device = MTLCreateSystemDefaultDevice();
    layer.maximumDrawableCount = depth;
    layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    auto space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    layer.colorspace = space;
    CGColorSpaceRelease(space);
    native.contentView.wantsLayer = YES;
    native.contentView.layer = layer;
    int w, h;
    glfwGetFramebufferSize(window, &w, &h);
    layer.drawableSize = CGSizeMake(w, h);
    return layer;
}

void buildScene(const desktop::Cadence& timing) {
    ImGui::NewFrame();
    auto* list = ImGui::GetBackgroundDrawList();
    timing.draw([&](int x, int y, int dx, int dy, std::uint32_t color) {
        list->AddRectFilled({float(x), float(y)}, {float(x + dx), float(y + dy)}, color);
    });
    ImGui::Render();
}

bool draw(CAMetalLayer* layer, id<MTLCommandQueue> queue, desktop::Cadence& timing) {
    auto& f = metal::frames[timing.frame];
    f.start = CACurrentMediaTime();
    ImGui_ImplGlfw_NewFrame();
    auto* pass = [MTLRenderPassDescriptor renderPassDescriptor];
    auto attachment = pass.colorAttachments[0];
    attachment.loadAction = MTLLoadActionClear;
    attachment.storeAction = MTLStoreActionStore;
    attachment.clearColor = MTLClearColorMake(15./255, 23./255, 33./255, 1);
    const auto before = CACurrentMediaTime();
    id<CAMetalDrawable> drawable = [layer nextDrawable];
    f.wait = CACurrentMediaTime() - before;
    if (!drawable) return false;
    attachment.texture = drawable.texture;
    ImGui_ImplMetal_NewFrame(pass);
    buildScene(timing);
    auto command = [queue commandBuffer];
    auto encoder = [command renderCommandEncoderWithDescriptor:pass];
    ImGui_ImplMetal_RenderDrawData(ImGui::GetDrawData(), command, encoder);
    [encoder endEncoding];
    [command presentDrawable:drawable];
    metal::submitted(drawable, command);
    [command commit];
    if (metal::position > timing.frame) timing.tick();
    return true;
}

bool run(GLFWwindow* window, unsigned depth) {
    auto* layer = attach(window, depth);
    auto queue = [layer.device newCommandQueue];
    if (!queue || !ImGui_ImplGlfw_InitForOther(window, true) || !ImGui_ImplMetal_Init(layer.device)) return false;
    desktop::Cadence timing;
    while (!timing.done()) {
        @autoreleasepool {
            glfwPollEvents();
            if (glfwWindowShouldClose(window) || glfwGetWindowAttrib(window, GLFW_ICONIFIED)) return false;
            if (!draw(layer, queue, timing)) return false;
        }
    }
    const auto end = glfwGetTime() + 1.25;
    while (glfwGetTime() < end) glfwWaitEventsTimeout(.05);
    timing.report(IMGUI_VERSION, "Metal", int(metal::width), int(metal::height));
    ImGui_ImplMetal_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    return metal::report(depth, IMGUI_VERSION);
}
} // namespace

int main(int argc, char** argv) {
    @autoreleasepool {
        if (argc != 2 || !glfwInit()) return 1;
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
        auto* window = glfwCreateWindow(probe::width, probe::height, "Dear ImGui | Metal", nullptr, nullptr);
        if (!window) return 2;
        ImGui::CreateContext();
        ImGui::GetIO().IniFilename = nullptr;
        const bool ok = run(window, std::string_view(argv[1]) == "two" ? 2 : 3);
        ImGui::DestroyContext();
        glfwDestroyWindow(window);
        glfwTerminate();
        return ok ? 0 : 3;
    }
}
