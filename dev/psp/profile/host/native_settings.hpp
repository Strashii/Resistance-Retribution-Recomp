#pragma once

// Small validated native configuration store.  Kept header-only so the web
// profile does not gain a native-only translation unit or dependency.
#ifndef __EMSCRIPTEN__
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace pspweb::native {

struct Settings {
    int scale{1};
    bool enhanced_filter{};
    unsigned anisotropy{1};
    bool fxaa{}, sharpen{}, fullscreen{};
    int twin_mode{2}; // off, dpad, face
    bool performance_overlay{};
    bool vsync{true};
    int window_size{1}; // 0=480x272, 1=960x544, 2=1440x816, 3=1920x1088
    int sensitivity{100};
    int deadzone{20};
    bool invert_x{}, invert_y{};
    int master_volume{100};
    int input_mode{}; // auto, keyboard and mouse, gamepad
    int mouse_sensitivity{100};
    int mouse_vertical_sensitivity{100};
    bool mouse_invert_x{}, mouse_invert_y{};
    int preset{}; // original, HD, Ultra HD, or custom (-1)
    bool operator==(const Settings &) const = default;
};

enum class Action { Up, Down, Left, Right, Accept, Cancel };
inline constexpr std::array<int, 6> kScales{1, 2, 3, 4, 6, 8};
inline constexpr std::array<unsigned, 5> kAnisotropy{1, 2, 4, 8, 16};

inline bool parse_int(const std::string &s, int &out) {
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc{} && ptr == s.data() + s.size();
}
inline bool parse_bool(const std::string &s, bool &out) {
    if (s == "1" || s == "on" || s == "true") { out = true; return true; }
    if (s == "0" || s == "off" || s == "false") { out = false; return true; }
    return false;
}
inline bool scale_valid(int n) { return std::find(kScales.begin(), kScales.end(), n) != kScales.end(); }
inline bool aniso_valid(unsigned n) { return std::find(kAnisotropy.begin(), kAnisotropy.end(), n) != kAnisotropy.end(); }

inline std::filesystem::path config_path() {
    const char *xdg = std::getenv("XDG_CONFIG_HOME"), *home = std::getenv("HOME");
    const std::filesystem::path root = xdg && *xdg ? xdg : home && *home ? std::filesystem::path(home) / ".config" : std::filesystem::temp_directory_path();
    return root / "resistance-recomp" / "native-settings.ini";
}

inline bool read(const std::filesystem::path &path, Settings &out, std::string &error) {
    std::ifstream in(path);
    if (!in) { error = "cannot read settings"; return false; }
    Settings s{};
    std::string line;
    bool version = false;
    unsigned line_no = 0;
    while (std::getline(in, line)) {
        ++line_no;
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos || eq == 0) { error = "invalid line " + std::to_string(line_no); return false; }
        const auto key = line.substr(0, eq), val = line.substr(eq + 1);
        int number = 0; bool flag = false;
        if (key == "version") {
            if (!parse_int(val, number) || number != 1 || version) { error = "unsupported or duplicate version"; return false; }
            version = true;
        } else if (key == "preset") {
            if (val == "original") s.preset = 0;
            else if (val == "hd") s.preset = 1;
            else if (val == "ultra") s.preset = 2;
            else if (val == "custom") s.preset = -1;
            else { error = "invalid preset"; return false; }
        } else if (key == "scale") {
            if (!parse_int(val, number) || !scale_valid(number)) { error = "invalid scale"; return false; }
            s.scale = number;
        } else if (key == "filter") {
            if (val == "original") s.enhanced_filter = false;
            else if (val == "enhanced") s.enhanced_filter = true;
            else { error = "invalid filter"; return false; }
        } else if (key == "anisotropy") {
            if (!parse_int(val, number) || number < 1 || !aniso_valid(static_cast<unsigned>(number))) { error = "invalid anisotropy"; return false; }
            s.anisotropy = static_cast<unsigned>(number);
        } else if (key == "fxaa" || key == "sharpen" || key == "fullscreen" || key == "performance_overlay") {
            if (!parse_bool(val, flag)) { error = "invalid boolean for " + key; return false; }
            if (key == "fxaa") s.fxaa = flag;
            else if (key == "sharpen") s.sharpen = flag;
            else if (key == "fullscreen") s.fullscreen = flag;
            else s.performance_overlay = flag;
        } else if (key == "vsync" || key == "invert_x" || key == "invert_y" || key == "mouse_invert_x" || key == "mouse_invert_y") {
            if (!parse_bool(val, flag)) { error = "invalid boolean for " + key; return false; }
            if (key == "vsync") s.vsync = flag; else if (key == "invert_x") s.invert_x = flag; else if (key == "invert_y") s.invert_y = flag;
            else if (key == "mouse_invert_x") s.mouse_invert_x = flag; else s.mouse_invert_y = flag;
        } else if (key == "window_size" || key == "sensitivity" || key == "deadzone" || key == "master_volume" || key == "input_mode" || key == "mouse_sensitivity" || key == "mouse_vertical_sensitivity") {
            if (!parse_int(val, number)) { error = "invalid number for " + key; return false; }
            if (key == "window_size" && number >= 0 && number <= 3) s.window_size = number;
            else if (key == "sensitivity" && number >= 25 && number <= 200) s.sensitivity = number;
            else if (key == "deadzone" && number >= 0 && number <= 50) s.deadzone = number;
            else if (key == "master_volume" && number >= 0 && number <= 100) s.master_volume = number;
            else if (key == "input_mode" && number >= 0 && number <= 2) s.input_mode = number;
            else if (key == "mouse_sensitivity" && number >= 25 && number <= 300) s.mouse_sensitivity = number;
            else if (key == "mouse_vertical_sensitivity" && number >= 25 && number <= 300) s.mouse_vertical_sensitivity = number;
            else { error = "out of range " + key; return false; }
        } else if (key == "twin_stick") {
            if (val == "face") s.twin_mode = 2;
            else if (val == "dpad") s.twin_mode = 1;
            else if (val == "off") s.twin_mode = 0;
            else { error = "invalid twin-stick mode"; return false; }
        } else { error = "unknown key " + key; return false; }
    }
    if (!version) { error = "missing version"; return false; }
    out = s;
    return true;
}

