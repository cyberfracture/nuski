// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <vector>

namespace {

constexpr uint32_t kWidth = 420;
constexpr uint32_t kHeight = 560;

double nowMs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) * 1000.0 + static_cast<double>(ts.tv_nsec) / 1e6;
}

long readProcKb(const char *key) {
    FILE *f = std::fopen("/proc/self/status", "r");
    if (!f)
        return -1;
    char line[256]{};
    long value = -1;
    const size_t keyLen = std::strlen(key);
    while (std::fgets(line, sizeof(line), f)) {
        if (std::strncmp(line, key, keyLen) == 0) {
            value = std::strtol(line + keyLen, nullptr, 10);
            break;
        }
    }
    std::fclose(f);
    return value;
}

// --- Minimal Wayland client C ABI (zero link-time dep; runtime dlopen libwayland-client.so.0) ---
struct wl_display;
struct wl_proxy;
struct wl_interface;
struct wl_message {
    const char *name;
    const char *signature;
    const wl_interface **types;
};
struct wl_interface {
    const char *name;
    int version;
    int method_count;
    const wl_message *methods;
    int event_count;
    const wl_message *events;
};

struct WlApi {
    void *lib = nullptr;
    wl_display *(*connect)(const char *) = nullptr;
    void (*disconnect)(wl_display *) = nullptr;
    int (*roundtrip)(wl_display *) = nullptr;
    int (*dispatch)(wl_display *) = nullptr;
    int (*flush)(wl_display *) = nullptr;
    int (*get_error)(wl_display *) = nullptr;
    wl_proxy *(*marshal_flags)(wl_proxy *, uint32_t, const wl_interface *, uint32_t, uint32_t, ...) = nullptr;
    int (*add_listener)(wl_proxy *, void (**)(void), void *) = nullptr;
    uint32_t (*get_version)(wl_proxy *) = nullptr;
    void (*destroy)(wl_proxy *) = nullptr;
    const wl_interface *registry_iface = nullptr;
    const wl_interface *compositor_iface = nullptr;
    const wl_interface *shm_iface = nullptr;
    const wl_interface *shm_pool_iface = nullptr;
    const wl_interface *surface_iface = nullptr;
    const wl_interface *buffer_iface = nullptr;
    const wl_interface *callback_iface = nullptr;
};

struct SymEntry {
    const char *name;
    void *slot;
};

template <typename T> SymEntry sym(const char *name, T &out) {
    return {name, static_cast<void *>(&out)};
}

bool loadSymTable(void *lib, const SymEntry *entries, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        void *p = dlsym(lib, entries[i].name);
        if (!p)
            return false;
        std::memcpy(entries[i].slot, &p, sizeof(p));
    }
    return true;
}

