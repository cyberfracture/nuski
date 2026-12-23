// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/window/window.h>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#elif !defined(__APPLE__)
#include "platform_logic.h"
#include "../core/float_chars.h"
#include <nuski/core/process.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <utility>
#if defined(__linux__)
#include "portal_dialog.h"
#include <cerrno>
#include <sys/inotify.h>
#include <unistd.h>
#endif
#endif

namespace nuski::window {
#if defined(__APPLE__)
void readCocoaTheme(SystemThemeInfo&);
#elif !defined(_WIN32)
namespace {
std::string_view trim(std::string_view s) {
    auto first = s.find_first_not_of(" \r\t");
    if (first == s.npos) return {};
    return s.substr(first, s.find_last_not_of(" \r\t") - first + 1);
}

std::string_view field(std::string_view& rest) {
    auto comma = rest.find(',');
    auto part = trim(rest.substr(0, comma));
    rest = comma == rest.npos ? std::string_view{} : rest.substr(comma + 1);
    return part;
}

template<class T>
bool parseNumber(std::string_view s, T& value) {
    if (s.empty()) return false;
    auto end = s.data() + s.size();
    std::from_chars_result result{};
    if constexpr (std::is_floating_point_v<T>) {
        result = core::detail::fromCharsFloat(s.data(), end, value);
    } else {
        result = std::from_chars(s.data(), end, value);
    }
    return result.ec == std::errc{} && result.ptr == end;
}

void parseFont(SystemThemeInfo& info, std::string_view value) {
    auto family = field(value);
    float size{};
    if (!family.empty()) info.uiFontFamily = family;
    if (parseNumber(field(value), size) && size > 0 && size <= 200) info.uiFontSizePt = size;
}

bool parseColor(Color& target, std::string_view value) {
    Color color;
    for (auto channel : {&color.r, &color.g, &color.b}) {
        if (!parseNumber(field(value), *channel)) return false;
    }
    if (!value.empty() && !parseNumber(field(value), color.a)) return false;
    if (!value.empty()) return false;
    target = color;
    return true;
}

bool optionalRole(SystemThemeInfo& info, std::string_view group, std::string_view key,
                  std::string_view value) {
    struct Role { std::string_view group, key; std::optional<Color> SystemThemeInfo::*member; };
    static constexpr Role roles[] = {
        {"[Colors:Window]", "ForegroundNormal", &SystemThemeInfo::windowText},
        {"[Colors:Button]", "BackgroundNormal", &SystemThemeInfo::button},
        {"[Colors:Button]", "ForegroundNormal", &SystemThemeInfo::buttonText},
        {"[Colors:View]", "BackgroundAlternate", &SystemThemeInfo::alternateBase},
        {"[Colors:View]", "ForegroundVisited", &SystemThemeInfo::linkVisited}};
    for (const auto& role : roles) {
        if (role.group != group || role.key != key) continue;
        Color color;
        if (!parseColor(color, value)) return false;
        info.*role.member = color;
        return true;
    }
    return false;
}

bool setting(SystemThemeInfo& info, std::string_view group, std::string_view line, bool& viewText) {
    auto split = line.find('=');
    if (split == line.npos) return false;
    auto key = trim(line.substr(0, split));
    auto value = trim(line.substr(split + 1));
    if (group == "[General]" && key == "font") {
        parseFont(info, value);
        return false;
    }
    struct Entry { std::string_view group, key; Color SystemThemeInfo::*member; };
    static constexpr Entry entries[] = {
        {"[Colors:Window]", "BackgroundNormal", &SystemThemeInfo::windowBg},
        {"[Colors:View]", "BackgroundNormal", &SystemThemeInfo::surfaceBg},
        {"[Colors:View]", "ForegroundNormal", &SystemThemeInfo::text},
        {"[Colors:Window]", "ForegroundInactive", &SystemThemeInfo::muted},
        {"[Colors:View]", "ForegroundInactive", &SystemThemeInfo::muted},
        {"[Colors:Selection]", "BackgroundNormal", &SystemThemeInfo::accent},
        {"[Colors:Window]", "DecorationFocus", &SystemThemeInfo::accent},
        {"[Colors:View]", "DecorationFocus", &SystemThemeInfo::accent},
        {"[General]", "AccentColor", &SystemThemeInfo::accent}};
    for (auto& entry : entries) {
        if (entry.group != group || entry.key != key) continue;
        if (!parseColor(info.*entry.member, value)) return false;
        if (entry.member == &SystemThemeInfo::text) viewText = true;
        return true;
    }
    return optionalRole(info, group, key, value);
}

std::string defaultConfigDir() {
    auto* config = std::getenv("XDG_CONFIG_HOME");
    auto* home = std::getenv("HOME");
    if (config && *config == '/') return config;
    if (home && *home) return std::string(home) + "/.config";
    return {};
}

bool readKdeFrom(const std::string& root, SystemThemeInfo& info) {
    if (root.empty()) return false;
    std::ifstream file(root + "/kdeglobals");
    return file && detail::readKdePalette(file, info);
}

} // namespace

bool detail::readKdePalette(std::istream& file, SystemThemeInfo& info) {
    bool viewText = false;
    std::string line, group;
    bool hasColor = false;
    while (std::getline(file, line)) {
        auto s = trim(line);
        if (s.starts_with('[')) group = s;
        else if (setting(info, group, s, viewText)) hasColor = true;
    }
    if (!viewText && info.windowText) info.text = *info.windowText;
    if (hasColor) info.dark = relativeLuminance(info.windowBg) < 0.18;
    return hasColor;
}

namespace {
void applyThemePalette(SystemThemeInfo& info, Theme theme, bool dark) {
    const auto tokens = themeTokens(theme);
    info.dark = dark;
    info.windowBg = tokens.window;
    info.surfaceBg = tokens.surface;
    info.text = tokens.text;
    info.muted = tokens.textMuted;
    info.accent = tokens.accent;
    info.windowText.reset();
    info.button.reset();
    info.buttonText.reset();
    info.alternateBase.reset();
    info.linkVisited.reset();
}

bool isKdeDesktop() {
    const char* desktop = std::getenv("XDG_CURRENT_DESKTOP");
    if (!desktop) return false;
    return std::string_view(desktop).find("KDE") != std::string_view::npos;
}

std::optional<bool> queryGnomeDarkPreference(std::chrono::steady_clock::time_point deadline) {
    using namespace std::chrono;
    const auto remaining = duration_cast<milliseconds>(deadline - steady_clock::now());
    if (remaining <= milliseconds::zero()) return {};
    nuski::core::ProcessSpec spec;
    spec.executable = "gsettings";
    spec.arguments = {"get", "org.gnome.desktop.interface", "color-scheme"};
    spec.timeoutMs = static_cast<int>(std::min(remaining, milliseconds(300)).count());
    auto output = nuski::core::Process::exec(spec);
    if (!output || output->timedOut || output->exitCode != 0) return std::nullopt;
    if (output->stdoutData.find("prefer-dark") != std::string::npos) return true;
    if (output->stdoutData.find("prefer-light") != std::string::npos) return false;
    return std::nullopt;
}

SystemThemeInfo queryLinuxTheme(const std::string& root, bool allowGnome) {
    SystemThemeInfo info;
    applyThemePalette(info, Theme::Daylight, false);
    const bool hasKde = readKdeFrom(root, info);
    if (!allowGnome) return info;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(375);
#if defined(__linux__)
    if (auto dark = detail::portalDarkPreference()) {
        if (*dark != info.dark)
            applyThemePalette(info, *dark ? Theme::Midnight : Theme::Daylight, *dark);
        return info;
    }
#endif
    if (hasKde && isKdeDesktop()) return info;
    if (const auto gnomeDark = queryGnomeDarkPreference(deadline)) {
        applyThemePalette(info, *gnomeDark ? Theme::Midnight : Theme::Daylight, *gnomeDark);
    }
    return info;
}

std::string formatGlob(std::string_view ext) {
    if (ext.empty()) return {};
    if (ext.find('*') != std::string_view::npos) return std::string(ext);
    if (ext.front() == '.') return "*" + std::string(ext);
    return "*." + std::string(ext);
}

std::string joinPatterns(const std::vector<std::string>& extensions) {
    std::string joined;
    for (const auto& ext : extensions) {
        auto glob = formatGlob(ext);
        if (glob.empty()) continue;
        if (!joined.empty()) joined.push_back(' ');
        joined += glob;
    }
    return joined;
}

void appendZenityFilters(std::vector<std::string>& args, const std::vector<FileFilter>& filters) {
    for (const auto& filter : filters) {
        const auto patterns = joinPatterns(filter.extensions);
        if (patterns.empty()) continue;
        const std::string spec = filter.name.empty() ? patterns : (filter.name + " | " + patterns);
        args.push_back("--file-filter=" + spec);
    }
}

std::string formatKdialogFilters(const std::vector<FileFilter>& filters) {
    std::string combined;
    for (const auto& filter : filters) {
        const auto patterns = joinPatterns(filter.extensions);
        if (patterns.empty()) continue;
        if (!combined.empty()) combined.push_back('\n');
        combined += filter.name.empty() ? patterns : (filter.name + " (" + patterns + ")");
    }
    return combined;
}

std::string buildStartPath(const FileDialogOptions& opts, bool trailingSlash) {
    if (!opts.initialDir.empty() && !opts.defaultName.empty()) {
        const bool hasSlash = opts.initialDir.back() == '/';
        return opts.initialDir + (hasSlash ? "" : "/") + opts.defaultName;
    }
    if (!opts.initialDir.empty()) {
        const bool needSlash = trailingSlash && opts.initialDir.back() != '/';
        return needSlash ? (opts.initialDir + "/") : opts.initialDir;
    }
    return opts.defaultName;
}

std::optional<std::string> runDialog(std::string executable, std::vector<std::string> args) {
    nuski::core::ProcessSpec spec;
    spec.executable = std::move(executable);
    spec.arguments = std::move(args);
    auto output = nuski::core::Process::exec(spec);
    if (!output || output->timedOut) return std::nullopt;
    if (output->exitCode == 0) return std::move(output->stdoutData);
    if (output->exitCode == 1 && output->stderrData.empty()) return std::string{};
    return std::nullopt;
}

#if defined(__linux__)
constexpr std::uint32_t kThemeWatchMask =
    IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_DELETE | IN_MOVED_FROM;
constexpr std::uint32_t kDconfWatchMask =
    kThemeWatchMask | IN_DELETE_SELF | IN_MOVE_SELF;

bool sameThemeColors(const SystemThemeInfo& a, const SystemThemeInfo& b) noexcept {
    return a.windowBg == b.windowBg && a.surfaceBg == b.surfaceBg &&
           a.text == b.text && a.muted == b.muted && a.accent == b.accent &&
           a.windowText == b.windowText && a.button == b.button && a.buttonText == b.buttonText &&
           a.alternateBase == b.alternateBase && a.linkVisited == b.linkVisited;
}

bool sameThemeInfo(const SystemThemeInfo& a, const SystemThemeInfo& b) noexcept {
    return a.dark == b.dark && sameThemeColors(a, b) &&
           a.uiFontFamily == b.uiFontFamily && a.uiFontSizePt == b.uiFontSizePt;
}
#endif
} // namespace

std::vector<std::string> openFileDialog([[maybe_unused]] const Window* parent,
                                        const FileDialogOptions& opts) {
#if defined(__linux__)
    auto portal = detail::portalOpenFileDialog(parent, opts);
    if (portal.status == detail::PortalStatus::Selected) return std::move(portal.paths);
    if (portal.status == detail::PortalStatus::Cancelled) return {};
#endif
    std::vector<std::string> args{"--file-selection", "--title=" + opts.title};
    const auto zenityPath = buildStartPath(opts, true);
    if (!zenityPath.empty()) args.push_back("--filename=" + zenityPath);
    if (opts.multiple) args.insert(args.end(), {"--multiple", "--separator=\n"});
    appendZenityFilters(args, opts.filters);
    auto output = runDialog("zenity", std::move(args));
    if (!output) {
        args = {"--title", opts.title};
        if (opts.multiple) args.insert(args.end(), {"--multiple", "--separate-output"});
        args.insert(args.end(), {"--getopenfilename", buildStartPath(opts, false)});
        if (const auto filter = formatKdialogFilters(opts.filters); !filter.empty()) {
            args.push_back(filter);
        }
        output = runDialog("kdialog", std::move(args));
    }
    return detail::parseOpenDialogOutput(std::move(output), opts.multiple);
}

std::optional<std::string> saveFileDialog([[maybe_unused]] const Window* parent,
                                          const FileDialogOptions& opts) {
#if defined(__linux__)
    auto portal = detail::portalSaveFileDialog(parent, opts);
    if (portal.status != detail::PortalStatus::Unavailable) {
        if (portal.paths.empty()) return std::nullopt;
        return std::move(portal.paths.front());
    }
#endif
    std::vector<std::string> args{"--file-selection", "--save", "--title=" + opts.title};
    const auto startPath = buildStartPath(opts, true);
    if (!startPath.empty()) args.push_back("--filename=" + startPath);
    appendZenityFilters(args, opts.filters);
    auto output = runDialog("zenity", std::move(args));
    if (!output) {
        args = {"--title", opts.title, "--getsavefilename", buildStartPath(opts, false)};
        if (const auto filter = formatKdialogFilters(opts.filters); !filter.empty()) {
            args.push_back(filter);
        }
        output = runDialog("kdialog", std::move(args));
    }
    return detail::stripSingleDialogResult(std::move(output));
}

std::optional<std::string> selectFolderDialog([[maybe_unused]] const Window* parent,
                                              const FileDialogOptions& opts) {
#if defined(__linux__)
    auto portal = detail::portalSelectFolderDialog(parent, opts);
    if (portal.status != detail::PortalStatus::Unavailable) {
        if (portal.paths.empty()) return std::nullopt;
        return std::move(portal.paths.front());
    }
#endif
    std::vector<std::string> args{"--file-selection", "--directory", "--title=" + opts.title};
    if (!opts.initialDir.empty()) {
        const bool hasSlash = opts.initialDir.back() == '/';
        args.push_back("--filename=" + opts.initialDir + (hasSlash ? "" : "/"));
    }
    auto output = runDialog("zenity", std::move(args));
    if (!output) {
        args = {"--title", opts.title, "--getexistingdirectory", opts.initialDir};
        output = runDialog("kdialog", std::move(args));
    }
    return detail::stripSingleDialogResult(std::move(output));
}

#if defined(__linux__)
namespace detail {

LinuxThemeWatcher::~LinuxThemeWatcher() {
    stop();
}

bool LinuxThemeWatcher::attachDconfWatch() {
    if (inotifyFd_ < 0 || dconfWd_ >= 0) return dconfWd_ >= 0;
    const std::string dconfDir = configDir_ + "/dconf";
    dconfWd_ = inotify_add_watch(inotifyFd_, dconfDir.c_str(), kDconfWatchMask);
    return dconfWd_ >= 0;
}

void LinuxThemeWatcher::detachDconfWatch(bool alreadyIgnored) {
    if (dconfWd_ < 0) return;
    const int oldWd = std::exchange(dconfWd_, -1);
    if (!alreadyIgnored && inotifyFd_ >= 0) {
        inotify_rm_watch(inotifyFd_, oldWd);
    }
}

bool LinuxThemeWatcher::handleDconfWatchInvalidated(std::uint32_t mask) {
    detachDconfWatch((mask & IN_IGNORED) != 0);
    attachDconfWatch();
    return true;
}

bool LinuxThemeWatcher::start(EventLoop& loop, Callback callback, std::string configDir,
                              QueryFn queryFn) {
    stop();
    customDir_ = !configDir.empty();
    configDir_ = customDir_ ? std::move(configDir) : defaultConfigDir();
    if (configDir_.empty()) return false;
    inotifyFd_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (inotifyFd_ < 0) return false;
    configWd_ = inotify_add_watch(inotifyFd_, configDir_.c_str(), kThemeWatchMask);
    attachDconfWatch();
    if (configWd_ < 0 && dconfWd_ < 0) {
        stop();
        return false;
    }
    loop_ = &loop;
    callback_ = std::move(callback);
    queryFn_ = std::move(queryFn);
    lastInfo_ = queryWatchedTheme();
    hasLast_ = true;
    watchId_ = loop_->addFdWatch(inotifyFd_, true, [this] { handleReadable(); });
    return watchId_ != 0;
}

void LinuxThemeWatcher::stop() {
    if (watchId_ && loop_) loop_->removeFdWatch(std::exchange(watchId_, 0));
    if (inotifyFd_ >= 0) ::close(std::exchange(inotifyFd_, -1));
    configWd_ = -1;
    dconfWd_ = -1;
    loop_ = nullptr;
    callback_ = {};
    queryFn_ = {};
    hasLast_ = false;
    customDir_ = false;
}

bool LinuxThemeWatcher::matchesWatchedFile(int wd, std::uint32_t mask, std::string_view name) {
    if (wd == configWd_ && name == "kdeglobals") return true;
    if (wd == dconfWd_ && name == "user") return true;
    if (wd == configWd_ && name == "dconf" && (mask & (IN_CREATE | IN_MOVED_TO)) != 0) {
        attachDconfWatch();
        return true;
    }
    return false;
}

bool LinuxThemeWatcher::scanInotifyBuffer(const char* buffer, std::size_t len) {
    bool changed = false;
    std::size_t offset = 0;
    while (offset + sizeof(inotify_event) <= len) {
        inotify_event ev{};
        std::memcpy(&ev, buffer + offset, sizeof ev);
        const std::size_t step = sizeof(inotify_event) + ev.len;
        if (offset + step > len) break;
        if (ev.wd == dconfWd_ && (ev.mask & (IN_IGNORED | IN_DELETE_SELF | IN_MOVE_SELF)) != 0) {
            changed = handleDconfWatchInvalidated(ev.mask) || changed;
        } else if (ev.len > 0) {
            const char* namePtr = buffer + offset + sizeof(inotify_event);
            const std::size_t strLen = ::strnlen(namePtr, ev.len);
            if (matchesWatchedFile(ev.wd, ev.mask, std::string_view(namePtr, strLen))) {
                changed = true;
            }
        }
        offset += step;
    }
    return changed;
}

void LinuxThemeWatcher::handleReadable() {
    if (inotifyFd_ < 0) return;
    bool changed = false;
    alignas(inotify_event) char buffer[4096];
    for (;;) {
        const ssize_t len = ::read(inotifyFd_, buffer, sizeof buffer);
        if (len < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (len == 0) break;
        changed = scanInotifyBuffer(buffer, std::size_t(len)) || changed;
    }
    if (changed) refreshTheme();
}

SystemThemeInfo LinuxThemeWatcher::queryWatchedTheme() const {
    if (queryFn_) return queryFn_();
    return queryLinuxTheme(configDir_, !customDir_);
}

void LinuxThemeWatcher::refreshTheme() {
    const auto next = queryWatchedTheme();
    if (hasLast_ && sameThemeInfo(lastInfo_, next)) return;
    lastInfo_ = next;
    hasLast_ = true;
    if (callback_) callback_(next);
}

} // namespace detail
#endif
#endif

SystemThemeInfo querySystemTheme() {
#if defined(_WIN32)
    SystemThemeInfo info;
    auto theme = themeTokens(Theme::Daylight);
    DWORD light = 1, length = sizeof light;
    if (RegGetValueW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &length) == ERROR_SUCCESS && !light) {
        info.dark = true;
        theme = themeTokens(Theme::Midnight);
    }
    info.windowBg = theme.window;
    info.surfaceBg = theme.surface;
    info.text = theme.text;
    info.muted = theme.textMuted;
    info.accent = theme.accent;
    DWORD argb{};
    BOOL opaque{};
    if (SUCCEEDED(DwmGetColorizationColor(&argb, &opaque)))
        info.accent = {std::uint8_t(argb >> 16), std::uint8_t(argb >> 8), std::uint8_t(argb), 255};
    return info;
#elif defined(__APPLE__)
    SystemThemeInfo info;
    const auto theme = themeTokens(Theme::Daylight);
    info.windowBg = theme.window;
    info.surfaceBg = theme.surface;
    info.text = theme.text;
    info.muted = theme.textMuted;
    info.accent = theme.accent;
    readCocoaTheme(info);
    return info;
#else
    return queryLinuxTheme(defaultConfigDir(), true);
#endif
}
} // namespace nuski::window