inline bool write(const std::filesystem::path &path, const Settings &s, std::string &error) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) { error = "cannot create config directory: " + ec.message(); return false; }
    const std::string temp = path.string() + ".tmp";
    {
        std::ofstream out(temp, std::ios::trunc);
        if (!out) { error = "cannot create temporary config"; return false; }
        const char *preset = s.preset == 0 ? "original" : s.preset == 1 ? "hd" : s.preset == 2 ? "ultra" : "custom";
        out << "# Resistance Retribution native settings; version 1\nversion=1\npreset=" << preset
            << "\nscale=" << s.scale << "\nfilter=" << (s.enhanced_filter ? "enhanced" : "original")
            << "\nanisotropy=" << s.anisotropy << "\nfxaa=" << s.fxaa << "\nsharpen=" << s.sharpen
            << "\nfullscreen=" << s.fullscreen << "\ntwin_stick=" << (s.twin_mode == 2 ? "face" : s.twin_mode == 1 ? "dpad" : "off")
            << "\nperformance_overlay=" << s.performance_overlay
            << "\nvsync=" << s.vsync << "\nwindow_size=" << s.window_size
            << "\nsensitivity=" << s.sensitivity << "\ndeadzone=" << s.deadzone
            << "\ninvert_x=" << s.invert_x << "\ninvert_y=" << s.invert_y
            << "\nmaster_volume=" << s.master_volume << "\ninput_mode=" << s.input_mode
            << "\nmouse_sensitivity=" << s.mouse_sensitivity << "\nmouse_vertical_sensitivity=" << s.mouse_vertical_sensitivity << "\nmouse_invert_x=" << s.mouse_invert_x
            << "\nmouse_invert_y=" << s.mouse_invert_y << "\n";
        out.flush();
        if (!out) { error = "failed writing config"; return false; }
    }
    std::filesystem::rename(temp, path, ec);
    if (ec) { error = "cannot install config: " + ec.message(); return false; }
    return true;
}

inline Settings load(const std::filesystem::path &path) {
    Settings s{};
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return s;
    std::string error;
    if (read(path, s, error)) return s;
    auto backup = std::filesystem::path(path.string() + ".invalid");
    for (unsigned n = 1; std::filesystem::exists(backup, ec); ++n) backup = path.string() + ".invalid." + std::to_string(n);
    std::filesystem::rename(path, backup, ec);
    std::cerr << "[settings] invalid configuration (" << error << "); " << (ec ? "quarantine failed" : "moved to " + backup.string()) << "; using defaults\n";
    std::string write_error;
    if (!ec && !write(path, s, write_error)) std::cerr << "[settings] default config not persisted: " << write_error << "\n";
    return s;
}

inline void set_preset(Settings &s, int preset) {
    s.preset = preset;
    if (preset == 0) { s.scale = 1; s.enhanced_filter = false; s.anisotropy = 1; s.fxaa = false; s.sharpen = false; }
    else if (preset == 1) { s.scale = 4; s.enhanced_filter = true; s.anisotropy = 4; s.fxaa = true; s.sharpen = false; }
    else if (preset == 2) { s.scale = 8; s.enhanced_filter = true; s.anisotropy = 8; s.fxaa = true; s.sharpen = true; }
}

