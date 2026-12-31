// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "../desktop/cadence.h"
#include <QGuiApplication>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGSimpleRectNode>
#include <QTimer>
#include <atomic>
#ifdef _WIN32
#include "../desktop/dxgi.h"
#include <QQuickGraphicsDevice>
#include <d3d11.h>
#include <d3d12.h>
#endif

namespace {
#ifdef _WIN32
bool selectAdapter(QQuickWindow& window) {
    const auto pref = qgetenv("NUSKI_D3D12_GPU");
    if (pref.isEmpty()) return true;
    const auto order = pref == "high-performance" ? DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE
                                                  : DXGI_GPU_PREFERENCE_MINIMUM_POWER;
    Microsoft::WRL::ComPtr<IDXGIFactory6> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    for (UINT i = 0; ; ++i) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(factory->EnumAdapterByGpuPreference(i, order, IID_PPV_ARGS(&adapter)))) return false;
        if (FAILED(adapter->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
        window.setGraphicsDevice(QQuickGraphicsDevice::fromAdapter(desc.AdapterLuid.LowPart, desc.AdapterLuid.HighPart));
        return true;
    }
}

// Called on Qt's render thread once, after the graphics device exists.
std::uint64_t actualAdapter(QQuickWindow& window) {
    auto* renderer = window.rendererInterface();
    auto* device = renderer->getResource(&window, QSGRendererInterface::DeviceResource);
    if (!device) return 0;
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    if (renderer->graphicsApi() == QSGRendererInterface::Direct3D12)
        return std::bit_cast<std::uint64_t>(static_cast<ID3D12Device*>(device)->GetAdapterLuid());
#endif
    if (renderer->graphicsApi() != QSGRendererInterface::Direct3D11) return 0;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    if (FAILED(static_cast<ID3D11Device*>(device)->QueryInterface(IID_PPV_ARGS(&dxgi))) ||
        FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&desc))) return 0;
    return std::bit_cast<std::uint64_t>(desc.AdapterLuid);
}
#endif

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

bool stable(const QQuickWindow& window, QSize size, qreal scale) {
    return window.isExposed() && window.size() == size && window.devicePixelRatio() == scale;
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
    [[maybe_unused]] std::atomic<std::uint64_t> adapterId{};
    QQuickWindow window;
#ifdef _WIN32
    if (!selectAdapter(window)) return 1;
    QObject::connect(&window, &QQuickWindow::sceneGraphInitialized, &window, [&] {
        adapterId = actualAdapter(window);
    }, Qt::DirectConnection);
#endif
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
        if (!backend || !stable(window, size, scale)) return app.exit(1);
        scene.timing.tick();
        if (!scene.timing.done()) return scene.update();
        complete = true;
        auto pixels = size * scale;
#ifdef _WIN32
        scene.timing.adapterId = adapterId.load();
        scene.timing.device = desktop::adapterName(scene.timing.adapterId);
#endif
        scene.timing.report(qVersion(), backend, pixels.width(), pixels.height());
        QTimer::singleShot(1250, &app, &QCoreApplication::quit);
    }, Qt::QueuedConnection);
    window.show();
    app.exec();
    return complete ? 0 : 1;
}