bool loadWayland(WlApi &api) {
    api.lib = dlopen("libwayland-client.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!api.lib)
        return false;
    const SymEntry table[] = {
        sym("wl_display_connect", api.connect),
        sym("wl_display_disconnect", api.disconnect),
        sym("wl_display_roundtrip", api.roundtrip),
        sym("wl_display_dispatch", api.dispatch),
        sym("wl_display_flush", api.flush),
        sym("wl_display_get_error", api.get_error),
        sym("wl_proxy_marshal_flags", api.marshal_flags),
        sym("wl_proxy_add_listener", api.add_listener),
        sym("wl_proxy_get_version", api.get_version),
        sym("wl_proxy_destroy", api.destroy),
        sym("wl_registry_interface", api.registry_iface),
        sym("wl_compositor_interface", api.compositor_iface),
        sym("wl_shm_interface", api.shm_iface),
        sym("wl_shm_pool_interface", api.shm_pool_iface),
        sym("wl_surface_interface", api.surface_iface),
        sym("wl_buffer_interface", api.buffer_iface),
        sym("wl_callback_interface", api.callback_iface),
    };
    return loadSymTable(api.lib, table, sizeof(table) / sizeof(table[0]));
}

// Stable xdg-shell protocol interface definitions
extern const wl_interface kXdgSurfaceIface;
extern const wl_interface kXdgToplevelIface;
static const wl_interface *kNullTypes[4] = {nullptr, nullptr, nullptr, nullptr};
static const wl_interface *kGetXdgSurfTypes[2] = {&kXdgSurfaceIface, nullptr};
static const wl_interface *kGetToplevelTypes[1] = {&kXdgToplevelIface};

static const wl_message kXdgWmBaseRequests[] = {
    {"destroy", "", kNullTypes},
    {"create_positioner", "n", kNullTypes},
    {"get_xdg_surface", "no", kGetXdgSurfTypes},
    {"pong", "u", kNullTypes},
};
static const wl_message kXdgWmBaseEvents[] = {{"ping", "u", kNullTypes}};
static const wl_interface kXdgWmBaseIface = {"xdg_wm_base", 6, 4, kXdgWmBaseRequests, 1, kXdgWmBaseEvents};

static const wl_message kXdgSurfaceRequests[] = {
    {"destroy", "", kNullTypes},
    {"get_toplevel", "n", kGetToplevelTypes},
    {"get_popup", "n?oo", kNullTypes},
    {"set_window_geometry", "iiii", kNullTypes},
    {"ack_configure", "u", kNullTypes},
};
static const wl_message kXdgSurfaceEvents[] = {{"configure", "u", kNullTypes}};
const wl_interface kXdgSurfaceIface = {"xdg_surface", 6, 5, kXdgSurfaceRequests, 1, kXdgSurfaceEvents};

static const wl_message kXdgToplevelRequests[] = {
    {"destroy", "", kNullTypes},
    {"set_parent", "?o", kNullTypes},
    {"set_title", "s", kNullTypes},
    {"set_app_id", "s", kNullTypes},
};
static const wl_message kXdgToplevelEvents[] = {
    {"configure", "iia", kNullTypes},
    {"close", "", kNullTypes},
    {"configure_bounds", "4ii", kNullTypes},
    {"wm_capabilities", "5a", kNullTypes},
};
const wl_interface kXdgToplevelIface = {"xdg_toplevel", 6, 4, kXdgToplevelRequests, 4, kXdgToplevelEvents};

struct WaylandState {
    WlApi api{};
    wl_display *display = nullptr;
    wl_proxy *registry = nullptr;
    wl_proxy *compositor = nullptr;
    wl_proxy *shm = nullptr;
    wl_proxy *wmBase = nullptr;
    wl_proxy *surface = nullptr;
    wl_proxy *xdgSurface = nullptr;
    wl_proxy *toplevel = nullptr;
    bool configured = false;
    bool frameDone = false;
    uint32_t configureSerial = 0;
};

void onRegistryGlobal(void *data, wl_proxy *reg, uint32_t name, const char *iface, uint32_t version) {
    auto *st = static_cast<WaylandState *>(data);
    if (std::strcmp(iface, "wl_compositor") == 0) {
        const uint32_t v = version < 4 ? version : 4;
        st->compositor = st->api.marshal_flags(reg, 0, st->api.compositor_iface, v, 0, name, iface, v, nullptr);
    } else if (std::strcmp(iface, "wl_shm") == 0) {
        st->shm = st->api.marshal_flags(reg, 0, st->api.shm_iface, 1, 0, name, iface, 1, nullptr);
    } else if (std::strcmp(iface, "xdg_wm_base") == 0) {
        const uint32_t v = version < 2 ? version : 2;
        st->wmBase = st->api.marshal_flags(reg, 0, &kXdgWmBaseIface, v, 0, name, iface, v, nullptr);
    }
}
void onRegistryRemove(void *, wl_proxy *, uint32_t) {}
void onWmPing(void *data, wl_proxy *wm, uint32_t serial) {
    auto *st = static_cast<WaylandState *>(data);
    st->api.marshal_flags(wm, 3, nullptr, st->api.get_version(wm), 0, serial);
}
void onXdgConfigure(void *data, wl_proxy *xs, uint32_t serial) {
    auto *st = static_cast<WaylandState *>(data);
    st->configureSerial = serial;
    st->api.marshal_flags(xs, 4, nullptr, st->api.get_version(xs), 0, serial);
    st->configured = true;
}
void onToplevelConfigure(void *, wl_proxy *, int32_t, int32_t, void *) {}
void onToplevelClose(void *, wl_proxy *) {}
void onToplevelBounds(void *, wl_proxy *, int32_t, int32_t) {}
void onToplevelCaps(void *, wl_proxy *, void *) {}
void onFrameDone(void *data, wl_proxy *cb, uint32_t) {
    auto *st = static_cast<WaylandState *>(data);
    st->frameDone = true;
    st->api.destroy(cb);
}

bool initWaylandWindow(WaylandState &st) {
    if (!loadWayland(st.api))
        return false;
    st.display = st.api.connect(nullptr);
    if (!st.display)
        return false;
    auto *dispProxy = reinterpret_cast<wl_proxy *>(st.display);
    st.registry = st.api.marshal_flags(dispProxy, 1, st.api.registry_iface, 1, 0, nullptr);
    static void (*regListener[])(void) = {
        reinterpret_cast<void (*)(void)>(onRegistryGlobal),
        reinterpret_cast<void (*)(void)>(onRegistryRemove),
    };
    st.api.add_listener(st.registry, regListener, &st);
    st.api.roundtrip(st.display);
    if (!st.compositor || !st.shm || !st.wmBase)
        return false;
    static void (*wmListener[])(void) = {reinterpret_cast<void (*)(void)>(onWmPing)};
    st.api.add_listener(st.wmBase, wmListener, &st);
    st.surface = st.api.marshal_flags(st.compositor, 0, st.api.surface_iface, st.api.get_version(st.compositor), 0, nullptr);
    st.xdgSurface = st.api.marshal_flags(st.wmBase, 2, &kXdgSurfaceIface, st.api.get_version(st.wmBase), 0, nullptr, st.surface);
    static void (*xsListener[])(void) = {reinterpret_cast<void (*)(void)>(onXdgConfigure)};
    st.api.add_listener(st.xdgSurface, xsListener, &st);
    st.toplevel = st.api.marshal_flags(st.xdgSurface, 1, &kXdgToplevelIface, st.api.get_version(st.xdgSurface), 0, nullptr);
    static void (*tlListener[])(void) = {
        reinterpret_cast<void (*)(void)>(onToplevelConfigure),
        reinterpret_cast<void (*)(void)>(onToplevelClose),
        reinterpret_cast<void (*)(void)>(onToplevelBounds),
        reinterpret_cast<void (*)(void)>(onToplevelCaps),
    };
    st.api.add_listener(st.toplevel, tlListener, &st);
    st.api.marshal_flags(st.toplevel, 2, nullptr, st.api.get_version(st.toplevel), 0, "Nuski Spike");
    st.api.marshal_flags(st.surface, 6, nullptr, st.api.get_version(st.surface), 0); // commit empty
    while (!st.configured && st.api.dispatch(st.display) >= 0) {}
    return st.configured;
}

float sdRoundedBox(float px, float py, float cx, float cy, float hx, float hy, float r) {
    const float qx = std::fabs(px - cx) - hx + r;
    const float qy = std::fabs(py - cy) - hy + r;
    const float ox = qx > 0.0f ? qx : 0.0f;
    const float oy = qy > 0.0f ? qy : 0.0f;
    const float inside = qx > qy ? qx : qy;
    return std::sqrt(ox * ox + oy * oy) + (inside < 0.0f ? inside : 0.0f) - r;
}

void drawSdfCard(uint32_t *pixels, uint32_t w, uint32_t h, uint32_t y0, uint32_t y1) {
    const float cx = static_cast<float>(w) * 0.5f;
    const float cy = (static_cast<float>(y0) + static_cast<float>(y1)) * 0.5f;
    const float hx = static_cast<float>(w) * 0.5f - 16.0f;
    const float hy = (static_cast<float>(y1 - y0)) * 0.5f;
    for (uint32_t y = y0; y < y1 && y < h; ++y) {
        for (uint32_t x = 14; x + 14 < w; ++x) {
            const float d = sdRoundedBox(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, cx, cy, hx, hy, 8.0f);
            const float a = std::fmax(0.0f, std::fmin(1.0f, 0.5f - d));
            if (a > 0.0f) {
                const uint32_t c = static_cast<uint32_t>(36.0f + a * 20.0f);
                pixels[y * w + x] = 0xFF000000u | (c << 16) | ((c + 4u) << 8) | (c + 12u);
            }
        }
    }
}

void renderSwFrame(uint32_t *pixels, uint32_t w, uint32_t h) {
    const uint32_t total = w * h;
    for (uint32_t i = 0; i < total; ++i)
        pixels[i] = 0xFF1A1D24u;
    for (uint32_t row = 0; row < 8; ++row)
        drawSdfCard(pixels, w, h, 24u + row * 64u, 24u + row * 64u + 52u);
}

struct ShmBuffer {
    int fd = -1;
    uint32_t *pixels = nullptr;
    size_t bytes = 0;
    wl_proxy *pool = nullptr;
    wl_proxy *buffer = nullptr;
};

bool commitShmFrame(WaylandState &st, ShmBuffer &buf) {
    buf.bytes = static_cast<size_t>(kWidth) * kHeight * 4;
    buf.fd = memfd_create("nuski-spike", MFD_CLOEXEC);
    if (buf.fd < 0 || ftruncate(buf.fd, static_cast<off_t>(buf.bytes)) != 0)
        return false;
    buf.pixels = static_cast<uint32_t *>(mmap(nullptr, buf.bytes, PROT_READ | PROT_WRITE, MAP_SHARED, buf.fd, 0));
    if (buf.pixels == MAP_FAILED)
        return false;
    renderSwFrame(buf.pixels, kWidth, kHeight);
    buf.pool = st.api.marshal_flags(st.shm, 0, st.api.shm_pool_iface, 1, 0, nullptr, buf.fd, static_cast<int32_t>(buf.bytes));
    buf.buffer = st.api.marshal_flags(buf.pool, 0, st.api.buffer_iface, 1, 0, nullptr, 0, static_cast<int32_t>(kWidth),
                                      static_cast<int32_t>(kHeight), static_cast<int32_t>(kWidth * 4), 1u /* XRGB8888 */);
    wl_proxy *cb = st.api.marshal_flags(st.surface, 3, st.api.callback_iface, 1, 0, nullptr);
    static void (*cbListener[])(void) = {reinterpret_cast<void (*)(void)>(onFrameDone)};
    st.api.add_listener(cb, cbListener, &st);
    st.api.marshal_flags(st.surface, 1, nullptr, st.api.get_version(st.surface), 0, buf.buffer, 0, 0); // attach
    st.api.marshal_flags(st.surface, 9, nullptr, st.api.get_version(st.surface), 0, 0, 0, static_cast<int32_t>(kWidth),
                         static_cast<int32_t>(kHeight)); // damage_buffer
    st.api.marshal_flags(st.surface, 6, nullptr, st.api.get_version(st.surface), 0); // commit
    st.api.flush(st.display);
    return st.api.get_error(st.display) == 0;
}

void destroyShmBuffer(WaylandState &st, ShmBuffer &buf) {
    if (buf.buffer)
        st.api.marshal_flags(buf.buffer, 0, nullptr, 1, 1); // destroy flag
    if (buf.pool)
        st.api.marshal_flags(buf.pool, 1, nullptr, 1, 1);
    if (buf.pixels && buf.pixels != MAP_FAILED)
        munmap(buf.pixels, buf.bytes);
    if (buf.fd >= 0)
        close(buf.fd);
    buf = {};
}

// --- Minimal Vulkan 1.1 C ABI (zero link-time dep; runtime dlopen libvulkan.so.1) ---
using VkInstance = void *;
using VkPhysicalDevice = void *;
using VkDevice = void *;
using VkQueue = void *;
using VkCommandPool = uint64_t;
using VkCommandBuffer = void *;
using VkSurfaceKHR = uint64_t;
using VkSwapchainKHR = uint64_t;
using VkImage = uint64_t;
using VkSemaphore = uint64_t;
using VkFence = uint64_t;
using VkResult = int32_t;
using VkBool32 = uint32_t;
using PFN_vkVoidFunction = void (*)(void);

constexpr int32_t VK_STRUCTURE_TYPE_APPLICATION_INFO = 0;
constexpr int32_t VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO = 1;
constexpr int32_t VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO = 2;
constexpr int32_t VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO = 3;
constexpr int32_t VK_STRUCTURE_TYPE_SUBMIT_INFO = 4;
constexpr int32_t VK_STRUCTURE_TYPE_FENCE_CREATE_INFO = 8;
constexpr int32_t VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO = 9;
constexpr int32_t VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO = 39;
constexpr int32_t VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO = 40;
constexpr int32_t VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO = 42;
constexpr int32_t VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER = 45;
constexpr int32_t VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR = 1000001000;
constexpr int32_t VK_STRUCTURE_TYPE_PRESENT_INFO_KHR = 1000001001;
constexpr int32_t VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR = 1000006000;

struct VkApplicationInfo {
    int32_t sType; const void *pNext; const char *pApplicationName; uint32_t applicationVersion;
    const char *pEngineName; uint32_t engineVersion; uint32_t apiVersion;
};
struct VkInstanceCreateInfo {
    int32_t sType; const void *pNext; uint32_t flags; const VkApplicationInfo *pApplicationInfo;
    uint32_t enabledLayerCount; const char *const *ppEnabledLayerNames;
    uint32_t enabledExtensionCount; const char *const *ppEnabledExtensionNames;
};
struct VkWaylandSurfaceCreateInfoKHR {
    int32_t sType; const void *pNext; uint32_t flags; wl_display *display; wl_proxy *surface;
};
struct VkPhysicalDeviceProperties {
    uint32_t apiVersion, driverVersion, vendorID, deviceID, deviceType;
    char deviceName[256];
    uint8_t pipelineCacheUUID[16];
    uint8_t limitsAndSparse[1024]; // oversized pad covers VkPhysicalDeviceLimits + SparseProperties safely
};
struct VkQueueFamilyProperties {
    uint32_t queueFlags, queueCount, timestampValidBits;
    uint32_t minImageTransferGranularity[3];
};
struct VkDeviceQueueCreateInfo {
    int32_t sType; const void *pNext; uint32_t flags, queueFamilyIndex, queueCount;
    const float *pQueuePriorities;
};
struct VkDeviceCreateInfo {
    int32_t sType; const void *pNext; uint32_t flags, queueCreateInfoCount;
    const VkDeviceQueueCreateInfo *pQueueCreateInfos;
    uint32_t enabledLayerCount; const char *const *ppEnabledLayerNames;
    uint32_t enabledExtensionCount; const char *const *ppEnabledExtensionNames;
    const void *pEnabledFeatures;
};
struct VkExtent2D { uint32_t width, height; };
struct VkSurfaceCapabilitiesKHR {
    uint32_t minImageCount, maxImageCount;
    VkExtent2D currentExtent, minImageExtent, maxImageExtent;
    uint32_t maxImageArrayLayers, supportedTransforms, currentTransform, supportedCompositeAlpha, supportedUsageFlags;
};
struct VkSurfaceFormatKHR { uint32_t format, colorSpace; };
struct VkSwapchainCreateInfoKHR {
    int32_t sType; const void *pNext; uint32_t flags; VkSurfaceKHR surface;
    uint32_t minImageCount, imageFormat, imageColorSpace; VkExtent2D imageExtent;
    uint32_t imageArrayLayers, imageUsage, imageSharingMode, queueFamilyIndexCount;
    const uint32_t *pQueueFamilyIndices;
    uint32_t preTransform, compositeAlpha, presentMode; VkBool32 clipped; VkSwapchainKHR oldSwapchain;
};
struct VkCommandPoolCreateInfo { int32_t sType; const void *pNext; uint32_t flags, queueFamilyIndex; };
struct VkCommandBufferAllocateInfo {
    int32_t sType; const void *pNext; VkCommandPool commandPool; uint32_t level, commandBufferCount;
};
struct VkCommandBufferBeginInfo { int32_t sType; const void *pNext; uint32_t flags; const void *pInheritanceInfo; };
struct VkImageSubresourceRange { uint32_t aspectMask, baseMipLevel, levelCount, baseArrayLayer, layerCount; };
struct VkImageMemoryBarrier {
    int32_t sType; const void *pNext; uint32_t srcAccessMask, dstAccessMask, oldLayout, newLayout;
    uint32_t srcQueueFamilyIndex, dstQueueFamilyIndex; VkImage image; VkImageSubresourceRange subresourceRange;
};
struct VkClearColorValue { float float32[4]; };
struct VkSemaphoreCreateInfo { int32_t sType; const void *pNext; uint32_t flags; };
struct VkFenceCreateInfo { int32_t sType; const void *pNext; uint32_t flags; };
struct VkSubmitInfo {
    int32_t sType; const void *pNext; uint32_t waitSemaphoreCount; const VkSemaphore *pWaitSemaphores;
    const uint32_t *pWaitDstStageMask; uint32_t commandBufferCount; const VkCommandBuffer *pCommandBuffers;
    uint32_t signalSemaphoreCount; const VkSemaphore *pSignalSemaphores;
};
struct VkPresentInfoKHR {
    int32_t sType; const void *pNext; uint32_t waitSemaphoreCount; const VkSemaphore *pWaitSemaphores;
    uint32_t swapchainCount; const VkSwapchainKHR *pSwapchains; const uint32_t *pImageIndices; VkResult *pResults;
};

struct VkApi {
    void *lib = nullptr;
    PFN_vkVoidFunction (*getInstProc)(VkInstance, const char *) = nullptr;
    VkResult (*createInstance)(const VkInstanceCreateInfo *, const void *, VkInstance *) = nullptr;
    void (*destroyInstance)(VkInstance, const void *) = nullptr;
    VkResult (*enumPhys)(VkInstance, uint32_t *, VkPhysicalDevice *) = nullptr;
    void (*getPhysProps)(VkPhysicalDevice, VkPhysicalDeviceProperties *) = nullptr;
    void (*getQueueProps)(VkPhysicalDevice, uint32_t *, VkQueueFamilyProperties *) = nullptr;
    VkResult (*createWaylandSurf)(VkInstance, const VkWaylandSurfaceCreateInfoKHR *, const void *, VkSurfaceKHR *) = nullptr;
    void (*destroySurf)(VkInstance, VkSurfaceKHR, const void *) = nullptr;
    VkResult (*getSurfSupport)(VkPhysicalDevice, uint32_t, VkSurfaceKHR, VkBool32 *) = nullptr;
    VkResult (*getSurfCaps)(VkPhysicalDevice, VkSurfaceKHR, VkSurfaceCapabilitiesKHR *) = nullptr;
    VkResult (*getSurfFormats)(VkPhysicalDevice, VkSurfaceKHR, uint32_t *, VkSurfaceFormatKHR *) = nullptr;
    VkResult (*createDevice)(VkPhysicalDevice, const VkDeviceCreateInfo *, const void *, VkDevice *) = nullptr;
    void (*destroyDevice)(VkDevice, const void *) = nullptr;
    void (*getQueue)(VkDevice, uint32_t, uint32_t, VkQueue *) = nullptr;
    VkResult (*createSwapchain)(VkDevice, const VkSwapchainCreateInfoKHR *, const void *, VkSwapchainKHR *) = nullptr;
    void (*destroySwapchain)(VkDevice, VkSwapchainKHR, const void *) = nullptr;
    VkResult (*getSwapImages)(VkDevice, VkSwapchainKHR, uint32_t *, VkImage *) = nullptr;
    VkResult (*acquireNext)(VkDevice, VkSwapchainKHR, uint64_t, VkSemaphore, VkFence, uint32_t *) = nullptr;
    VkResult (*queuePresent)(VkQueue, const VkPresentInfoKHR *) = nullptr;
    VkResult (*createCmdPool)(VkDevice, const VkCommandPoolCreateInfo *, const void *, VkCommandPool *) = nullptr;
    void (*destroyCmdPool)(VkDevice, VkCommandPool, const void *) = nullptr;
    VkResult (*allocCmdBufs)(VkDevice, const VkCommandBufferAllocateInfo *, VkCommandBuffer *) = nullptr;
    VkResult (*beginCmd)(VkCommandBuffer, const VkCommandBufferBeginInfo *) = nullptr;
    VkResult (*endCmd)(VkCommandBuffer) = nullptr;
    void (*cmdBarrier)(VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t, const void *, uint32_t, const void *,
                       uint32_t, const VkImageMemoryBarrier *) = nullptr;
    void (*cmdClear)(VkCommandBuffer, VkImage, uint32_t, const VkClearColorValue *, uint32_t,
                     const VkImageSubresourceRange *) = nullptr;
    VkResult (*createSem)(VkDevice, const VkSemaphoreCreateInfo *, const void *, VkSemaphore *) = nullptr;
    void (*destroySem)(VkDevice, VkSemaphore, const void *) = nullptr;
    VkResult (*createFence)(VkDevice, const VkFenceCreateInfo *, const void *, VkFence *) = nullptr;
    void (*destroyFence)(VkDevice, VkFence, const void *) = nullptr;
    VkResult (*queueSubmit)(VkQueue, uint32_t, const VkSubmitInfo *, VkFence) = nullptr;
    VkResult (*waitFences)(VkDevice, uint32_t, const VkFence *, VkBool32, uint64_t) = nullptr;
    VkResult (*deviceWaitIdle)(VkDevice) = nullptr;
};

bool loadVkTable(const VkApi &vk, VkInstance inst, const SymEntry *entries, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        auto fn = vk.getInstProc(inst, entries[i].name);
        if (!fn)
            return false;
        std::memcpy(entries[i].slot, &fn, sizeof(fn));
    }
    return true;
}

