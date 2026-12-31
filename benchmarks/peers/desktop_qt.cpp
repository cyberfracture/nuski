// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "../desktop/cadence.h"
#include <QGuiApplication>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGSimpleRectNode>
#include <QTimer>
#include <atomic>

namespace {
const char* api(QSGRendererInterface::GraphicsApi type) {
    switch (type) {
    case QSGRendererInterface::OpenGL: return "OpenGL";
    case QSGRendererInterface::Vulkan: return "Vulkan";
    case QSGRendererInterface::Metal: return "Metal";
    case QSGRendererInterface::Direct3D11: return "D3D11";
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    case QSGRendererInterface::Direct3D12: return "D3D12";
#endif
    default: return nullptr;
    }
}

struct Scene final : QQuickItem {
    desktop::Cadence timing;
    std::atomic<int> rendered{-1};
    explicit Scene(QQuickWindow& window) : QQuickItem(window.contentItem()) {
        setFlag(ItemHasContents);
        setSize({probe::width, probe::height});
    }

    QSGNode* updatePaintNode(QSGNode* root, UpdatePaintNodeData*) override {
        if (!root) root = new QSGNode;
        auto* node = root->firstChild();
        timing.draw([&](int x, int y, int w, int h, std::uint32_t rgba) {
            auto* rect = static_cast<QSGSimpleRectNode*>(node);
            if (!rect) {
                rect = new QSGSimpleRectNode;
                root->appendChildNode(rect);
            }
            rect->setRect(x, y, w, h);
            rect->setColor(QColor(rgba & 255, (rgba >> 8) & 255, (rgba >> 16) & 255));
            node = rect->nextSibling();
        });
        rendered = timing.frame;
        return root;
    }
};
} // namespace

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    QQuickWindow window;
    window.setTitle("Qt Quick | Desktop benchmark");
    window.resize(probe::width, probe::height);
    window.setColor(QColor(15, 23, 33));
    Scene scene(window);
    const auto size = window.size();
    const auto scale = window.devicePixelRatio();
    bool complete = false;
    QObject::connect(&window, &QQuickWindow::frameSwapped, &scene, [&] {
        if (complete || scene.rendered != scene.timing.frame) return;
        auto* backend = api(window.rendererInterface()->graphicsApi());
        if (!backend || !window.isExposed() || scale != window.devicePixelRatio() || window.size() != size)
            return app.exit(1);
        scene.timing.tick();
        if (!scene.timing.done()) return scene.update();
        complete = true;
        auto pixels = size * scale;
        scene.timing.report(qVersion(), backend, pixels.width(), pixels.height());
        QTimer::singleShot(1250, &app, &QCoreApplication::quit);
    }, Qt::QueuedConnection);
    window.show();
    app.exec();
    return complete ? 0 : 1;
}