inline void navigate(Settings &s, int &row, Action action, bool &apply, bool &cancel) {
    constexpr int count = 26;
    if (action == Action::Up) { row = (row + count - 1) % count; return; }
    if (action == Action::Down) { row = (row + 1) % count; return; }
    if (action == Action::Cancel) { cancel = true; return; }
    if (action == Action::Accept && row == 22) { apply = true; return; }
    if (action == Action::Accept && row == 23) { cancel = true; return; }
    if (action == Action::Accept && row == 24) { s = Settings{}; return; }
    const int d = action == Action::Left ? -1 : action == Action::Right || action == Action::Accept ? 1 : 0;
    if (!d || row >= 22) return;
    if (row == 0) s.fullscreen = !s.fullscreen;
    else if (row == 1) s.window_size = (s.window_size + d + 4) % 4;
    else if (row == 2) s.vsync = !s.vsync;
    else if (row == 3) { set_preset(s, (s.preset + d + 3) % 3); return; }
    else if (row == 4) { auto i = static_cast<int>(std::find(kScales.begin(), kScales.end(), s.scale) - kScales.begin()); s.scale = kScales[(i + d + 6) % 6]; }
    else if (row == 5) s.enhanced_filter = !s.enhanced_filter;
    else if (row == 6) { auto i = static_cast<int>(std::find(kAnisotropy.begin(), kAnisotropy.end(), s.anisotropy) - kAnisotropy.begin()); s.anisotropy = kAnisotropy[(i + d + 5) % 5]; }
    else if (row == 7) s.fxaa = !s.fxaa;
    else if (row == 8) s.sharpen = !s.sharpen;
    else if (row == 9) s.twin_mode = (s.twin_mode + d + 3) % 3;
    else if (row == 10) s.sensitivity = std::clamp(s.sensitivity + d * 25, 25, 200);
    else if (row == 11) s.deadzone = std::clamp(s.deadzone + d * 5, 0, 50);
    else if (row == 12) s.invert_x = !s.invert_x;
    else if (row == 13) s.invert_y = !s.invert_y;
    else if (row == 14) s.input_mode = (s.input_mode + d + 3) % 3;
    else if (row == 15) s.mouse_sensitivity = std::clamp(s.mouse_sensitivity + d * 25, 25, 300);
    else if (row == 16) s.mouse_vertical_sensitivity = std::clamp(s.mouse_vertical_sensitivity + d * 25, 25, 300);
    else if (row == 17) s.mouse_invert_x = !s.mouse_invert_x;
    else if (row == 18) s.mouse_invert_y = !s.mouse_invert_y;
    else if (row == 19) { s.input_mode = 0; s.mouse_sensitivity = 100; s.mouse_vertical_sensitivity = 100; s.mouse_invert_x = s.mouse_invert_y = false; s.sensitivity = 100; s.deadzone = 20; s.invert_x = s.invert_y = false; s.twin_mode = 2; }
    else if (row == 20) s.master_volume = std::clamp(s.master_volume + d * 10, 0, 100);
    else if (row == 21) s.performance_overlay = !s.performance_overlay;
    if (row >= 4 && row <= 8) s.preset = -1;
}

inline bool selftest() {
    const auto dir = std::filesystem::temp_directory_path() / ("resistance-settings-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto path = dir / "native-settings.ini";
    std::error_code ec; std::filesystem::create_directories(dir, ec); if (ec) return false;
    Settings s{}; set_preset(s, 2); s.twin_mode = 1; s.fullscreen = true; s.input_mode = 1; s.mouse_sensitivity = 175; s.mouse_vertical_sensitivity = 125; s.mouse_invert_y = true;
    std::string error; bool ok = write(path, s, error);
    Settings loaded{}; ok = ok && read(path, loaded, error) && loaded == s;
    Settings presets{}; int preset_row = 3; bool preset_apply = false, preset_cancel = false;
    navigate(presets, preset_row, Action::Right, preset_apply, preset_cancel);
    ok = ok && presets.preset == 1 && presets.scale == 4 && presets.enhanced_filter;
    navigate(presets, preset_row, Action::Right, preset_apply, preset_cancel);
    ok = ok && presets.preset == 2 && presets.scale == 8 && presets.sharpen;
    navigate(presets, preset_row, Action::Right, preset_apply, preset_cancel);
    ok = ok && presets.preset == 0 && presets.scale == 1 && !presets.enhanced_filter;
    int row = 3; bool apply = false, cancel = false;
    navigate(loaded, row, Action::Down, apply, cancel); navigate(loaded, row, Action::Right, apply, cancel);
    ok = ok && row == 4 && loaded.scale == 1 && !apply && !cancel;
    row = 24; navigate(loaded, row, Action::Accept, apply, cancel);
    ok = ok && loaded == Settings{};
    row = 22; navigate(loaded, row, Action::Accept, apply, cancel);
    ok = ok && apply && !cancel;
    apply = false; row = 23; navigate(loaded, row, Action::Accept, apply, cancel);
    ok = ok && cancel;
    { std::ofstream bad(path, std::ios::trunc); bad << "version=1\nscale=99\n"; }
    const auto recovered = load(path);
    ok = ok && recovered == Settings{} && std::filesystem::exists(path.string() + ".invalid");
    std::filesystem::remove(path, ec); std::filesystem::remove(path.string() + ".invalid", ec); std::filesystem::remove(dir, ec);
    return ok;
}

} // namespace pspweb::native
#endif