bool loadVkAllFns(VkApi &vk, VkInstance inst) {
    const SymEntry table[] = {
        sym("vkDestroyInstance", vk.destroyInstance),
        sym("vkEnumeratePhysicalDevices", vk.enumPhys),
        sym("vkGetPhysicalDeviceProperties", vk.getPhysProps),
        sym("vkGetPhysicalDeviceQueueFamilyProperties", vk.getQueueProps),
        sym("vkCreateWaylandSurfaceKHR", vk.createWaylandSurf),
        sym("vkDestroySurfaceKHR", vk.destroySurf),
        sym("vkGetPhysicalDeviceSurfaceSupportKHR", vk.getSurfSupport),
        sym("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", vk.getSurfCaps),
        sym("vkGetPhysicalDeviceSurfaceFormatsKHR", vk.getSurfFormats),
        sym("vkCreateDevice", vk.createDevice),
        sym("vkDestroyDevice", vk.destroyDevice),
        sym("vkGetDeviceQueue", vk.getQueue),
        sym("vkCreateSwapchainKHR", vk.createSwapchain),
        sym("vkDestroySwapchainKHR", vk.destroySwapchain),
        sym("vkGetSwapchainImagesKHR", vk.getSwapImages),
        sym("vkAcquireNextImageKHR", vk.acquireNext),
        sym("vkQueuePresentKHR", vk.queuePresent),
        sym("vkCreateCommandPool", vk.createCmdPool),
        sym("vkDestroyCommandPool", vk.destroyCmdPool),
        sym("vkAllocateCommandBuffers", vk.allocCmdBufs),
        sym("vkBeginCommandBuffer", vk.beginCmd),
        sym("vkEndCommandBuffer", vk.endCmd),
        sym("vkCmdPipelineBarrier", vk.cmdBarrier),
        sym("vkCmdClearColorImage", vk.cmdClear),
        sym("vkCreateSemaphore", vk.createSem),
        sym("vkDestroySemaphore", vk.destroySem),
        sym("vkCreateFence", vk.createFence),
        sym("vkDestroyFence", vk.destroyFence),
        sym("vkQueueSubmit", vk.queueSubmit),
        sym("vkWaitForFences", vk.waitFences),
        sym("vkDeviceWaitIdle", vk.deviceWaitIdle),
    };
    return loadVkTable(vk, inst, table, sizeof(table) / sizeof(table[0]));
}

