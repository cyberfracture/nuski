// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/dialogs/appearance.h>
#include <nuski/core/fs.h>

#include <algorithm>
#include <filesystem>
#include <set>
#include <source_location>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace nuski;
using namespace nuski::appearance;
namespace fs = std::filesystem;

void check(bool pass, std::source_location location = std::source_location::current()) {
    if (!pass) throw std::runtime_error("test_appearance line " + std::to_string(location.line()));
}

void verifyContrast(const Scheme& s) {
    const double minimum = s.id.starts_with("contrast-") ? 7.0 : 4.5;
    for (auto bg : {s.paper, s.hover, s.select, s.row}) {
        for (auto fg : {s.body, s.fg, s.muted, s.dim, s.accent, s.green, s.yellow, s.purple, s.pink, s.orange})
            check(contrast(fg, bg) >= minimum);
    }
    const auto& t = s.tokens;
    check(contrast(t.onAccent, t.accent) >= 4.5);
    check(contrast(t.onSelection, t.selection) >= 4.5);
    check(contrast(t.buttonText, t.button) >= 4.5);
    check(contrast(t.onTooltip, t.tooltip) >= 4.5);
}

void checkThemes() {
    check(catalog().size() == 36);
    std::set<std::string> ids;
    for (const auto& s : catalog()) {
        check(ids.insert(s.id).second);
        check(canonical(s.name) == s.id);
        check(canonical(s.id) == s.id);
        verifyContrast(s);
        for (auto role : roles) {
            if (role.token) check(role.sample(s) == s.tokens.*role.token);
        }
    }
    check(canonical("OCEAN") == "blue");
    check(canonical("forest") == "green");
    check(canonical("Violet") == "purple");
    check(canonical("solarized light") == "solarized-light");
    check(canonical("unknown").empty());
    check(resolve("unavailable").id == "graphite");
    check(hex(resolve("graphite").paper) == "#15191F");
    check(hex(resolve("mint").top) == "#16181C");
    const auto desktop = themeTokens(Theme::Nord);
    auto system = resolve("system", {}, &desktop);
    check(system.paper == desktop.surface);
    check(system.top == desktop.window);
    check(system.dark);
    check(resolve("graphite", Color{120, 255, 180}).accent == Color{120, 255, 180});
}

void checkRoles() {
    auto palette = resolve("graphite");
    Look look;
    look.theme = palette.id;
    std::vector<Color Tokens::*> members;
    for (const auto& role : roles) {
        check(look.colors.emplace(role.id, role.sample(palette)).second);
        if (!role.token) continue;
        check(std::ranges::find(members, role.token) == members.end());
        members.push_back(role.token);
    }
    check(members.size() == 40);
    check(look.colors.size() == 46);
    look.colors["scrim"] = {1, 2, 3, 4};
    look.colors["shadow"] = {15, 16, 17, 0};
    check(decode(encode(look)) == look);
    auto result = resolve(look);
    check(hex(result.tokens.scrim) == "#01020304");
    check(hex(result.tokens.shadow) == "#0F101100");
    for (const auto& role : roles) {
        if (supportsAlpha(role.id)) continue;
        look.colors[role.id].a = 1;
        check(!decode(encode(look)));
        look.colors[role.id].a = 255;
    }
}

void checkOverrides() {
    Look look;
    look.theme = "daylight";
    const Color white{255, 255, 255};
    look.colors = {{"text", white}, {"accent", white}, {"title", white}, {"orange", white},
                   {"window", {}}, {"hover", {}}, {"row", {}}, {"danger", white}, {"onDanger", white}};
    const auto copy = look;
    const auto resolved = resolve(look);
    check(copy == look);
    verifyContrast(resolved);
    check(resolved.tokens.surfaceHover == resolved.hover);
    check(resolved.tokens.alternateBase == resolved.row);
    check(contrast(resolved.tokens.danger, resolved.tokens.onDanger) >= 4.5);
}

