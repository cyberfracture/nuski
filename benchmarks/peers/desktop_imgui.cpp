// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "../desktop/cadence.h"
#include <imgui.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_opengl3.h>
#define GL_SILENCE_DEPRECATION
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cctype>
#include <string>

namespace {
bool supported() {
    const auto* renderer = glGetString(GL_RENDERER);
    if (!renderer) return false;
    std::string name(reinterpret_cast<const char*>(renderer));
    std::cerr << "OpenGL renderer: " << name << '\n';
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    for (auto id : {"llvmpipe", "softpipe", "swiftshader", "gdi generic", "software rasterizer"})
        if (name.find(id) != name.npos) return false;
    return true;
}

bool run(GLFWwindow* window) {
    int width, height;
    glfwGetFramebufferSize(window, &width, &height);
    desktop::Cadence timing;
    while (!timing.done()) {
        glfwPollEvents();
        int w, h;
        glfwGetFramebufferSize(window, &w, &h);
        if (glfwWindowShouldClose(window) || glfwGetWindowAttrib(window, GLFW_ICONIFIED) ||
            w != width || h != height || width <= 0 || height <= 0) return false;
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
        auto* list = ImGui::GetBackgroundDrawList();
        const auto size = ImGui::GetIO().DisplaySize;
        const float sx = size.x / probe::width, sy = size.y / probe::height;
        timing.draw([&](int x, int y, int dx, int dy, std::uint32_t color) {
            list->AddRectFilled({x * sx, y * sy}, {(x + dx) * sx, (y + dy) * sy}, color);
        });
        ImGui::Render();
        glViewport(0, 0, width, height);
        glClearColor(15.f / 255, 23.f / 255, 33.f / 255, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
        timing.tick();
    }
    timing.report(IMGUI_VERSION, "OpenGL", width, height);
    const auto end = glfwGetTime() + 1.25;
    while (glfwGetTime() < end) glfwWaitEventsTimeout(0.1);
    return true;
}
} // namespace

int main() {
    if (!glfwInit()) return 1;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
    auto* window = glfwCreateWindow(probe::width, probe::height, "Dear ImGui | Desktop benchmark", nullptr, nullptr);
    if (!window) return 1;
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);
    if (!supported()) return 1;
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    if (!ImGui_ImplGlfw_InitForOpenGL(window, true) || !ImGui_ImplOpenGL3_Init("#version 150")) return 1;
    const bool ok = run(window);
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return ok ? 0 : 1;
}