uint32_t findPresentQueue(const VkApi &vk, VkPhysicalDevice phys, VkSurfaceKHR surf) {
    uint32_t count = 0;
    vk.getQueueProps(phys, &count, nullptr);
    std::vector<VkQueueFamilyProperties> props(count);
    vk.getQueueProps(phys, &count, props.data());
    for (uint32_t i = 0; i < count; ++i) {
        VkBool32 supported = 0;
        if ((props[i].queueFlags & 1u) && vk.getSurfSupport(phys, i, surf, &supported) == 0 && supported)
            return i;
    }
    return UINT32_MAX;
}

bool pickPhysicalDevice(const VkApi &vk, VkInstance inst, VkSurfaceKHR surf, bool preferDiscrete,
                        VkPhysicalDevice &outPhys, uint32_t &outQueue, char *outName, size_t nameCap) {
    uint32_t count = 0;
    if (vk.enumPhys(inst, &count, nullptr) != 0 || count == 0)
        return false;
    std::vector<VkPhysicalDevice> devs(count);
    vk.enumPhys(inst, &count, devs.data());
    const uint32_t wantType = preferDiscrete ? 2u : 1u; // 1=INTEGRATED, 2=DISCRETE, 4=CPU
    VkPhysicalDevice fallback = nullptr;
    uint32_t fallbackQ = UINT32_MAX;
    for (VkPhysicalDevice dev : devs) {
        VkPhysicalDeviceProperties p{};
        vk.getPhysProps(dev, &p);
        if (p.deviceType == 4u)
            continue;
        const uint32_t q = findPresentQueue(vk, dev, surf);
        if (q == UINT32_MAX)
            continue;
        if (p.deviceType == wantType) {
            outPhys = dev;
            outQueue = q;
            std::snprintf(outName, nameCap, "%s", p.deviceName);
            return true;
        }
        if (!fallback) {
            fallback = dev;
            fallbackQ = q;
            std::snprintf(outName, nameCap, "%s", p.deviceName);
        }
    }
    outPhys = fallback;
    outQueue = fallbackQ;
    return fallback != nullptr;
}

