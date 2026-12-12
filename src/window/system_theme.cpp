#include <nuski/window/window.h>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#elif !defined(__APPLE__)
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <spawn.h>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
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
    auto result = std::from_chars(s.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end;
}

void parseFont(SystemThemeInfo& info, std::string_view value) {
    auto family = field(value);
    float size{};
    if (!family.empty()) info.uiFontFamily = family;
    if (parseNumber(field(value), size) && size > 0 && size <= 200) info.uiFontSizePt = size;
}

void parseColor(Color& target, std::string_view value) {
    Color color;
    for (auto channel : {&color.r, &color.g, &color.b}) {
        if (!parseNumber(field(value), *channel)) return;
    }
    if (!value.empty() && !parseNumber(field(value), color.a)) return;
    if (value.empty()) target = color;
}

void setting(SystemThemeInfo& info, std::string_view group, std::string_view line) {
    auto split = line.find('=');
    if (split == line.npos) return;
    auto key = trim(line.substr(0, split));
    auto value = trim(line.substr(split + 1));
    if (group == "[General]" && key == "font") return parseFont(info, value);
    struct Entry { std::string_view group, key; Color SystemThemeInfo::*member; };
    static constexpr Entry entries[] = {
        {"[Colors:Window]", "BackgroundNormal", &SystemThemeInfo::windowBg},
        {"[Colors:View]", "BackgroundNormal", &SystemThemeInfo::surfaceBg},
        {"[Colors:Window]", "ForegroundNormal", &SystemThemeInfo::text},
        {"[Colors:View]", "ForegroundNormal", &SystemThemeInfo::text},
        {"[Colors:Window]", "ForegroundInactive", &SystemThemeInfo::muted},
        {"[Colors:View]", "ForegroundInactive", &SystemThemeInfo::muted},
        {"[Colors:Selection]", "BackgroundNormal", &SystemThemeInfo::accent},
        {"[Colors:Window]", "DecorationFocus", &SystemThemeInfo::accent},
        {"[Colors:View]", "DecorationFocus", &SystemThemeInfo::accent},
        {"[General]", "AccentColor", &SystemThemeInfo::accent}};
    for (auto& entry : entries) {
        if (entry.group == group && entry.key == key) parseColor(info.*entry.member, value);
    }
}

void readKde(SystemThemeInfo& info) {
    auto* config = std::getenv("XDG_CONFIG_HOME");
    auto* home = std::getenv("HOME");
    std::string root;
    if (config && *config == '/') root = config;
    else if (home && *home) root = std::string(home) + "/.config";
    else return;
    std::ifstream file(root + "/kdeglobals");
    std::string line, group;
    while (std::getline(file, line)) {
        auto s = trim(line);
        if (s.starts_with('[')) group = s;
        else setting(info, group, s);
    }
    info.dark = relativeLuminance(info.windowBg) < 0.18;
}

std::string readOutput(int fd) {
    std::string output;
    char buffer[4096];
    for (;;) {
        auto n = read(fd, buffer, sizeof buffer);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        output.append(buffer, n);
    }
    return output;
}

std::optional<std::string> runDialog(std::vector<std::string> args) {
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    int fds[2];
    if (pipe(fds) != 0) return std::nullopt;
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) {
        close(fds[0]);
        close(fds[1]);
        return std::nullopt;
    }
    posix_spawn_file_actions_addclose(&actions, fds[0]);
    posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
    if (fds[1] != STDOUT_FILENO) posix_spawn_file_actions_addclose(&actions, fds[1]);
    pid_t pid{};
    int failure = posix_spawnp(&pid, argv.front(), &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(fds[1]);
    auto output = readOutput(fds[0]);
    close(fds[0]);
    if (failure) return std::nullopt;
    int status{};
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return std::string{};
    }
    return status == 0 ? output : std::string{};
}
} // namespace

std::vector<std::string> openFileDialog(const Window*, const FileDialogOptions& opts) {
    std::vector<std::string> args{"zenity","--file-selection","--title=" + opts.title};
    if (!opts.initialDir.empty()) args.push_back("--filename=" + opts.initialDir + "/");
    if (opts.multiple) args.insert(args.end(), {"--multiple","--separator=\n"});
    auto output = runDialog(std::move(args));
    if (!output) {
        args = {"kdialog","--title",opts.title};
        if (opts.multiple) args.insert(args.end(), {"--multiple","--separate-output"});
        args.insert(args.end(), {"--getopenfilename",opts.initialDir});
        output = runDialog(std::move(args));
    }
    std::vector<std::string> paths;
    std::istringstream lines(output.value_or(""));
    for (std::string path; std::getline(lines, path);)
        if (!path.empty()) paths.push_back(path);
    return paths;
}
#endif

SystemThemeInfo querySystemTheme() {
    SystemThemeInfo info;
    auto theme = themeTokens(Theme::Daylight);
#ifdef _WIN32
    DWORD light = 1, length = sizeof light;
    if (RegGetValueW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &length) == ERROR_SUCCESS && !light) {
        info.dark = true;
        theme = themeTokens(Theme::Midnight);
    }
#endif
    info.windowBg = theme.window;
    info.surfaceBg = theme.surface;
    info.text = theme.text;
    info.muted = theme.textMuted;
    info.accent = theme.accent;
#ifdef _WIN32
    DWORD argb{};
    BOOL opaque{};
    if (SUCCEEDED(DwmGetColorizationColor(&argb, &opaque)))
        info.accent = {std::uint8_t(argb >> 16), std::uint8_t(argb >> 8), std::uint8_t(argb), 255};
#elif defined(__APPLE__)
    readCocoaTheme(info);
#else
    readKde(info);
#endif
    return info;
}
} // namespace nuski::window
