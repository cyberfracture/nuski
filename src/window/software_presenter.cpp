#include <nuski/window/window.h>
#include <nuski/gfx/software_backend.h>

namespace nuski::window {
namespace {

struct Surface {
    NativeSurfaceHandle handle;
    WeakRef<Window> owner;

    bool matches(const NativeSurfaceHandle& other) const {
        return handle.kind == other.kind && handle.display == other.display &&
               handle.surface == other.surface && handle.windowId == other.windowId;
    }
};

// Handles remain pure native PODs. Resolve once on the owning event thread so a
// stale presenter can never send a frame to a reused native handle.
thread_local std::vector<Surface> surfaces;

class SoftwarePresenter final : public Presenter {
public:
    explicit SoftwarePresenter(const NativeSurfaceHandle& handle)
        : headless_(handle.kind == SurfaceKind::Headless) {
        for (const auto& surface : surfaces) {
            if (surface.matches(handle)) owner_ = surface.owner;
        }
        resize(handle.widthPx, handle.heightPx, handle.scale);
    }

    std::string_view backendName() const noexcept override { return "software"; }
    bool isGpu() const noexcept override { return false; }

    bool resize(unsigned w, unsigned h, float scale) override {
        if (!std::isfinite(scale) || scale <= 0) return false;
        return backend_.resize(w, h, headless_ ? gfx::FramebufferFormat::RGBA8
                                               : gfx::FramebufferFormat::BGRA8);
    }

    PresentResult present(const gfx::DrawList& list, gfx::SkylineAtlas& masks,
                          gfx::SkylineAtlas& sprites, gfx::Rgba8 clear) override {
        if (backend_.pixels().empty()) return {};
        backend_.render(list, masks, sprites, clear);
        bool ok = headless_;
        owner_.invoke([&](Window& window) {
            ok = window.commitSoftwarePixels(backend_.pixels(), backend_.width(), backend_.height());
        });
        return {ok, false, backend_.frameDigest()};
    }

    bool readbackRgba(std::vector<std::uint8_t>& out, unsigned& w, unsigned& h) const override {
        w = backend_.width();
        h = backend_.height();
        auto bytes = backend_.pixels();
        out.assign(bytes.begin(), bytes.end());
        if (backend_.format() == gfx::FramebufferFormat::BGRA8) {
            for (std::size_t i = 0; i < out.size(); i += 4) std::swap(out[i], out[i + 2]);
        }
        return !out.empty();
    }

private:
    bool headless_;
    WeakRef<Window> owner_;
    gfx::SoftwareBackend backend_;
};
} // namespace

namespace detail {
void registerSurface(NativeSurfaceHandle handle, WeakRef<Window> owner) {
    std::erase_if(surfaces, [](const Surface& s) { return !s.owner.alive(); });
    surfaces.push_back({handle, owner});
}
} // namespace detail

std::unique_ptr<Presenter> createSoftwarePresenter(const NativeSurfaceHandle& handle) {
    return std::make_unique<SoftwarePresenter>(handle);
}
} // namespace nuski::window