struct VkTimings {
    double dlopenMs = 0;
    double instanceMs = 0;
    double deviceMs = 0;
    double swapchainMs = 0;
    double presentMs = 0;
    char gpuName[128] = "none";
};

void recordClearCommand(const VkApi &vk, VkCommandBuffer cmd, VkImage img) {
    const VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, 1u, nullptr};
    vk.beginCmd(cmd, &bi);
    const VkImageSubresourceRange range{1u, 0, 1, 0, 1};
    const VkImageMemoryBarrier toTransfer{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, 0x1000u, 0, 7u,
                                          UINT32_MAX, UINT32_MAX, img, range};
    vk.cmdBarrier(cmd, 0x0001u, 0x1000u, 0, 0, nullptr, 0, nullptr, 1, &toTransfer);
    const VkClearColorValue clear{{0.12f, 0.14f, 0.19f, 1.0f}};
    vk.cmdClear(cmd, img, 7u, &clear, 1, &range);
    const VkImageMemoryBarrier toPresent{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0x1000u, 0, 7u, 1000001002u,
                                         UINT32_MAX, UINT32_MAX, img, range};
    vk.cmdBarrier(cmd, 0x1000u, 0x2000u, 0, 0, nullptr, 0, nullptr, 1, &toPresent);
    vk.endCmd(cmd);
}