// Independently authored v1 input guards against coordinated writer/reader regressions.
constexpr std::string_view fixture = R"({
    "nuskiAppearance":1, "theme":"Ocean", "button":"Modern flat", "interface":"High contrast",
    "density":"Comfortable", "zoom":130, "desktop":true, "highlight":false,
    "tint":true, "framed":true, "reducedMotion":true, "font":"relative.ttf",
    "colors":{"green":"#06ff89","scrim":"#001122aa"}
})";

void checkControls() {
    auto parsed = decode(fixture);
    check(parsed.has_value());
    check(parsed->theme == "blue");
    check(parsed->font.empty());
    check(parsed->zoom == 130);
    check(parsed->framed && parsed->tint && parsed->reducedMotion);
    check(parsed->desktop && !parsed->highlight);
    check(parsed->colors.at("green") == Color{6, 255, 137});
    check(parsed->colors.at("scrim") == Color{0, 17, 34, 170});
    check(parsed->controls == ui::ThemeStyle{ui::ButtonStylePreset::ModernFlat,
                                           ui::InterfaceStyle::HighContrast, ui::UiDensity::Comfortable});
    for (std::size_t b = 0; b < buttons.size(); ++b) {
        for (std::size_t i = 0; i < surfaces.size(); ++i) {
            for (std::size_t d = 0; d < densities.size(); ++d) {
                parsed->controls = {ui::ButtonStylePreset(b), ui::InterfaceStyle(i), ui::UiDensity(d)};
                check(decode(encode(*parsed)) == parsed);
            }
        }
    }
}

void checkMalformed() {
    check(!decode("{}"));
    check(!decode("[]"));
    check(!decode(std::string(32768, ' ') + std::string(fixture)));
    auto edit = [](std::string_view key, std::string_view replacement) {
        std::string data(fixture);
        data.replace(data.find(key), key.size(), replacement);
        return decode(data);
    };
    check(!edit("Appearance\":1", "Appearance\":2"));
    check(!edit("Ocean", "Invalid"));
    check(!edit("Modern flat", "Invalid"));
    check(!edit("Comfortable", "Invalid"));
    check(!edit("High contrast", "Invalid"));
    check(!edit("green", "unknown"));
    check(!edit("06ff89", "06ff8z"));
    check(!edit("#06ff89", "06ff89"));
    check(!edit("06ff89", "06ff89ff"));
    check(edit("130", "400")->zoom == 300);
    check(edit("130", "-1")->zoom == 20);
}

struct Scratch {
    fs::path dir = fs::temp_directory_path() / ("nuski-appearance-" + core::uuidV4());
    Scratch() { check(fs::create_directory(dir)); }
    ~Scratch() {
        std::error_code error;
        fs::remove_all(dir, error);
    }
};

void checkFont() {
    Scratch scratch;
    const auto file = scratch.dir / u8"مستند 字体.Ttf";
    check(fs::copy_file(NUSKI_TEST_FONT, file));
    const auto text = file.u8string();
    auto look = decode(fixture).value();
    look.font.assign(text.begin(), text.end());
    check(decode(encode(look)) == look);
}

void checkFile() {
    Scratch scratch;
    auto path = scratch.dir / "settings" / "appearance.json";
    auto look = decode(fixture).value();
    Library saved{look, {{"Morning", look}}};
    check(saved.write(path));
    Library loaded;
    check(loaded.read(path));
    check(loaded == saved);
    auto invalid = saved;
    invalid.saved[std::string(97, 'x')] = look;
    check(!invalid.write(path));
    check(loaded.read(path));
    check(loaded == saved);
    check(core::AtomicFile::write(path, R"({"current":{}})"));
    check(!loaded.read(path));
    check(loaded == saved);
    check(core::AtomicFile::write(path, std::string(1024 * 1024 + 1, ' ')));
    check(!loaded.read(path));
    check(loaded == saved);
    auto raw = std::string(R"({"presets":{"bad":false,"valid":)") + std::string(fixture) +
               R"(},"current":)" + std::string(fixture) + "}";
    check(core::AtomicFile::write(path, raw));
    check(loaded.read(path));
    check(loaded.saved.size() == 1);
    check(loaded.saved.at("valid") == look);
}
} // namespace

int main() {
    checkThemes();
    checkRoles();
    checkOverrides();
    checkControls();
    checkMalformed();
    checkFont();
    checkFile();
}