bool createVkInstanceAndSurface(VkApi &vk, WaylandState &wl, VkInstance &inst, VkSurfaceKHR &surf, VkTimings &t) {
    const double t0 = nowMs();
    vk.lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    const SymEntry rootSym = sym("vkGetInstanceProcAddr", vk.getInstProc);
    if (!vk.lib || !loadSymTable(vk.lib, &rootSym, 1))
        return false;
    const SymEntry createSym = sym("vkCreateInstance", vk.createInstance);
    if (!loadVkTable(vk, nullptr, &createSym, 1))
        return false;
    t.dlopenMs = nowMs() - t0;
    const double t1 = nowMs();
    const char *exts[] = {"VK_KHR_surface", "VK_KHR_wayland_surface"};
    const VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "nuski-spike", 1, "nuski", 1, (1u << 22) | (1u << 12)};
    const VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app, 0, nullptr, 2, exts};
    if (vk.createInstance(&ici, nullptr, &inst) != 0 || !loadVkAllFns(vk, inst))
        return false;
    const VkWaylandSurfaceCreateInfoKHR sci{VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR, nullptr, 0, wl.display, wl.surface};
    if (vk.createWaylandSurf(inst, &sci, nullptr, &surf) != 0)
        return false;
    t.instanceMs = nowMs() - t1;
    return true;
}

bool runVulkanPresent(WaylandState &wl, bool preferDiscrete, VkTimings &t) {
    VkApi vk{};
    VkInstance inst = nullptr;
    VkSurfaceKHR surf = 0;
    if (!createVkInstanceAndSurface(vk, wl, inst, surf, t))
        return false;
    const double t2 = nowMs();
    VkPhysicalDevice phys = nullptr;
    uint32_t qIdx = 0;
    if (!pickPhysicalDevice(vk, inst, surf, preferDiscrete, phys, qIdx, t.gpuName, sizeof(t.gpuName)))
        return false;
    const float prio = 1.0f;
    const VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, qIdx, 1, &prio};
    const char *devExts[] = {"VK_KHR_swapchain"};
    const VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, nullptr, 0, 1, &qci, 0, nullptr, 1, devExts, nullptr};
    VkDevice dev = nullptr;
    if (vk.createDevice(phys, &dci, nullptr, &dev) != 0)
        return false;
    VkQueue queue = nullptr;
    vk.getQueue(dev, qIdx, 0, &queue);
    t.deviceMs = nowMs() - t2;

    const double t3 = nowMs();
    VkSurfaceCapabilitiesKHR caps{};
    vk.getSurfCaps(phys, surf, &caps);
    uint32_t fmtCount = 0;
    vk.getSurfFormats(phys, surf, &fmtCount, nullptr);
    std::vector<VkSurfaceFormatKHR> fmts(fmtCount);
    vk.getSurfFormats(phys, surf, &fmtCount, fmts.data());
    uint32_t imgCount = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && imgCount > caps.maxImageCount)
        imgCount = caps.maxImageCount;
    const VkSwapchainCreateInfoKHR swci{
        VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, nullptr, 0, surf, imgCount, fmts[0].format, fmts[0].colorSpace,
        {kWidth, kHeight}, 1, 0x10u | 0x02u /* COLOR_ATTACHMENT | TRANSFER_DST */, 0, 0, nullptr,
        caps.currentTransform, 1u /* OPAQUE */, 2u /* FIFO */, 1u, 0};
    VkSwapchainKHR swap = 0;
    if (vk.createSwapchain(dev, &swci, nullptr, &swap) != 0)
        return false;
    uint32_t actualImgs = 0;
    vk.getSwapImages(dev, swap, &actualImgs, nullptr);
    std::vector<VkImage> images(actualImgs);
    vk.getSwapImages(dev, swap, &actualImgs, images.data());
    t.swapchainMs = nowMs() - t3;

    const double t4 = nowMs();
    VkCommandPool pool = 0;
    const VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, 0, qIdx};
    vk.createCmdPool(dev, &cpci, nullptr, &pool);
    VkCommandBuffer cmd = nullptr;
    const VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, 0, 1};
    vk.allocCmdBufs(dev, &cbai, &cmd);
    VkSemaphore acquireSem = 0, renderSem = 0;
    VkFence fence = 0;
    const VkSemaphoreCreateInfo semCi{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, nullptr, 0};
    const VkFenceCreateInfo fenceCi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0};
    vk.createSem(dev, &semCi, nullptr, &acquireSem);
    vk.createSem(dev, &semCi, nullptr, &renderSem);
    vk.createFence(dev, &fenceCi, nullptr, &fence);
    uint32_t imgIdx = 0;
    const VkResult acqRes = vk.acquireNext(dev, swap, UINT64_MAX, acquireSem, 0, &imgIdx);
    if (acqRes != 0)
        return false;
    recordClearCommand(vk, cmd, images[imgIdx]);
    const uint32_t waitStage = 0x1000u;
    const VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 1, &acquireSem, &waitStage, 1, &cmd, 1, &renderSem};
    vk.queueSubmit(queue, 1, &si, fence);
    const VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, nullptr, 1, &renderSem, 1, &swap, &imgIdx, nullptr};
    const VkResult presRes = vk.queuePresent(queue, &pi);
    vk.waitFences(dev, 1, &fence, 1u, UINT64_MAX);
    t.presentMs = nowMs() - t4;

    vk.deviceWaitIdle(dev);
    vk.destroyFence(dev, fence, nullptr);
    vk.destroySem(dev, renderSem, nullptr);
    vk.destroySem(dev, acquireSem, nullptr);
    vk.destroyCmdPool(dev, pool, nullptr);
    vk.destroySwapchain(dev, swap, nullptr);
    vk.destroyDevice(dev, nullptr);
    vk.destroySurf(inst, surf, nullptr);
    vk.destroyInstance(inst, nullptr);
    return presRes == 0 && wl.api.get_error(wl.display) == 0;
}

void cleanupWayland(WaylandState &st) {
    if (st.toplevel) st.api.marshal_flags(st.toplevel, 0, nullptr, st.api.get_version(st.toplevel), 1);
    if (st.xdgSurface) st.api.marshal_flags(st.xdgSurface, 0, nullptr, st.api.get_version(st.xdgSurface), 1);
    if (st.surface) st.api.marshal_flags(st.surface, 0, nullptr, st.api.get_version(st.surface), 1);
    if (st.wmBase) st.api.marshal_flags(st.wmBase, 0, nullptr, st.api.get_version(st.wmBase), 1);
    if (st.shm) st.api.destroy(st.shm);
    if (st.compositor) st.api.destroy(st.compositor);
    if (st.registry) st.api.destroy(st.registry);
    if (st.display) st.api.disconnect(st.display);
}

} // namespace

int main(int argc, char **argv) {
    const double tStart = nowMs();
    const char *mode = argc > 1 ? argv[1] : "sw";
    WaylandState wl{};
    if (!initWaylandWindow(wl)) {
        std::fprintf(stderr, "Wayland init failed\n");
        return 1;
    }
    const double waylandMs = nowMs() - tStart;
    ShmBuffer shm{};
    VkTimings vkt{};
    double swCommitMs = -1.0;
    bool ok = true;
    if (std::strcmp(mode, "sw") == 0 || std::strcmp(mode, "hybrid") == 0) {
        ok = commitShmFrame(wl, shm);
        swCommitMs = nowMs() - tStart;
    }
    if (ok && std::strcmp(mode, "sw") != 0) {
        const bool discrete = std::strcmp(mode, "vk-dgpu") == 0;
        ok = runVulkanPresent(wl, discrete, vkt);
    }
    const double totalMs = nowMs() - tStart;
    const long rssKb = readProcKb("VmRSS:");
    const long hwmKb = readProcKb("VmHWM:");
    destroyShmBuffer(wl, shm);
    cleanupWayland(wl);
    std::printf("{\"mode\":\"%s\",\"ok\":%s,\"wayland_ms\":%.3f,\"sw_commit_ms\":%.3f,"
                "\"vk_dlopen_ms\":%.3f,\"vk_inst_ms\":%.3f,\"vk_dev_ms\":%.3f,"
                "\"vk_swap_ms\":%.3f,\"vk_present_ms\":%.3f,\"total_ms\":%.3f,"
                "\"rss_kib\":%ld,\"hwm_kib\":%ld,\"gpu\":\"%s\"}\n",
                mode, ok ? "true" : "false", waylandMs, swCommitMs, vkt.dlopenMs, vkt.instanceMs,
                vkt.deviceMs, vkt.swapchainMs, vkt.presentMs, totalMs, rssKb, hwmKb, vkt.gpuName);
    return ok ? 0 : 2;
}
