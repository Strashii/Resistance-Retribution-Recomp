// Host entry for the web profile.  The same code builds natively (headless,
// dumps the framebuffer to a PPM for checking) and with Emscripten (presents
// every frame to a <canvas> from requestAnimationFrame).

#include "ge_gl.hpp"
#include "kernel.hpp"
#ifdef PSPWEB_OPENSSL_AES
#include "aes_cbc.hpp"
#include "kirk_crypto.hpp"
#include "savedata_crypto.hpp"
#endif
#include "checkpoint.hpp"
#ifdef PSPWEB_SDL
#include <ft2build.h>
#include FT_FREETYPE_H
#endif
#include "native_settings.hpp"
#include "native_input.hpp"

#include "psprecomp/elf32.hpp"
#include "psprecomp/interpreter.hpp"
#include "psprecomp/runtime.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <iomanip>
#include <memory>
#include <string>
#include <vector>

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#include <emscripten/html5.h>
#else
#include <EGL/egl.h>
#include <EGL/eglext.h>
#ifdef PSPWEB_SDL
#include <SDL2/SDL.h>
#endif
#include <atomic>
#include <chrono>
#include <thread>
#include <unistd.h>
#endif

namespace psprecomp {
void register_dynamic_code();
}

namespace {

constexpr std::uint32_t kWidth = 480u;
constexpr std::uint32_t kHeight = 272u;

struct Session {
    std::unique_ptr<psprecomp::Runtime> runtime;
    std::unique_ptr<pspweb::Kernel> kernel;
    std::unique_ptr<pspweb::GeGl> gl;     // null: software rendering; lives on the GE thread
    GLuint out_fbo{}, out_texture{};       // native presentation target
    std::vector<std::uint8_t> rgba = std::vector<std::uint8_t>(kWidth * kHeight * 4u);
    std::atomic<int> scale{1};             // GL internal resolution multiple (set on the GE thread)
    int max_scale{1};
    bool use_gl{};                         // the GL renderer is wanted (it may still be starting)
    std::atomic<bool> gl_ready{false};     // set on the GE thread once the renderer is up
    bool running{};
};

Session g_session;
std::filesystem::path g_dynamic_listing;
bool g_post_fxaa = false, g_post_sharpen = false, g_start_fullscreen = false;
#ifndef __EMSCRIPTEN__
pspweb::native::Settings g_native_settings{};
std::filesystem::path g_native_settings_file;

void apply_native_overrides(int argc, char **argv) {
    using namespace pspweb::native;
    g_native_settings_file = config_path();
    g_native_settings = load(g_native_settings_file);
    auto text_env = [](const char *key) -> std::string { const char *v = std::getenv(key); return v ? v : ""; };
    auto apply_preset_name = [](Settings &s, const std::string &v) {
        if (v == "original") set_preset(s, 0);
        else if (v == "hd") set_preset(s, 1);
        else if (v == "ultra" || v == "ultra-hd") set_preset(s, 2);
        else return false;
        return true;
    };
    std::string value = text_env("PSPWEB_PRESET");
    if (!value.empty() && !apply_preset_name(g_native_settings, value)) std::cerr << "[settings] ignored invalid PSPWEB_PRESET\n";
    value = text_env("PSPWEB_SCALE");
    if (!value.empty()) { int n = 0; if (parse_int(value, n) && scale_valid(n)) g_native_settings.scale = n; else std::cerr << "[settings] ignored invalid PSPWEB_SCALE\n"; }
    value = text_env("PSPWEB_TEXTURE_FILTER");
    if (value == "original") g_native_settings.enhanced_filter = false;
    else if (value == "enhanced") g_native_settings.enhanced_filter = true;
    else if (!value.empty()) std::cerr << "[settings] ignored invalid PSPWEB_TEXTURE_FILTER\n";
    value = text_env("PSPWEB_ANISOTROPY");
    if (!value.empty()) {
        if (value.ends_with('x')) value.pop_back();
        if (value == "off") value = "1";
        int n = 0; if (parse_int(value, n) && n > 0 && aniso_valid(static_cast<unsigned>(n))) g_native_settings.anisotropy = static_cast<unsigned>(n);
        else std::cerr << "[settings] ignored invalid PSPWEB_ANISOTROPY\n";
    }
    auto env_bool = [&](const char *key, bool &target) { const auto v = text_env(key); bool b = false; if (!v.empty()) { if (parse_bool(v, b)) target = b; else std::cerr << "[settings] ignored invalid " << key << "\n"; } };
    env_bool("PSPWEB_FXAA", g_native_settings.fxaa);
    env_bool("PSPWEB_SHARPEN", g_native_settings.sharpen);
    env_bool("PSPWEB_FULLSCREEN", g_native_settings.fullscreen);
    env_bool("PSPWEB_PERFORMANCE_OVERLAY", g_native_settings.performance_overlay);
    value = text_env("PSPWEB_TWINSTICK");
    if (value == "face") g_native_settings.twin_mode = 2;
    else if (value == "dpad") g_native_settings.twin_mode = 1;
    else if (value == "off") g_native_settings.twin_mode = 0;
    else if (!value.empty()) std::cerr << "[settings] ignored invalid PSPWEB_TWINSTICK\n";
    for (int i = 2; i + 1 < argc; ++i) {
        const std::string flag = argv[i], v = argv[i + 1];
        if (flag == "--preset") { if (!apply_preset_name(g_native_settings, v)) std::cerr << "[settings] ignored invalid --preset\n"; }
        else if (flag == "--scale") { int n = 0; if (parse_int(v, n) && scale_valid(n)) g_native_settings.scale = n; else std::cerr << "[settings] ignored invalid --scale\n"; }
        else if (flag == "--texture-filter") {
            if (v == "original") g_native_settings.enhanced_filter = false;
            else if (v == "enhanced") g_native_settings.enhanced_filter = true;
            else std::cerr << "[settings] ignored invalid --texture-filter\n";
        } else if (flag == "--anisotropy") {
            std::string a = v; if (a.ends_with('x')) a.pop_back(); if (a == "off") a = "1";
            int n = 0; if (parse_int(a, n) && n > 0 && aniso_valid(static_cast<unsigned>(n))) g_native_settings.anisotropy = static_cast<unsigned>(n);
            else std::cerr << "[settings] ignored invalid --anisotropy\n";
        } else if (flag == "--fxaa") { bool b = false; if (parse_bool(v, b)) g_native_settings.fxaa = b; }
        else if (flag == "--sharpen") { bool b = false; if (parse_bool(v, b)) g_native_settings.sharpen = b; }
        else if (flag == "--fullscreen") { bool b = false; if (parse_bool(v, b)) g_native_settings.fullscreen = b; }
        else if (flag == "--performance-overlay") { bool b = false; if (parse_bool(v, b)) g_native_settings.performance_overlay = b; }
        else if (flag == "--twin-stick") {
            if (v == "face") g_native_settings.twin_mode = 2;
            else if (v == "dpad") g_native_settings.twin_mode = 1;
            else if (v == "off") g_native_settings.twin_mode = 0;
            else std::cerr << "[settings] ignored invalid --twin-stick\n";
        }
    }
    if (g_native_settings.preset >= 0) {
        auto expected = pspweb::native::Settings{};
        pspweb::native::set_preset(expected, g_native_settings.preset);
        if (expected.scale != g_native_settings.scale || expected.enhanced_filter != g_native_settings.enhanced_filter ||
            expected.anisotropy != g_native_settings.anisotropy || expected.fxaa != g_native_settings.fxaa || expected.sharpen != g_native_settings.sharpen)
            g_native_settings.preset = -1;
    }
    g_session.scale.store(g_native_settings.scale);
    g_post_fxaa = g_native_settings.fxaa;
    g_post_sharpen = g_native_settings.sharpen;
    g_start_fullscreen = g_native_settings.fullscreen;
    std::cerr << "[settings] file=" << g_native_settings_file.string()
              << " precedence=command-line>environment>config>defaults scale=" << g_native_settings.scale << "\n";
}
#endif

[[maybe_unused]] int guest_exit_code(const std::string &reason) {
    return reason.empty() || reason == "exit" ? 0 : 1;
}

void capture_dynamic_code(std::uint32_t address, const std::uint32_t *words, std::size_t count) {
    std::ofstream out(g_dynamic_listing, std::ios::app);
    out << std::hex << std::uppercase << std::setfill('0') << std::setw(8) << address;
    for (std::size_t i = 0; i < count; ++i) out << ' ' << std::setw(8) << words[i];
    out << '\n';
}

bool start_session(const std::string &module_path, const std::string &disc_root,
                   const std::string &memstick_root, const std::string &guest_path,
                   const std::string &manifest = {}, const std::string &data_url = {}) {
    auto &s = g_session;
    s.runtime = std::make_unique<psprecomp::Runtime>();
    auto &rt = *s.runtime;
    const auto elf = psprecomp::Elf32Image::from_file(module_path);
    const std::uint32_t load_base = psprecomp::kDefaultPspUserLoadBase;
    const auto relocations = elf.load_and_relocate(rt.memory(), load_base);
    const auto module = elf.find_module_info(rt.memory(), load_base);
    if (!module) {
        std::cerr << "[pspweb] no module info in " << module_path << "\n";
        return false;
    }
    const auto imports = elf.scan_imports(rt.memory(), *module);

    std::uint32_t image_end = load_base;
    for (std::size_t i = 0; i < elf.segments().size(); ++i) {
        const auto &segment = elf.segments()[i];
        if (segment.type != 1u) continue;
        image_end = std::max(image_end, elf.segment_runtime_address(i, load_base) + segment.memory_size);
    }

    psprecomp::register_generated_functions(rt);
    psprecomp::register_dynamic_code();
    psprecomp::set_runtime_missing_code_handler(&psprecomp::run_dynamic_code);
#if !defined(__EMSCRIPTEN__)
    g_dynamic_listing = std::filesystem::path(module_path).parent_path() / "dynamic.txt";
    psprecomp::set_dynamic_code_capture(&capture_dynamic_code);
#endif
    s.kernel = std::make_unique<pspweb::Kernel>(rt);
    s.kernel->reserve(load_base, image_end - load_base, "module:" + module->name);
    s.kernel->set_roots(disc_root, memstick_root);
    s.kernel->set_flash_root(std::filesystem::path(module_path).parent_path() / "flash0");
    if (!manifest.empty() && !s.kernel->enable_webfs(manifest, data_url))
        std::cerr << "[pspweb] no disc manifest at " << manifest << ", using local files\n";
    s.kernel->add_main_module(*module, load_base, image_end - load_base);
    s.kernel->install(imports);
    s.kernel->boot(elf.runtime_entry(load_base), module->gp, guest_path);
    s.running = true;

    std::cout << "[pspweb] module " << module->name << " loaded at 0x" << std::hex << load_base << "-0x"
              << image_end << std::dec << ", " << imports.size() << " imports, " << relocations.total
              << " relocations, " << rt.function_count() << " registered entries\n";
    return true;
}

// Switches the GE to the GL backend; a GL ES 3 context must be current.
bool enable_gl() {
    auto &s = g_session;
    auto gl = std::make_unique<pspweb::GeGl>(s.runtime->memory());
#ifndef __EMSCRIPTEN__
    gl->set_texture_quality(g_native_settings.enhanced_filter, g_native_settings.anisotropy);
    gl->set_postprocess(g_native_settings.fxaa, g_native_settings.sharpen);
#endif
    gl->set_postprocess(g_post_fxaa, g_post_sharpen);
    if (!gl->init()) {
        std::cerr << "[pspweb] GL backend failed to initialize, using software rendering\n";
        return false;
    }
    s.gl = std::move(gl);
    s.kernel->ge().set_gl(s.gl.get());
    std::cout << "[pspweb] GL renderer: " << reinterpret_cast<const char *>(glGetString(GL_RENDERER)) << "\n";
    return true;
}

// Runs one guest frame; returns false when done.
bool step(double budget_ms) {
    auto &s = g_session;
    if (!s.running) return false;
    s.running = s.kernel->frame(budget_ms);
    if (s.use_gl) {
        s.kernel->ge_worker().post([] {
            if (auto *gl = g_session.gl.get()) gl->next_frame();
        });
    } else {
        s.kernel->read_framebuffer(s.rgba.data());
    }
    if (!s.running) std::cout << "[pspweb] guest stopped: " << s.kernel->halt_reason() << "\n";
    return s.running;
}

// Queues drawing the displayed framebuffer with GL into `fbo` (0 = the canvas),
// after the GE work queued so far.
void present_gl(GLuint fbo) {
    auto &s = g_session;
    const auto &d = s.kernel->display();
    auto &worker = s.kernel->ge_worker();
    worker.post([&worker, fb = d.framebuffer, stride = d.stride, format = d.format, fbo] {
        auto *gl = g_session.gl.get();
        if (gl == nullptr) return;
        const int scale = gl->render_scale();
        gl->present(fb, stride, format, fbo, static_cast<int>(kWidth) * scale, static_cast<int>(kHeight) * scale);
        worker.mark_presented();
    });
}

// Runs on the thread with the GL context: sets up the GL renderer.
bool enable_gl_here() {
    if (!enable_gl()) return false;
    g_session.max_scale = g_session.gl->max_render_scale();
    g_session.gl_ready.store(true);
    return true;
}

void write_ppm(const std::string &path, const std::vector<std::uint8_t> &rgba, std::uint32_t width, std::uint32_t height) {
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << width << " " << height << "\n255\n";
    for (std::uint32_t i = 0; i < width * height; ++i) out.write(reinterpret_cast<const char *>(&rgba[i * 4u]), 3);
}

// Size of the presented picture: the PSP screen times the internal scale.
int out_width() { return static_cast<int>(kWidth) * g_session.scale.load(); }
int out_height() { return static_cast<int>(kHeight) * g_session.scale.load(); }

} // namespace

#if defined(__EMSCRIPTEN__)

namespace {
double g_last_frame_ms = 0.0;
double g_budget_ms = 12.0; // per-step guest time limit (?budget=N in the page URL)

// ?profile in the page URL sets PSPWEB_FRAME_PROFILE: a breakdown of each
// game frame is shown in the status bar every 60 frames.
struct WebProfile {
    bool enabled = std::getenv("PSPWEB_FRAME_PROFILE") != nullptr;
    int frames = 0, steps = 0;
    double step_ms = 0.0, ge_busy_from = 0.0, ge_wait_from = 0.0, gl_from = 0.0;
} g_web_profile;

void report_web_profile() {
    auto &p = g_web_profile;
    if (!p.enabled || ++p.frames < 60) return;
    auto &s = g_session;
    auto &worker = s.kernel->ge_worker();
    const double steps = std::max(p.steps, 1);
    const double ge_ms = (worker.busy_ms() - p.ge_busy_from) / steps;
    const double wait_ms = (s.kernel->ge_wait_ms() - p.ge_wait_from) / steps;
    const bool ready = s.gl_ready.load();
    const double gl_ms = ready ? s.gl->flush_ms() / steps : 0.0;
    // With a GE thread the guest's own time excludes waiting for it; without
    // one the GE runs inside the guest's time.
    const double game_ms = p.step_ms / steps - (worker.threaded() ? wait_ms : ge_ms);
    auto &ge = s.kernel->ge();
    char text[256];
    std::snprintf(text, sizeof text, "game %.1f | GE %.1f%s (GL %.1f) | waiting for GE %.1f | draws %.0f | tris %.0fk | readbacks %.1f",
                  game_ms, ge_ms, worker.threaded() ? " on its own thread" : "", gl_ms, wait_ms,
                  ready ? s.gl->draw_calls() / steps : 0.0, static_cast<double>(ge.stats().triangles) / steps / 1000.0,
                  ready ? s.gl->downloads() / steps : 0.0);
    EM_ASM({ if (Module.pspProfile) Module.pspProfile(UTF8ToString($0)); }, text);
    ge.reset_stats();
    if (ready) s.gl->reset_counters();
    p = WebProfile{};
    p.ge_busy_from = worker.busy_ms();
    p.ge_wait_from = s.kernel->ge_wait_ms();
}

void web_frame() {
    auto &s = g_session;
    auto &worker = s.kernel->ge_worker();
    // Advance the guest at the PSP's 59.94 Hz regardless of the display rate.
    const double now = emscripten_get_now();
    static double ge_busy_last = 0.0, ge_wait_last = 0.0;
    if (g_last_frame_ms == 0.0) g_last_frame_ms = now - 16.683;
    int frames = 0;
    while (now - g_last_frame_ms >= 16.683 && frames < 2) {
        g_last_frame_ms += 16.683;
        step(g_budget_ms);
        ++frames;
    }
    g_web_profile.steps += frames;
    if (now - g_last_frame_ms > 100.0) g_last_frame_ms = now;
    if (frames == 0) return;
    const double stepped = emscripten_get_now();
    g_web_profile.step_ms += stepped - now;
    if (s.use_gl) {
        present_gl(0);
        report_web_profile();
        // The frame's cost is whichever thread was busier: the guest (not
        // counting time spent waiting for the GE) or the GE.
        const double ge_busy = worker.busy_ms(), ge_wait = s.kernel->ge_wait_ms();
        double cost = stepped - now - (ge_wait - ge_wait_last);
        if (worker.threaded()) cost = std::max(cost, ge_busy - ge_busy_last);
        ge_busy_last = ge_busy;
        ge_wait_last = ge_wait;
        EM_ASM({ if (Module.pspFrame) Module.pspFrame($0, $1, $2, $3); }, cost, frames, emscripten_get_now() - now, worker.busy_ms());
    } else {
        EM_ASM({ if (Module.pspPresent) Module.pspPresent(HEAPU8.subarray($0, $0 + $1 * $2 * 4), $1, $2); },
               s.rgba.data(), kWidth, kHeight);
    }
    if (!s.running) {
        EM_ASM({ if (Module.pspStatus) Module.pspStatus(UTF8ToString($0)); }, s.kernel->halt_reason().c_str());
    }
}
} // namespace

// Sets the internal resolution (1..4 times 480x272) and resizes the canvas.
// Returns the scale that will be used, or 0 while the GL renderer is not up yet.
extern "C" EMSCRIPTEN_KEEPALIVE int pspweb_set_render_scale(int scale) {
    auto &s = g_session;
    if (!s.gl_ready.load()) return 0;
    scale = std::clamp(scale, 1, s.max_scale);
    s.kernel->ge_worker().post([scale] {
        auto *gl = g_session.gl.get();
        const int used = gl->set_render_scale(scale);
        emscripten_set_canvas_element_size("#canvas", static_cast<int>(kWidth) * used, static_cast<int>(kHeight) * used);
        g_session.scale.store(used);
    });
    return scale;
}

// Mixed audio goes to the page, which plays it through Web Audio.
void web_audio_sink(const std::int16_t *samples, std::uint32_t frames) {
    EM_ASM({ if (Module.pspAudio) Module.pspAudio(HEAP16.subarray($0 >> 1, ($0 >> 1) + $1 * 2)); }, samples, frames);
}

extern "C" EMSCRIPTEN_KEEPALIVE void pspweb_set_pad(std::uint32_t buttons, std::uint32_t lx, std::uint32_t ly) {
    if (g_session.kernel) g_session.kernel->set_pad(buttons, static_cast<std::uint8_t>(lx), static_cast<std::uint8_t>(ly));
}

extern "C" EMSCRIPTEN_KEEPALIVE void pspweb_save_choice(int index) {
    if (g_session.kernel) g_session.kernel->savedata_choose(index);
}

namespace {
// Creates the WebGL2 context on the calling thread (the GE thread when there
// is one: the canvas has been handed to it) and the GL renderer.
void init_web_gl(bool threaded) {
    EmscriptenWebGLContextAttributes attributes;
    emscripten_webgl_init_context_attributes(&attributes);
    attributes.majorVersion = 2;
    attributes.minorVersion = 0;
    attributes.alpha = false;
    attributes.depth = false;
    attributes.stencil = false;
    attributes.antialias = false;
    attributes.preserveDrawingBuffer = false;
    if (threaded) attributes.proxyContextToMainThread = EMSCRIPTEN_WEBGL_CONTEXT_PROXY_DISALLOW;
    const EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context = emscripten_webgl_create_context("#canvas", &attributes);
    if (context <= 0) {
        std::cerr << "[pspweb] WebGL2 is not available, using software rendering\n";
        return;
    }
    emscripten_webgl_make_context_current(context);
    enable_gl_here();
}
} // namespace

int main() {
    const bool streamed = std::ifstream("/game/disc.manifest").good();
    if (!start_session("/game/EBOOT.BIN", "/game/disc", "/game/ms0", PSPWEB_GUEST_PATH,
                       streamed ? "/game/disc.manifest" : "", "disc"))
        return 1;
    // The GE gets a thread of its own (with the canvas) unless ?threads=0 or the
    // browser cannot draw WebGL2 on an OffscreenCanvas.
    const bool threaded = EM_ASM_INT({
        if (/[?&]threads=0(&|$)/.test(location.search)) return 0;
        try {
            return typeof OffscreenCanvas != 'undefined' && !!new OffscreenCanvas(1, 1).getContext('webgl2') ? 1 : 0;
        } catch (e) {
            return 0;
        }
    }) != 0;
    g_budget_ms = EM_ASM_DOUBLE({ var m = /[?&]budget=([0-9.]+)/.exec(location.search); return m ? parseFloat(m[1]) : 12.0; });
    std::cout << "[pspweb] step budget " << g_budget_ms << " ms\n";
    g_session.use_gl = true;
    if (threaded) {
        g_session.kernel->ge_worker().start([] { init_web_gl(true); }, "#canvas");
    } else {
        init_web_gl(false);
    }
    std::cout << "[pspweb] GE " << (g_session.kernel->ge_worker().threaded() ? "on its own thread" : "on the main thread") << "\n";
    g_session.kernel->set_audio_sink(&web_audio_sink);
    EM_ASM({ if (Module.pspStatus) Module.pspStatus("running"); });
    emscripten_set_main_loop(web_frame, 0, false);
    return 0;
}

#else

namespace {
// Headless GL ES 3 context (Mesa surfaceless platform) for testing the GL path.
bool create_headless_gl() {
    auto get_display = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
    EGLDisplay display = get_display != nullptr
        ? get_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr)
        : eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major = 0, minor = 0;
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, &major, &minor)) {
        std::cerr << "[pspweb] EGL initialisation failed\n";
        return false;
    }
    eglBindAPI(EGL_OPENGL_ES_API);
    const EGLint config_attributes[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE};
    EGLConfig config = nullptr;
    EGLint count = 0;
    eglChooseConfig(display, config_attributes, &config, 1, &count);
    const EGLint context_attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE};
    EGLContext context = eglCreateContext(display, count > 0 ? config : EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, context_attributes);
    if (context == EGL_NO_CONTEXT || !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context)) {
        std::cerr << "[pspweb] EGL context creation failed (0x" << std::hex << eglGetError() << std::dec << ")\n";
        return false;
    }
    return true;
}

// Dumps are GL captures at the internal scale, or the guest framebuffer.
std::uint32_t capture_width() { return g_session.gl ? static_cast<std::uint32_t>(out_width()) : kWidth; }
std::uint32_t capture_height() { return g_session.gl ? static_cast<std::uint32_t>(out_height()) : kHeight; }

// --wav: everything the game plays, written out at the end.
std::vector<std::int16_t> g_wav;
void wav_sink(const std::int16_t *samples, std::uint32_t frames) { g_wav.insert(g_wav.end(), samples, samples + frames * 2u); }

void write_wav(const std::string &path) {
    std::ofstream out(path, std::ios::binary);
    auto u32 = [&](std::uint32_t v) { out.write(reinterpret_cast<const char *>(&v), 4); };
    auto u16 = [&](std::uint16_t v) { out.write(reinterpret_cast<const char *>(&v), 2); };
    const auto bytes = static_cast<std::uint32_t>(g_wav.size() * 2u);
    out.write("RIFF", 4); u32(36u + bytes); out.write("WAVEfmt ", 8);
    u32(16u); u16(1u); u16(2u); u32(44100u); u32(44100u * 4u); u16(4u); u16(16u);
    out.write("data", 4); u32(bytes);
    out.write(reinterpret_cast<const char *>(g_wav.data()), bytes);
}

// Presents with GL and reads the result back into session.rgba (top row first).
void capture_gl() {
    auto &s = g_session;
    if (!s.gl) return;
    present_gl(s.out_fbo);
    s.kernel->ge_worker().call([] {
        auto &session = g_session;
        const auto width = static_cast<std::uint32_t>(out_width()), height = static_cast<std::uint32_t>(out_height());
        std::vector<std::uint8_t> pixels(width * height * 4u);
        glBindFramebuffer(GL_FRAMEBUFFER, session.out_fbo);
        glReadPixels(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        session.rgba.resize(width * height * 4u);
        for (std::uint32_t y = 0; y < height; ++y)
            std::memcpy(&session.rgba[y * width * 4u], &pixels[(height - 1u - y) * width * 4u], width * 4u);
    });
}

// Runs on the GE thread: headless GL context, renderer and capture target.
void init_native_gl() {
    auto &s = g_session;
    if (!create_headless_gl() || !enable_gl_here()) return;
    s.scale.store(s.gl->set_render_scale(s.scale.load()));
    glGenTextures(1, &s.out_texture);
    glBindTexture(GL_TEXTURE_2D, s.out_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, out_width(), out_height(), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &s.out_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, s.out_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s.out_texture, 0);
}
} // namespace

#ifdef PSPWEB_SDL
// Interactive native window: SDL2 window + GLES3 context (owned by the GE thread), SDL audio, keyboard/gamepad.
// Usage: pspweb_resistance_sdl <EBOOT.BIN> --disc dir --ms dir --window [--scale N] [--budget ms]
namespace {
SDL_Window *g_window = nullptr;
SDL_GLContext g_glctx = nullptr;
SDL_AudioDeviceID g_audio = 0;
int g_windowed_width = 960, g_windowed_height = 544;
bool g_show_overlay = false;
std::atomic<std::uint64_t> g_presented_total{0}, g_audio_underrun_total{0};
struct OverlayVertex { float x, y; std::uint8_t r, g, b, a; };
GLuint g_overlay_program = 0, g_overlay_vao = 0, g_overlay_vbo = 0;
const char *g_overlay_vs = "#version 300 es\nlayout(location=0) in vec2 p;layout(location=1) in vec4 c;out vec4 v;void main(){gl_Position=vec4(p,0,1);v=c;}";
const char *g_overlay_fs = "#version 300 es\nprecision mediump float;in vec4 v;out vec4 o;void main(){o=v;}";
GLuint overlay_shader(GLenum type, const char *source) { GLuint s=glCreateShader(type); glShaderSource(s,1,&source,nullptr); glCompileShader(s); GLint ok=0; glGetShaderiv(s,GL_COMPILE_STATUS,&ok); if(!ok){glDeleteShader(s);return 0;} return s; }
bool init_overlay() { auto vs=overlay_shader(GL_VERTEX_SHADER,g_overlay_vs), fs=overlay_shader(GL_FRAGMENT_SHADER,g_overlay_fs); if(!vs||!fs)return false; g_overlay_program=glCreateProgram();glAttachShader(g_overlay_program,vs);glAttachShader(g_overlay_program,fs);glLinkProgram(g_overlay_program);glDeleteShader(vs);glDeleteShader(fs);GLint ok=0;glGetProgramiv(g_overlay_program,GL_LINK_STATUS,&ok);if(!ok)return false;glGenVertexArrays(1,&g_overlay_vao);glGenBuffers(1,&g_overlay_vbo);glBindVertexArray(g_overlay_vao);glBindBuffer(GL_ARRAY_BUFFER,g_overlay_vbo);glEnableVertexAttribArray(0);glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,sizeof(OverlayVertex),nullptr);glEnableVertexAttribArray(1);glVertexAttribPointer(1,4,GL_UNSIGNED_BYTE,GL_TRUE,sizeof(OverlayVertex),reinterpret_cast<void*>(offsetof(OverlayVertex,r)));glBindVertexArray(0);return true; }
void overlay_rect(std::vector<OverlayVertex>&v,float x,float y,float w,float h,std::uint32_t c){auto add=[&](float a,float b){v.push_back({a*2-1,1-b*2,(std::uint8_t)(c>>24),(std::uint8_t)(c>>16),(std::uint8_t)(c>>8),(std::uint8_t)c});};add(x,y);add(x+w,y);add(x+w,y+h);add(x,y);add(x+w,y+h);add(x,y+h);}
void overlay_text(std::vector<OverlayVertex>&v,float x,float y,const std::string&text,int point_size=18,bool strong=false,std::uint32_t color=0xE4E5DFFFu){
    static FT_Library lib=nullptr;static FT_Face regular=nullptr,bold=nullptr;
    if(!lib){if(FT_Init_FreeType(&lib))return;
        std::error_code ec;
        const auto executable = std::filesystem::read_symlink("/proc/self/exe", ec);
        if (ec) return;
        const auto fonts = executable.parent_path() / "fonts";
        if(FT_New_Face(lib,(fonts/"Carlito-Regular.ttf").c_str(),0,&regular)||
           FT_New_Face(lib,(fonts/"Carlito-Bold.ttf").c_str(),0,&bold))return;}
    int w=0,h=0;SDL_GL_GetDrawableSize(g_window,&w,&h);if(w<=0||h<=0)return;
    FT_Face face=strong?bold:regular;
    FT_Set_Pixel_Sizes(face,0,static_cast<FT_UInt>(std::lround(point_size*std::clamp(h/720.0f,1.0f,3.0f))));
    int pen_x=static_cast<int>(x*w),baseline=static_cast<int>(y*h)+static_cast<int>(point_size*std::clamp(h/720.0f,1.0f,3.0f));
    for(unsigned char ch:text){if(FT_Load_Char(face,ch,FT_LOAD_RENDER))continue;auto&g=face->glyph;
        for(unsigned row=0;row<g->bitmap.rows;++row)for(unsigned col=0;col<g->bitmap.width;++col){
            int px=pen_x+g->bitmap_left+static_cast<int>(col),py=baseline-g->bitmap_top+static_cast<int>(row);
            if(px<0||py<0||px>=w||py>=h)continue;
            const unsigned alpha=g->bitmap.buffer[row*g->bitmap.pitch+col];
            if(alpha<12)continue;
            overlay_rect(v,static_cast<float>(px)/w,static_cast<float>(py)/h,1.0f/w,1.0f/h,(color&0xFFFFFF00u)|alpha);
        }pen_x+=g->advance.x>>6;
    }
}
void draw_overlay(const std::string&text){if(!g_overlay_program&&!init_overlay())return;std::vector<OverlayVertex>v;overlay_rect(v,0.01f,0.01f,0.52f,0.19f,0x000000C0u);float y=0.018f;std::istringstream lines(text);std::string line;while(std::getline(lines,line)){overlay_text(v,0.02f,y,line);y+=0.031f;}glUseProgram(g_overlay_program);glBindVertexArray(g_overlay_vao);glBindBuffer(GL_ARRAY_BUFFER,g_overlay_vbo);glBufferData(GL_ARRAY_BUFFER,v.size()*sizeof(OverlayVertex),v.data(),GL_STREAM_DRAW);glDisable(GL_DEPTH_TEST);glDisable(GL_SCISSOR_TEST);glEnable(GL_BLEND);glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);glDrawArrays(GL_TRIANGLES,0,v.size());glDisable(GL_BLEND);glBindVertexArray(0);}

constexpr std::array<int,7> kSettingsPageStarts{0,3,9,20,21,22,26};
struct SettingsHit { int tab{-1}, row{-1}, direction{}; };
SettingsHit settings_hit(float x,float y,int selected) {
    for(int tab=0;tab<6;++tab){const float left=.13f+tab*.122f;
        if(x>=left&&x<left+.112f&&y>=.155f&&y<.199f)return {tab,-1,0};}
    int page=0;while(page<5&&selected>=kSettingsPageStarts[page+1])++page;
    const int first=page==2?std::clamp(selected-3,9,14):kSettingsPageStarts[page];
    for(int row=first;row<std::min(first+6,kSettingsPageStarts[page+1]);++row){const float top=.235f+(row-first)*.071f;
        if(x>=.13f&&x<.87f&&y>=top&&y<top+.059f)
            return {-1,row,x>=.61f&&x<.68f?-1:x>=.81f&&x<.87f?1:0};}
    return {};
}
bool settings_hit_selftest(){
    auto tab=settings_hit(.13f,.17f,0);auto row=settings_hit(.2f,.24f,0);
    auto left=settings_hit(.64f,.24f,0),right=settings_hit(.84f,.24f,0);
    auto scrolled=settings_hit(.2f,.24f,19);
    return tab.tab==0&&row.row==0&&left.direction==-1&&right.direction==1&&scrolled.row==14&&settings_hit(.01f,.01f,0).row==-1;
}
void draw_settings_overlay(const pspweb::native::Settings &s, int selected, bool controller_connected, int hovered) {
    if (!g_overlay_program && !init_overlay()) return;
    std::vector<OverlayVertex> v;
    overlay_rect(v, 0, 0, 1, 1, 0x050709D8u);
    overlay_rect(v, .10f, .045f, .80f, .91f, 0x1A2025F8u);
    overlay_rect(v, .10f, .045f, .006f, .91f, 0xB68B45FFu);
    overlay_rect(v, .13f, .14f, .74f, .002f, 0x826B48FFu);
    overlay_text(v,.13f,.055f,"RESISTANCE: RETRIBUTION",32,true,0xF0E9DBFFu);
    overlay_text(v,.13f,.106f,"Native PC Edition  |  Tsukune Recomp Project",19,false,0xC0B8A8FFu);
    const char *preset=s.preset==0?"ORIGINAL":s.preset==1?"HD":s.preset==2?"ULTRA HD":"CUSTOM";
    const char *twin=s.twin_mode==2?"FACE":s.twin_mode==1?"DPAD":"OFF";
    const std::array<std::string,26> labels{"Window mode","Output size","VSync",
        "Preset","Internal scale","Texture filtering","Anisotropic filtering","FXAA","Sharpening",
        "Twin stick mapping","Right stick sensitivity","Deadzone","Invert horizontal","Invert vertical",
        "Input mode","Mouse sensitivity","Vertical sensitivity","Invert mouse horizontal","Invert mouse vertical","Restore default controls",
        "Master volume","Runtime statistics","Save settings","Resume game","Restore defaults","Quit game"};
    const std::array<std::string,4> sizes{"480X272","960X544","1440X816","1920X1088"};
    std::array<std::string,26> values{s.fullscreen?"FULLSCREEN":"WINDOWED",sizes[s.window_size],s.vsync?"ON":"OFF",preset,
        std::to_string(s.scale)+"X",s.enhanced_filter?"ENHANCED":"ORIGINAL",s.anisotropy==1?"OFF":std::to_string(s.anisotropy)+"X",
        s.fxaa?"ON":"OFF",s.sharpen?"ON":"OFF",twin,std::to_string(s.sensitivity)+"%",std::to_string(s.deadzone)+"%",
        s.invert_x?"ON":"OFF",s.invert_y?"ON":"OFF",
        s.input_mode==0?"AUTO":s.input_mode==1?"KEYBOARD + MOUSE":"GAMEPAD",std::to_string(s.mouse_sensitivity)+"%",std::to_string(s.mouse_vertical_sensitivity)+"%",s.mouse_invert_x?"ON":"OFF",s.mouse_invert_y?"ON":"OFF","",
        std::to_string(s.master_volume)+"%",s.performance_overlay?"ON":"OFF","","","",""};
    const auto &starts=kSettingsPageStarts;
    constexpr std::array<const char*,6> categories{"DISPLAY","GRAPHICS","CONTROLS","AUDIO","PERFORMANCE","SYSTEM"};
    int page=0;while(page<5&&selected>=starts[page+1])++page;
    for(int tab=0;tab<6;++tab){float x=.13f+tab*.122f;
        overlay_rect(v,x,.155f,.112f,.044f,tab==page?0x80633AFFu:0x30373AFFu);
        overlay_text(v,x+.008f,.162f,categories[tab],17,tab==page);}
    int first=page==2?std::clamp(selected-3,9,14):starts[page];
    for(int i=first;i<std::min(first+6,starts[page+1]);++i){float y=.235f+(i-first)*.071f;
        overlay_rect(v,.13f,y,.74f,.059f,(i==selected||i==hovered)?0x675639FFu:0x282F34FFu);
        overlay_rect(v,.13f,y,.005f,.059f,(i==selected||i==hovered)?0xE1AD60FFu:0x515B60FFu);
        overlay_text(v,.15f,y+.012f,labels[i],22,i==selected);
        if(!values[i].empty()){
            overlay_text(v,.625f,y+.012f,"<",22,true,0xD5A45CFFu);
            overlay_text(v,.69f,y+.012f,values[i],22,true,i==selected?0xF3C982FFu:0xD8D9D3FFu);
            overlay_text(v,.835f,y+.012f,">",22,true,0xD5A45CFFu);
        }}
    const std::array<const char*,26> descriptions{"Choose borderless fullscreen or a resizable window.","Set the window size used at startup.","Synchronize frame presentation with the display.","Apply a tuned group of graphics settings.","Raise the internal 3D rendering resolution.","Choose original or enhanced texture sampling.","Improve angled texture clarity.","Smooth jagged edges after rendering.","Restore fine detail after scaling.","Map the right stick to PSP aim controls.","Adjust right stick response strength.","Ignore small right stick movement.","Reverse horizontal right stick input.","Reverse vertical right stick input.","Choose automatic, keyboard and mouse, or gamepad input.","Change mouse distance per camera step.","Scale vertical mouse movement independently.","Reverse horizontal mouse look.","Reverse vertical mouse look.","Restore default keyboard, mouse and controller options.","Set overall native audio output level.","Show FPS, frame time and renderer statistics.","Apply and write settings to the existing INI file.","Return to the game without changing settings.","Reset the draft to default settings.","Exit the native application after confirmation."};
    if(page==2) overlay_text(v,.13f,.68f,"WASD move   Mouse1 fire   Mouse2 grenade   Shift aim",17,false,0xD4C7AFFFu);
    if(page==2) overlay_text(v,.13f,.715f,"Q weapons   R reload   E interact   C crouch   F8 cursor",17,false,0xD4C7AFFFu);
    overlay_text(v,.13f,.755f,descriptions[selected],20,false,0xC5BDAFFFu);
    overlay_text(v,.13f,.80f,controller_connected?"Controller connected":"Controller disconnected",18,false,controller_connected?0xB8C8B8FFu:0xC9AA93FFu);
    overlay_text(v,.13f,.85f,"D-pad / Arrows: select   Left / Right: change",18);
    overlay_text(v,.13f,.89f,"A / Enter: confirm   B / Esc: resume   F8 - Release / Capture Mouse",18);
    glUseProgram(g_overlay_program);glBindVertexArray(g_overlay_vao);glBindBuffer(GL_ARRAY_BUFFER,g_overlay_vbo);
    glBufferData(GL_ARRAY_BUFFER,v.size()*sizeof(OverlayVertex),v.data(),GL_STREAM_DRAW);
    glDisable(GL_DEPTH_TEST);glDisable(GL_SCISSOR_TEST);glDisable(GL_CULL_FACE);glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);glDrawArrays(GL_TRIANGLES,0,static_cast<GLsizei>(v.size()));
    glDisable(GL_BLEND);glBindVertexArray(0);
}

std::uint32_t keyboard_psp_bit(SDL_Scancode key) {
    switch(key) {
    case SDL_SCANCODE_SPACE: case SDL_SCANCODE_E: return 0x4000u;
    case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_C: return 0x2000u;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return 0x0008u;
    case SDL_SCANCODE_UP: case SDL_SCANCODE_LSHIFT: return 0x0010u;
    case SDL_SCANCODE_RIGHT: return 0x0020u;
    case SDL_SCANCODE_DOWN: return 0x0040u;
    case SDL_SCANCODE_LEFT: return 0x0080u;
    case SDL_SCANCODE_R: return 0x0080u;
    case SDL_SCANCODE_Q: return 0x1000u;
    default: return 0u;
    }
}
bool keyboard_psp_selftest() {
    return keyboard_psp_bit(SDL_SCANCODE_SPACE)==0x4000u && keyboard_psp_bit(SDL_SCANCODE_RETURN)==0x8u &&
           keyboard_psp_bit(SDL_SCANCODE_ESCAPE)==0x2000u && keyboard_psp_bit(SDL_SCANCODE_UP)==0x10u &&
           keyboard_psp_bit(SDL_SCANCODE_DOWN)==0x40u && keyboard_psp_bit(SDL_SCANCODE_LEFT)==0x80u &&
           keyboard_psp_bit(SDL_SCANCODE_RIGHT)==0x20u && keyboard_psp_bit(SDL_SCANCODE_LSHIFT)==0x10u && keyboard_psp_bit(SDL_SCANCODE_R)==0x80u;
}
bool settings_controller_action(Uint8 button, pspweb::native::Action &action) {
    using pspweb::native::Action;
    switch (button) {
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: action = Action::Up; return true;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: action = Action::Down; return true;
        case SDL_CONTROLLER_BUTTON_DPAD_UP: action = Action::Up; return true;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: action = Action::Down; return true;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: action = Action::Left; return true;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: action = Action::Right; return true;
        case SDL_CONTROLLER_BUTTON_A: action = Action::Accept; return true;
        case SDL_CONTROLLER_BUTTON_B: action = Action::Cancel; return true;
        default: return false;
    }
}

bool settings_controller_selftest() {
    pspweb::native::Settings s{}; int row = 0; bool apply = false, cancel = false;
    pspweb::native::Action action{};
    bool ok = settings_controller_action(SDL_CONTROLLER_BUTTON_DPAD_DOWN, action) && action == pspweb::native::Action::Down;
    pspweb::native::navigate(s, row, action, apply, cancel);
    ok = ok && settings_controller_action(SDL_CONTROLLER_BUTTON_DPAD_RIGHT, action) && action == pspweb::native::Action::Right;
    pspweb::native::navigate(s, row, action, apply, cancel);
    ok = ok && row == 1 && s.window_size == 2;
    ok = ok && settings_controller_action(SDL_CONTROLLER_BUTTON_B, action) && action == pspweb::native::Action::Cancel;
    pspweb::native::navigate(s, row, action, apply, cancel);
    return ok && cancel;
}

// Host-side audio diagnostics (PSPWEB_AUDIO_DIAG=1), updated by the sink on the main thread.
struct SdlAudioStats {
    std::uint32_t min_q = ~0u, max_q = 0, empty = 0, drops = 0, chunks = 0, frames = 0, refills = 0, queue_errors = 0, ring[64]{};
    std::uint64_t queue_start = 0, queued_guest = 0, queued_silence = 0;
} g_astats;

void sdl_audio_sink(const std::int16_t *samples, std::uint32_t frames) {
    if (g_audio == 0) return;
    {
        const std::uint32_t q = SDL_GetQueuedAudioSize(g_audio);
        if (g_astats.chunks == 0u) g_astats.queue_start = q;
        g_astats.min_q = std::min(g_astats.min_q, q); g_astats.max_q = std::max(g_astats.max_q, q);
        g_astats.empty += q == 0; if (q == 0) g_audio_underrun_total.fetch_add(1, std::memory_order_relaxed); ++g_astats.chunks; g_astats.frames += frames;
        g_astats.ring[g_astats.chunks % 64u] = q / 4u * 1000u / 44100u; // ms
    }
    // Keep latency bounded: drop when more than ~120 ms is already queued.
    if (SDL_GetQueuedAudioSize(g_audio) > 44100u * 4u * 120u / 1000u) { ++g_astats.drops; return; }
    // Producer and consumer run at the same rate, so after any hitch the queue stays near empty and underruns every
    // frame. When it falls below ~11 ms, restore ~45 ms of margin with silence (one short gap instead of a steady crackle).
    if (const std::uint32_t q = SDL_GetQueuedAudioSize(g_audio); q < 44100u * 4u * 11u / 1000u) {
        static const std::vector<std::int16_t> silence(44100u * 2u * 45u / 1000u, 0);
        const std::uint32_t want = 44100u * 4u * 45u / 1000u;
        if (SDL_QueueAudio(g_audio, silence.data(), want - q) == 0) g_astats.queued_silence += want - q;
        else ++g_astats.queue_errors;
        ++g_astats.refills;
    }
    std::vector<std::int16_t> adjusted;
    if (g_native_settings.master_volume != 100) {
        adjusted.assign(samples, samples + frames * 2u);
        for (auto &sample : adjusted) sample = static_cast<std::int16_t>(static_cast<int>(sample) * g_native_settings.master_volume / 100);
        samples = adjusted.data();
    }
    if (SDL_QueueAudio(g_audio, samples, frames * 4u) == 0) g_astats.queued_guest += frames * 4u;
    else ++g_astats.queue_errors;
}

void init_sdl_gl() {
    SDL_GL_MakeCurrent(g_window, g_glctx);
    SDL_GL_SetSwapInterval(g_native_settings.vsync && std::getenv("PSPWEB_NOVSYNC") == nullptr ? 1 : 0);
    if (!enable_gl_here()) return;
    g_session.scale.store(g_session.gl->set_render_scale(g_session.scale.load()));
    GLint max_texture = 0, max_renderbuffer = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_texture); glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &max_renderbuffer);
    std::cerr << "[renderer] " << glGetString(GL_RENDERER) << ", internal=" << 480 * g_session.gl->render_scale()
              << "x" << 272 * g_session.gl->render_scale() << " max_tex/rb=" << max_texture << "/" << max_renderbuffer << "\n";
}

int run_interactive(const std::string &module, const std::string &disc, const std::string &ms, int scale, double budget,
                    const std::filesystem::path &checkpoint_path, std::vector<pspweb::ReplayInputFrame> replay,
                    const std::vector<std::string> &restart_args) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) { std::cerr << SDL_GetError() << "\n"; return 1; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    static constexpr int initial_widths[]{480,960,1440,1920}, initial_heights[]{272,544,816,1088};
    g_windowed_width=initial_widths[g_native_settings.window_size]; g_windowed_height=initial_heights[g_native_settings.window_size];
    g_window = SDL_CreateWindow("Resistance: Retribution | Tsukune Recomp Project", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, g_windowed_width, g_windowed_height,
                                SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    if (g_window == nullptr) { std::cerr << SDL_GetError() << "\n"; return 1; }
    if (g_start_fullscreen && SDL_SetWindowFullscreen(g_window, SDL_WINDOW_FULLSCREEN_DESKTOP) != 0)
        std::cerr << "[renderer] borderless fullscreen failed: " << SDL_GetError() << "\n";
    g_glctx = SDL_GL_CreateContext(g_window);
    if (g_glctx == nullptr) { std::cerr << SDL_GetError() << "\n"; return 1; }
    // The GE runs inline on the main thread by default: a threaded GE intermittently executes garbage lists (see EXP-M13-01).
    // PSPWEB_GE_THREAD=1 restores the GE thread.
    const bool ge_inline = std::getenv("PSPWEB_GE_THREAD") == nullptr;
    if (!ge_inline) SDL_GL_MakeCurrent(g_window, nullptr); // the GE thread takes the context
    SDL_AudioSpec want{}, have{};
    want.freq = 44100; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024;
    g_audio = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (g_audio != 0) SDL_PauseAudioDevice(g_audio, 0);
    const bool audio_diag = std::getenv("PSPWEB_AUDIO_DIAG") != nullptr;
    const bool perf_diag = std::getenv("PSPWEB_PERF_DIAG") != nullptr;
    if (audio_diag) std::cerr << "[audio] SDL device: " << have.freq << " Hz, fmt 0x" << std::hex << have.format << std::dec << ", "
                              << int(have.channels) << " ch, buffer " << have.samples << " frames, driver " << SDL_GetCurrentAudioDriver() << "\n";

    if (!start_session(module, disc, ms, PSPWEB_GUEST_PATH, "", disc)) return 1;
    g_session.use_gl = true;
    g_session.scale.store(scale);
    g_session.kernel->set_audio_sink(&sdl_audio_sink);
    if (ge_inline) init_sdl_gl(); else g_session.kernel->ge_worker().start(&init_sdl_gl);
    SDL_GameController *pad = nullptr;
    for (int i = 0; i < SDL_NumJoysticks() && pad == nullptr; ++i)
        if (SDL_IsGameController(i)) pad = SDL_GameControllerOpen(i);
    // PSPWEB_TWINSTICK=face (default) | dpad | off
    int twin_mode = g_native_settings.twin_mode;
    g_show_overlay = g_native_settings.performance_overlay;
    float acc_x = 0.0f, acc_y = 0.0f;
    const bool ge_drain = std::getenv("PSPWEB_GE_DRAIN") != nullptr;
    const bool input_diag = std::getenv("PSPWEB_INPUT_DIAG") != nullptr;
    const bool mouse_button_diag = std::getenv("PSPWEB_MOUSE_BUTTON_DIAG") != nullptr;
    const float deadzone = g_native_settings.deadzone / 100.0f;
    std::cout << "[input] controller=" << (pad ? SDL_GameControllerName(pad) : "none")
              << " twin=" << (twin_mode == 0 ? "off" : twin_mode == 1 ? "dpad" : "face")
              << " deadzone=" << deadzone << "\n";
    std::vector<pspweb::ReplayInputFrame> recorded;
    recorded.reserve(30000u);
    const auto disc_id = pspweb::psp_disc_id(disc);
    if (!replay.empty()) std::cout << "[checkpoint] replaying " << replay.size() << " sampled frames from boot for " << disc_id << "\n";
    SDL_GameControllerButtonBind right_x_bind{}, right_y_bind{};
    if (input_diag && pad != nullptr) {
        char *mapping = SDL_GameControllerMapping(pad);
        if (mapping) { std::cerr << "[input] SDL mapping=" << mapping << "\n"; SDL_free(mapping); }
        right_x_bind = SDL_GameControllerGetBindForAxis(pad, SDL_CONTROLLER_AXIS_RIGHTX);
        right_y_bind = SDL_GameControllerGetBindForAxis(pad, SDL_CONTROLLER_AXIS_RIGHTY);
        std::cerr << "[input] right binds=" << int(right_x_bind.bindType) << ":" << right_x_bind.value.axis
                  << "," << int(right_y_bind.bindType) << ":" << right_y_bind.value.axis << "\n";
    }

    std::uint32_t kb = 0; int kx = 0, ky = 0;
    bool settings_open = false, suppress_until_release = false, quit_confirm = false;
    bool focused = true, mouse_capture_enabled = false, keyboard_active = pad == nullptr;
    pspweb::native::MousePulse mouse_pulse;
    pspweb::native::MouseButtons mouse_buttons;
    std::uint32_t wheel_buttons = 0;
    auto using_keyboard = [&] { return pspweb::native::keyboard_selected(g_native_settings.input_mode,keyboard_active); };
    auto update_mouse_capture = [&] {
        const bool capture = pspweb::native::should_capture(focused,settings_open,mouse_capture_enabled,using_keyboard());
        SDL_SetRelativeMouseMode(capture ? SDL_TRUE : SDL_FALSE);
        SDL_ShowCursor(capture ? SDL_DISABLE : SDL_ENABLE);
        int dx=0,dy=0;SDL_GetRelativeMouseState(&dx,&dy);mouse_pulse.clear();mouse_buttons.clear();
    };
    update_mouse_capture();
    auto settings_draft = g_native_settings;
    int settings_row = 0, hovered_settings_row = -1;
    auto set_fullscreen = [&](bool enabled) {
        const bool full = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
        if (full == enabled) return;
        if (enabled) SDL_GetWindowSize(g_window, &g_windowed_width, &g_windowed_height);
        if (SDL_SetWindowFullscreen(g_window, enabled ? static_cast<Uint32>(SDL_WINDOW_FULLSCREEN_DESKTOP) : 0u) != 0) {
            std::cerr << "[settings] fullscreen change failed: " << SDL_GetError() << "\n";
            return;
        }
        if (!enabled) {
            SDL_SetWindowSize(g_window, g_windowed_width, g_windowed_height);
            SDL_SetWindowPosition(g_window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
        }
        int ww = 0, wh = 0; SDL_GetWindowSize(g_window, &ww, &wh);
        std::cerr << "[renderer] borderless_fullscreen=" << (enabled ? "on" : "off") << " window=" << ww << "x" << wh << "\n";
    };
    auto close_settings = [&](bool apply) {
        if (apply) {
            const auto next_settings = settings_draft;
            int actual_scale = next_settings.scale;
            g_session.kernel->ge_worker().call([&] {
                if (auto *gl = g_session.gl.get()) {
                    actual_scale = gl->set_render_scale(next_settings.scale);
                    gl->set_texture_quality(next_settings.enhanced_filter, next_settings.anisotropy);
                    gl->set_postprocess(next_settings.fxaa, next_settings.sharpen);
                }
            });
            g_native_settings = next_settings;
            g_native_settings.scale = actual_scale;
            g_session.scale.store(actual_scale);
            g_post_fxaa = next_settings.fxaa; g_post_sharpen = next_settings.sharpen;
            g_show_overlay = next_settings.performance_overlay;
            twin_mode = next_settings.twin_mode;
            static constexpr int widths[]{480,960,1440,1920}, heights[]{272,544,816,1088};
            g_windowed_width=widths[next_settings.window_size]; g_windowed_height=heights[next_settings.window_size];
            if (next_settings.input_mode == 1) keyboard_active=true;
            if (next_settings.input_mode == 2) keyboard_active=false;
            set_fullscreen(next_settings.fullscreen);
            if (!next_settings.fullscreen) SDL_SetWindowSize(g_window,g_windowed_width,g_windowed_height);
            SDL_GL_SetSwapInterval(next_settings.vsync ? 1 : 0);
            std::string error;
            if (!pspweb::native::write(g_native_settings_file, g_native_settings, error))
                std::cerr << "[settings] apply succeeded but save failed: " << error << "\n";
            else std::cerr << "[settings] applied scale=" << actual_scale << " filter=" << (next_settings.enhanced_filter ? "enhanced" : "original")
                           << " anisotropy=" << next_settings.anisotropy << " twin=" << (twin_mode == 2 ? "face" : twin_mode == 1 ? "dpad" : "off") << "\n";
        } else settings_draft = g_native_settings;
        settings_open = false;
        suppress_until_release = true;
        update_mouse_capture();
        kb = 0; kx = ky = 0;
        g_session.kernel->set_pad(0u, 128u, 128u);
        if (g_audio != 0) { SDL_ClearQueuedAudio(g_audio); SDL_PauseAudioDevice(g_audio, 0); }
        std::cerr << "[settings] closed mode=" << (apply ? "apply" : "cancel") << " vcount=" << g_session.kernel->display().vcount << "\n";
    };
    auto open_settings = [&] {
        settings_open = true; update_mouse_capture(); settings_draft = g_native_settings; settings_row = 0; hovered_settings_row = -1;
        kb = 0; kx = ky = 0; g_session.kernel->set_pad(0u, 128u, 128u);
        if (g_audio != 0) { SDL_ClearQueuedAudio(g_audio); SDL_PauseAudioDevice(g_audio, 1); }
        std::cerr << "[settings] opened vcount=" << g_session.kernel->display().vcount << " guest and audio paused\n";
    };
    bool quit = false;
    auto menu_action = [&](pspweb::native::Action action) {
        if (quit_confirm) {
            if (action == pspweb::native::Action::Accept) { quit = true; settings_open = false; }
            else if (action == pspweb::native::Action::Cancel) quit_confirm = false;
            return;
        }
        if (settings_row == 25 && action == pspweb::native::Action::Accept) { quit_confirm = true; return; }
        bool apply = false, cancel = false;
        pspweb::native::navigate(settings_draft, settings_row, action, apply, cancel);
        if (apply) close_settings(true);
        else if (cancel) close_settings(false);
    };
    std::uint64_t last_vcount = 0, last_guest_unique = 0;
    double mean_frame_ms = 0.0, frame_ms_sum = 0.0; std::uint64_t frame_ms_count = 0;
    auto perf_start = std::chrono::steady_clock::now();
    std::uint64_t last_presented = 0, last_unique = 0;
    std::uint64_t perf_frames = 0, perf_guest = 0, perf_unique = 0, perf_audio_under = 0, last_audio_empty = 0;
    double last_ge_busy_ms = g_session.kernel->ge_worker().busy_ms();
    int pacing_steps = 0;
    using clock = std::chrono::steady_clock;
    auto next = clock::now();
    auto stat_start = next;
    int nsteps = 0; double step_ms = 0, max_ms = 0;
    const auto period = std::chrono::duration_cast<clock::duration>(std::chrono::duration<double, std::milli>(16.683));
    while (!quit && g_session.running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) quit = true;
            else if (settings_open && (e.type==SDL_MOUSEMOTION || e.type==SDL_MOUSEBUTTONDOWN || e.type==SDL_MOUSEBUTTONUP || e.type==SDL_MOUSEWHEEL)) {
                if(e.type==SDL_MOUSEWHEEL && !quit_confirm) {
                    menu_action(e.wheel.y>0?pspweb::native::Action::Up:pspweb::native::Action::Down);
                } else if(e.type==SDL_MOUSEMOTION && !quit_confirm) {
                    int w=0,h=0;SDL_GetWindowSize(g_window,&w,&h);
                    if(w>0&&h>0){auto hit=settings_hit(static_cast<float>(e.motion.x)/w,static_cast<float>(e.motion.y)/h,settings_row);
                        hovered_settings_row=hit.row;}
                } else if(e.type==SDL_MOUSEBUTTONDOWN && e.button.button==SDL_BUTTON_LEFT) {
                    int w=0,h=0;SDL_GetWindowSize(g_window,&w,&h);
                    if(w>0&&h>0){const float x=static_cast<float>(e.button.x)/w,y=static_cast<float>(e.button.y)/h;
                        if(quit_confirm){if(y>=.47f&&y<.55f&&x>=.29f&&x<.49f)quit_confirm=false;
                            else if(y>=.47f&&y<.55f&&x>=.51f&&x<.71f){quit=true;settings_open=false;}}
                        else {auto hit=settings_hit(x,y,settings_row);
                            if(hit.tab>=0){settings_row=kSettingsPageStarts[hit.tab];hovered_settings_row=-1;}
                            else if(hit.row>=0){settings_row=hit.row;hovered_settings_row=-1;menu_action(hit.direction<0?pspweb::native::Action::Left:hit.direction>0?pspweb::native::Action::Right:pspweb::native::Action::Accept);}}
                    }
                }
            }
            else if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                focused=false; mouse_capture_enabled=false; mouse_buttons.clear(); kb=0; kx=ky=0; acc_x=acc_y=0; wheel_buttons=0; mouse_pulse.clear();
                g_session.kernel->set_pad(0u,128u,128u);update_mouse_capture();
            } else if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                focused=true; suppress_until_release=true;update_mouse_capture();
            } else if (e.type == SDL_MOUSEMOTION && focused && !settings_open && g_native_settings.input_mode == 0 && !keyboard_active && (e.motion.xrel || e.motion.yrel)) {
                keyboard_active=true;kb=0;acc_x=acc_y=0;
            } else if (e.type == SDL_MOUSEMOTION && focused && !settings_open && using_keyboard() && SDL_GetRelativeMouseMode()) {
                mouse_pulse.add(e.motion.xrel,e.motion.yrel,g_native_settings.mouse_sensitivity,g_native_settings.mouse_invert_x,g_native_settings.mouse_invert_y,g_native_settings.mouse_vertical_sensitivity);
            } else if (e.type == SDL_MOUSEBUTTONDOWN && focused && !settings_open && g_native_settings.input_mode != 2) {
                if(!mouse_capture_enabled){keyboard_active=true;mouse_capture_enabled=true;kb=0;acc_x=acc_y=0;update_mouse_capture();mouse_buttons.press(e.button.button,true);}
                else {keyboard_active=true;mouse_buttons.press(e.button.button);}
            } else if (e.type == SDL_MOUSEBUTTONUP) { mouse_buttons.release(e.button.button);
            } else if (e.type == SDL_CONTROLLERAXISMOTION && !settings_open && g_native_settings.input_mode == 0 && std::abs(e.caxis.value)>8000) {
                keyboard_active=false;kb=0;mouse_pulse.clear();update_mouse_capture();
            }
            else if (e.type == SDL_CONTROLLERBUTTONDOWN && settings_open) {
                pspweb::native::Action action{};
                if (e.cbutton.button == SDL_CONTROLLER_BUTTON_LEFTSHOULDER || e.cbutton.button == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {
                    constexpr int pages[]{0,3,9,20,21,22};int page=0;while(page<5&&settings_row>=pages[page+1])++page;
                    settings_row=pages[(page+(e.cbutton.button==SDL_CONTROLLER_BUTTON_RIGHTSHOULDER?1:5))%6];
                } else if (settings_controller_action(e.cbutton.button, action)) menu_action(action);
            } else if (e.type == SDL_CONTROLLERBUTTONDOWN && !settings_open &&
                     (e.cbutton.button == SDL_CONTROLLER_BUTTON_GUIDE ||
                      (pad != nullptr && ((e.cbutton.button == SDL_CONTROLLER_BUTTON_BACK && SDL_GameControllerGetButton(pad,SDL_CONTROLLER_BUTTON_START)) ||
                                          (e.cbutton.button == SDL_CONTROLLER_BUTTON_START && SDL_GameControllerGetButton(pad,SDL_CONTROLLER_BUTTON_BACK)))))) open_settings();
            else if (e.type == SDL_CONTROLLERBUTTONDOWN && g_native_settings.input_mode == 0) {
                keyboard_active=false;kb=0;mouse_pulse.clear();update_mouse_capture();
            } else if (e.type == SDL_CONTROLLERDEVICEADDED && pad == nullptr) pad = SDL_GameControllerOpen(e.cdevice.which);
            else if (e.type == SDL_CONTROLLERDEVICEREMOVED && pad != nullptr &&
                     e.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad))) { SDL_GameControllerClose(pad); pad = nullptr; keyboard_active=true;update_mouse_capture(); }
            else if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) {
                const bool down = e.type == SDL_KEYDOWN;
                if (settings_open && e.key.keysym.scancode == SDL_SCANCODE_F8 && down && !e.key.repeat) { mouse_capture_enabled=!mouse_capture_enabled; update_mouse_capture(); continue; }
                if (settings_open) {
                    if (down) switch (e.key.keysym.scancode) {
                        case SDL_SCANCODE_PAGEUP: {constexpr int pages[]{0,3,9,20,21,22};int page=0;while(page<5&&settings_row>=pages[page+1])++page;settings_row=pages[(page+5)%6];break;}
                        case SDL_SCANCODE_PAGEDOWN: {constexpr int pages[]{0,3,9,20,21,22};int page=0;while(page<5&&settings_row>=pages[page+1])++page;settings_row=pages[(page+1)%6];break;}
                        case SDL_SCANCODE_UP: menu_action(pspweb::native::Action::Up); break;
                        case SDL_SCANCODE_DOWN: menu_action(pspweb::native::Action::Down); break;
                        case SDL_SCANCODE_LEFT: menu_action(pspweb::native::Action::Left); break;
                        case SDL_SCANCODE_RIGHT: menu_action(pspweb::native::Action::Right); break;
                        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: menu_action(pspweb::native::Action::Accept); break;
                        case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_F10: menu_action(pspweb::native::Action::Cancel); break;
                        default: break;
                    }
                    continue;
                }
                if (down && !e.key.repeat && e.key.keysym.scancode == SDL_SCANCODE_F10) { open_settings(); continue; }
                if (down && !e.key.repeat && e.key.keysym.scancode == SDL_SCANCODE_F8) { mouse_capture_enabled=!mouse_capture_enabled;update_mouse_capture();continue; }
                if (down && g_native_settings.input_mode == 0 && !keyboard_active && e.key.keysym.scancode != SDL_SCANCODE_F8) {
                    keyboard_active=true;acc_x=acc_y=0;
                }
                std::uint32_t bit = keyboard_psp_bit(e.key.keysym.scancode);
                switch (e.key.keysym.scancode) {
                    case SDL_SCANCODE_UP: bit = 0x10; break; case SDL_SCANCODE_RIGHT: bit = 0x20; break;
                    case SDL_SCANCODE_DOWN: bit = 0x40; break; case SDL_SCANCODE_LEFT: bit = 0x80; break;
                    case SDL_SCANCODE_E: bit = 0x4000; break;
                    case SDL_SCANCODE_C: bit = 0x2000; break;
                    case SDL_SCANCODE_R: bit = 0x80; break;
                    case SDL_SCANCODE_Q: bit = 0x1000; break;
                    case SDL_SCANCODE_LSHIFT: bit = 0x10; break;
                    case SDL_SCANCODE_RETURN: bit = 0x8; break;
                    case SDL_SCANCODE_SPACE: bit = 0x4000; break;
case SDL_SCANCODE_ESCAPE: bit = 0x2000; break;
                    case SDL_SCANCODE_F5: if (down && !e.key.repeat) g_show_overlay = !g_show_overlay; break;
                    case SDL_SCANCODE_F11:
                        if (down && !e.key.repeat) {
                            const bool full = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
                            if (!full) SDL_GetWindowSize(g_window, &g_windowed_width, &g_windowed_height);
                            if (SDL_SetWindowFullscreen(g_window, full ? 0u : static_cast<Uint32>(SDL_WINDOW_FULLSCREEN_DESKTOP)) != 0)
                                std::cerr << "[renderer] fullscreen toggle failed: " << SDL_GetError() << "\n";
                            else {
                                if (full) {
                                    SDL_SetWindowSize(g_window, g_windowed_width, g_windowed_height);
                                    SDL_SetWindowPosition(g_window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
                                }
                                int ww = 0, wh = 0;
                                SDL_GetWindowSize(g_window, &ww, &wh);
                                std::cerr << "[renderer] fullscreen=" << (full ? "off" : "on") << " window=" << ww << "x" << wh << "\n";
                            }
                        }
                        break;
                    case SDL_SCANCODE_F6:
                        if (down && !e.key.repeat) {
                            std::string error;
                            const auto target = checkpoint_path.empty() ? std::filesystem::path("developer-replay.pspr") : checkpoint_path;
                            if (pspweb::write_replay_checkpoint(target, disc_id, recorded, error))
                                std::cout << "[checkpoint] saved replay of " << recorded.size() << " sampled frames to " << target << " (replay from boot; not a runtime state)\n";
                            else std::cerr << "[checkpoint] save failed: " << error << "\n";
                        }
                        break;
                    case SDL_SCANCODE_F9:
                        if (down && !e.key.repeat) {
                            const auto target = checkpoint_path.empty() ? std::filesystem::path("developer-replay.pspr") : checkpoint_path;
                            std::vector<std::string> args = restart_args;
                            args.push_back("--checkpoint"); args.push_back(target.string()); args.push_back("--window");
                            std::vector<char *> raw; raw.reserve(args.size() + 1u);
                            for (auto &arg : args) raw.push_back(arg.data());
                            raw.push_back(nullptr);
                            std::cerr << "[checkpoint] restarting process and replaying " << target << " from boot\n";
                            execv(raw[0], raw.data());
                            std::cerr << "[checkpoint] restart failed: " << std::strerror(errno) << "\n";
                        }
                        break;
                    case SDL_SCANCODE_F1: case SDL_SCANCODE_F2: case SDL_SCANCODE_F3: case SDL_SCANCODE_F4:
                        if (down) {
                            const int want_scale = static_cast<int>(e.key.keysym.scancode - SDL_SCANCODE_F1) + 1;
                            g_session.kernel->ge_worker().post([want_scale] {
                                auto *gl = g_session.gl.get();
                                if (gl != nullptr) { const int used = gl->set_render_scale(want_scale); g_session.scale.store(used); std::cerr << "[renderer] scale " << used << " internal=" << 480 * used << "x" << 272 * used << "\n"; }
                            });
                        }
                        break;
                    case SDL_SCANCODE_J: kx = down ? -1 : (kx < 0 ? 0 : kx); break;
                    case SDL_SCANCODE_L: kx = down ? 1 : (kx > 0 ? 0 : kx); break;
                    case SDL_SCANCODE_I: ky = down ? -1 : (ky < 0 ? 0 : ky); break;
                    case SDL_SCANCODE_K: ky = down ? 1 : (ky > 0 ? 0 : ky); break;
                    default: break;
                }
                if (down) kb |= bit; else kb &= ~bit;
            }
        }
        if (suppress_until_release) {
            const Uint8 *keys = SDL_GetKeyboardState(nullptr);
            bool held = keys[SDL_SCANCODE_UP] || keys[SDL_SCANCODE_DOWN] || keys[SDL_SCANCODE_LEFT] || keys[SDL_SCANCODE_RIGHT] ||
                        keys[SDL_SCANCODE_RETURN] || keys[SDL_SCANCODE_KP_ENTER] || keys[SDL_SCANCODE_ESCAPE] || keys[SDL_SCANCODE_SPACE] || keys[SDL_SCANCODE_F10] ||
                        keys[SDL_SCANCODE_W] || keys[SDL_SCANCODE_A] || keys[SDL_SCANCODE_S] || keys[SDL_SCANCODE_D] ||
                        keys[SDL_SCANCODE_E] || keys[SDL_SCANCODE_R] || keys[SDL_SCANCODE_Q] || keys[SDL_SCANCODE_LSHIFT] ||
                        (SDL_GetMouseState(nullptr,nullptr) & (SDL_BUTTON_LMASK | SDL_BUTTON_RMASK | SDL_BUTTON_MMASK));
            if (pad != nullptr)
                held = held || SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_UP) ||
                       SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_DOWN) ||
                       SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_LEFT) ||
                       SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT) ||
                       SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_A) ||
                       SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_B) ||
                       SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_GUIDE) ||
                       SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_BACK) ||
                       SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START);
            if (!held) { suppress_until_release = false; kb = 0; kx = ky = 0; acc_x = acc_y = 0.0f; }
        }
        if (settings_open || suppress_until_release || !focused) {
            g_session.kernel->set_pad(0u, 128u, 128u);
        } else {
        std::uint32_t buttons = using_keyboard() ? kb : 0u;
        int lx = 128 + kx * 127, ly = 128 + ky * 127;
        if (using_keyboard()) {
            const Uint8* keys=SDL_GetKeyboardState(nullptr);
            const auto movement=pspweb::native::keyboard_movement(keys[SDL_SCANCODE_A],keys[SDL_SCANCODE_D],keys[SDL_SCANCODE_W],keys[SDL_SCANCODE_S]);
            lx=movement.x;ly=movement.y;
            if(SDL_GetRelativeMouseMode()) {
                buttons|=mouse_buttons.bits();
                buttons|=mouse_pulse.sample();
            }
            buttons|=wheel_buttons;wheel_buttons=0;
        }
        if (pad != nullptr && (g_native_settings.input_mode == 2 || (g_native_settings.input_mode == 0 && !keyboard_active))) {
            auto b = [&](SDL_GameControllerButton x) { return SDL_GameControllerGetButton(pad, x) != 0; };
            auto raw_axis = [&](SDL_GameControllerAxis a) { const int v = SDL_GameControllerGetAxis(pad, a); return v < 0 ? v / 32768.0f : v / 32767.0f; };
            auto axis = [&](SDL_GameControllerAxis a) { const float n = raw_axis(a); return std::abs(n) < 0.15f ? 0.0f : n; };
            if (b(SDL_CONTROLLER_BUTTON_A)) buttons |= 0x4000;
            if (b(SDL_CONTROLLER_BUTTON_B)) buttons |= 0x2000;
            if (b(SDL_CONTROLLER_BUTTON_X)) buttons |= 0x8000;
            if (b(SDL_CONTROLLER_BUTTON_Y)) buttons |= 0x1000;
            if (b(SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) buttons |= 0x100;
            if (b(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) buttons |= 0x200;
            if (b(SDL_CONTROLLER_BUTTON_BACK)) buttons |= 0x1;
            if (b(SDL_CONTROLLER_BUTTON_START)) buttons |= 0x8;
            if (b(SDL_CONTROLLER_BUTTON_DPAD_UP)) buttons |= 0x10;
            if (b(SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) buttons |= 0x20;
            if (b(SDL_CONTROLLER_BUTTON_DPAD_DOWN)) buttons |= 0x40;
            if (b(SDL_CONTROLLER_BUTTON_DPAD_LEFT)) buttons |= 0x80;
            const float x = axis(SDL_CONTROLLER_AXIS_LEFTX), y = axis(SDL_CONTROLLER_AXIS_LEFTY);
            if (x != 0.0f || y != 0.0f) { lx = 128 + static_cast<int>(x * 127); ly = 128 + static_cast<int>(y * 127); }
            // Twin-stick (same duty-cycle semantics as the web shell, EXP-M10-01): the right stick pulses the
            // D-pad or face buttons (default), with pulse density proportional to deflection past the 0.2 deadzone.
            auto *joy = SDL_GameControllerGetJoystick(pad);
            const int raw_axes = SDL_JoystickNumAxes(joy);
            const int mapped_rx = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTX);
            const int mapped_ry = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTY);
            const int raw_rx = right_x_bind.bindType == SDL_CONTROLLER_BINDTYPE_AXIS && right_x_bind.value.axis < raw_axes
                                   ? SDL_JoystickGetAxis(joy, right_x_bind.value.axis) : mapped_rx;
            const int raw_ry = right_y_bind.bindType == SDL_CONTROLLER_BINDTYPE_AXIS && right_y_bind.value.axis < raw_axes
                                   ? SDL_JoystickGetAxis(joy, right_y_bind.value.axis) : mapped_ry;
            // SDL_GameController applies the active SDL mapping; raw axes are diagnostic only.
            const float rx = mapped_rx < 0 ? mapped_rx / 32768.0f : mapped_rx / 32767.0f;
            const float ry = mapped_ry < 0 ? mapped_ry / 32768.0f : mapped_ry / 32767.0f;
            const float mag = std::hypot(rx, ry);
            const float active_deadzone = g_native_settings.deadzone / 100.0f;
            const float norm = mag > active_deadzone ? std::min(1.0f, (mag - active_deadzone) / (1.0f - active_deadzone)) : 0.0f;
            if (twin_mode != 0 && norm > 0.0f) {
                const float dx = (g_native_settings.invert_x ? -1.0f : 1.0f) * rx / mag * norm * g_native_settings.sensitivity / 100.0f;
                const float dy = (g_native_settings.invert_y ? -1.0f : 1.0f) * ry / mag * norm * g_native_settings.sensitivity / 100.0f;
                if (acc_x * dx < 0.0f) acc_x = 0.0f;
                if (acc_y * dy < 0.0f) acc_y = 0.0f;
                acc_x += dx; acc_y += dy;
                if (std::abs(acc_x) >= 0.5f) { const bool r = acc_x > 0; acc_x -= r ? 0.5f : -0.5f; buttons |= twin_mode == 1 ? (r ? 0x20 : 0x80) : (r ? 0x2000 : 0x8000); }
                if (std::abs(acc_y) >= 0.5f) { const bool d = acc_y > 0; acc_y -= d ? 0.5f : -0.5f; buttons |= twin_mode == 1 ? (d ? 0x40 : 0x10) : (d ? 0x4000 : 0x1000); }
            } else { acc_x = acc_y = 0.0f; }
            if (input_diag && nsteps % 30 == 0)
                std::cerr << "[input] mapped=" << mapped_rx << "," << mapped_ry << " raw=" << raw_rx << "," << raw_ry
                          << " norm=" << rx << "," << ry << " generated=0x" << std::hex
                          << (buttons & (twin_mode == 1 ? 0xF0u : 0xF000u)) << " final=0x" << buttons << std::dec << "\n";
        }
        if (!replay.empty()) {
            if (recorded.size() < replay.size()) {
                const auto &f = replay[recorded.size()]; buttons = f.buttons; lx = f.lx; ly = f.ly;
            } else replay.clear();
        }
        if (recorded.size() < 10'000'000u) recorded.push_back({buttons, static_cast<std::uint8_t>(std::clamp(lx, 0, 255)), static_cast<std::uint8_t>(std::clamp(ly, 0, 255))});
        g_session.kernel->set_pad(buttons, static_cast<std::uint8_t>(std::clamp(lx, 0, 255)), static_cast<std::uint8_t>(std::clamp(ly, 0, 255)));
        if (ge_drain) g_session.kernel->ge_worker().call([] {}); // experiment: GE may not lag behind the guest by more than a step
        if(mouse_button_diag && (buttons & 0x300u) && nsteps % 60 == 0)
            std::cerr << "[mouse-button] before-step buttons=0x" << std::hex << buttons << std::dec
                      << " vcount=" << g_session.kernel->display().vcount << " frame=" << nsteps << "\n";
        const auto t0 = clock::now();
        step(budget);
        if(mouse_button_diag && (buttons & 0x300u) && nsteps % 60 == 0)
            std::cerr << "[mouse-button] after-step vcount=" << g_session.kernel->display().vcount << "\n";
        const auto vc = g_session.kernel->display().vcount; if (vc != last_vcount) { ++last_guest_unique; last_vcount = vc; }
        const double this_ms = std::chrono::duration<double, std::milli>(clock::now() - t0).count();
        step_ms += this_ms; max_ms = std::max(max_ms, this_ms);
        frame_ms_sum += this_ms; ++frame_ms_count;
        ++nsteps;
        const auto elapsed_perf = std::chrono::duration<double>(clock::now() - perf_start).count();
        if (elapsed_perf >= 1.0) {
            const auto total_presented = g_presented_total.load(std::memory_order_relaxed);
            perf_frames = static_cast<std::uint64_t>((total_presented - last_presented) / elapsed_perf + 0.5);
            perf_guest = static_cast<std::uint64_t>(nsteps / elapsed_perf + 0.5);
            perf_unique = static_cast<std::uint64_t>((last_guest_unique - last_unique) / elapsed_perf + 0.5);
            last_presented = total_presented; last_unique = last_guest_unique; nsteps = 0;
            const auto audio_empty_total = g_audio_underrun_total.load(std::memory_order_relaxed);
            perf_audio_under = audio_empty_total - last_audio_empty; last_audio_empty = audio_empty_total;
            mean_frame_ms = frame_ms_count ? frame_ms_sum / frame_ms_count : 0.0; frame_ms_sum = 0.0; frame_ms_count = 0;
            perf_start = clock::now();
            if (perf_diag) {
                const double queue_ms = g_audio != 0 ? SDL_GetQueuedAudioSize(g_audio) / 176.4 : 0.0;
                const double ge_busy_ms = g_session.kernel->ge_worker().busy_ms();
                std::cerr << "[perf] presented_fps=" << perf_frames << " guest_steps_s=" << perf_guest
                          << " unique_guest_fps=" << perf_unique << " mean_step_ms=" << mean_frame_ms
                          << " audio_queue_ms=" << queue_ms << " audio_empty_events_s=" << perf_audio_under
                          << " ge_busy_ms_s=" << (ge_busy_ms - last_ge_busy_ms) << " scale=" << g_session.scale.load() << "\n";
                last_ge_busy_ms = ge_busy_ms;
            }
        }
        if (audio_diag && nsteps % 60 == 59) {
            const double ms = 1000.0 / (44100.0 * 4.0);
            const std::uint64_t queue_end = g_audio != 0 ? SDL_GetQueuedAudioSize(g_audio) : 0u;
            const std::uint64_t submitted = g_astats.queued_guest + g_astats.queued_silence;
            const std::uint64_t consumed = g_astats.queue_start + submitted > queue_end
                                               ? g_astats.queue_start + submitted - queue_end : 0u;
            std::cerr << "[audio-host] 1s: " << g_astats.chunks << " chunks, guest_queued_frames " << g_astats.queued_guest / 4u
                      << ", consumed_frames " << consumed / 4u << ", silence_queued_ms " << g_astats.queued_silence * ms
                      << ", queue_end_ms " << queue_end * ms << ", queue_before_min_ms " << g_astats.min_q * ms
                      << " max_ms " << g_astats.max_q * ms << ", EMPTY " << g_astats.empty << ", dropped " << g_astats.drops
                      << ", queue_errors " << g_astats.queue_errors << ", margin_refills " << g_astats.refills << "\n";
            if (g_astats.empty > 5) { std::cerr << "[audio-host]   queue ms per chunk:"; for (unsigned i = 1; i <= 60; ++i) std::cerr << " " << g_astats.ring[(g_astats.chunks + i) % 64u]; std::cerr << "\n"; }
            g_astats = SdlAudioStats{};
        }
        if (++pacing_steps == 300) {
            const double wall = std::chrono::duration<double>(clock::now() - stat_start).count();
            std::cerr << "[pacing] " << pacing_steps / wall << " steps/s (target 59.94), mean step " << step_ms / pacing_steps
                      << " ms (max " << max_ms << "), scale " << g_session.scale.load() << ", pad " << (pad != nullptr ? "yes" : "no")
                      << ", buttons 0x" << std::hex << buttons << std::dec << "\n";
            pacing_steps = 0; step_ms = 0; max_ms = 0; stat_start = clock::now();
        }
        }
        if (g_session.gl_ready.load()) {
            const auto &d = g_session.kernel->display();
            auto &worker = g_session.kernel->ge_worker();
            int drawable_w = 0, drawable_h = 0; SDL_GL_GetDrawableSize(g_window, &drawable_w, &drawable_h);
            const auto perf_fps_snapshot = perf_frames, perf_guest_snapshot = perf_guest, perf_unique_snapshot = perf_unique, perf_under_snapshot = perf_audio_under;
            const auto perf_ms_snapshot = mean_frame_ms;
            const bool settings_open_snapshot = settings_open, performance_overlay_snapshot = g_show_overlay;
            const auto settings_snapshot = settings_draft;
            const int settings_row_snapshot = settings_row;
            worker.post([&worker, fb = d.framebuffer, stride = d.stride, format = d.format, drawable_w, drawable_h,
                         perf_fps_snapshot, perf_guest_snapshot, perf_unique_snapshot, perf_under_snapshot, perf_ms_snapshot, twin_mode, ge_inline,
                         settings_open_snapshot, performance_overlay_snapshot, settings_snapshot, settings_row_snapshot, hovered_snapshot = hovered_settings_row, controller_connected_snapshot = (pad != nullptr), quit_confirm_snapshot = quit_confirm] {
                auto *gl = g_session.gl.get();
                if (gl == nullptr) return;
                const int w = drawable_w, h = drawable_h;
                const float aspect = 480.0f / 272.0f;
                int pw = w, ph = static_cast<int>(w / aspect);
                if (ph > h) { ph = h; pw = static_cast<int>(h * aspect); }
                gl->present(fb, stride, format, 0, pw, ph, (w - pw) / 2, (h - ph) / 2);
                if (settings_open_snapshot) { draw_settings_overlay(settings_snapshot, settings_row_snapshot, controller_connected_snapshot, hovered_snapshot); if (quit_confirm_snapshot) {
                        std::vector<OverlayVertex> q;overlay_rect(q,.25f,.38f,.50f,.22f,0x14191FF4u);
                        overlay_text(q,.30f,.405f,"Quit game?",30,true,0xF0E9DBFFu);
                        overlay_rect(q,.29f,.47f,.20f,.08f,0x3A4448FFu);
                        overlay_rect(q,.51f,.47f,.20f,.08f,0x80633AFFu);
                        overlay_text(q,.35f,.49f,"Cancel",22,true);
                        overlay_text(q,.58f,.49f,"Quit",22,true);
                        glUseProgram(g_overlay_program);glBindVertexArray(g_overlay_vao);glBindBuffer(GL_ARRAY_BUFFER,g_overlay_vbo);
                        glBufferData(GL_ARRAY_BUFFER,q.size()*sizeof(OverlayVertex),q.data(),GL_STREAM_DRAW);
                        glDisable(GL_DEPTH_TEST);glDisable(GL_SCISSOR_TEST);glEnable(GL_BLEND);glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
                        glDrawArrays(GL_TRIANGLES,0,static_cast<GLsizei>(q.size()));glDisable(GL_BLEND);glBindVertexArray(0);
                    } }
                else if (performance_overlay_snapshot) {
                    std::ostringstream o;
                    o << "FPS " << perf_fps_snapshot << " UNIQUE " << perf_unique_snapshot << " STEPS " << perf_guest_snapshot
                      << "\nFRAME " << std::fixed << std::setprecision(1) << (perf_fps_snapshot ? 1000.0 / perf_fps_snapshot : 0.0) << "ms STEP " << perf_ms_snapshot << "ms"
                      << "\nINTERNAL " << 480 * gl->render_scale() << "x" << 272 * gl->render_scale()
                      << "\nDRAWABLE " << w << "x" << h
                      << "\nAUDIO Q" << (SDL_GetQueuedAudioSize(g_audio) / 176u) << "ms UNDER " << perf_under_snapshot
                      << "\nGE " << (ge_inline ? "INLINE" : "THREAD") << " TWIN " << (twin_mode == 0 ? "OFF" : twin_mode == 1 ? "DPAD" : "FACE");
                    draw_overlay(o.str());
                }
                SDL_GL_SwapWindow(g_window);
                g_presented_total.fetch_add(1, std::memory_order_relaxed);
                worker.mark_presented();
            });
        }
        next += period;
        const auto now = clock::now();
        if (next > now) std::this_thread::sleep_until(next); else if (now - next > period * 4) next = now;
    }
    // Tear down on the GE thread first (it owns the GL context), then join it, then close SDL.
    const std::string reason = g_session.kernel->halt_reason();
    g_session.kernel->ge_worker().call([] { g_session.gl.reset(); if(g_overlay_vbo)glDeleteBuffers(1,&g_overlay_vbo); if(g_overlay_vao)glDeleteVertexArrays(1,&g_overlay_vao); if(g_overlay_program)glDeleteProgram(g_overlay_program); SDL_GL_MakeCurrent(g_window, nullptr); }); // inline: runs here
    g_session.kernel.reset();
    if (g_audio != 0) SDL_CloseAudioDevice(g_audio);
    SDL_GL_DeleteContext(g_glctx);
    SDL_DestroyWindow(g_window);
    SDL_Quit();
    std::cout << "[pspweb] interactive session ended: " << reason << "\n";
    return guest_exit_code(reason);
}
} // namespace
#endif

int main(int argc, char **argv) {
#ifdef PSPWEB_OPENSSL_AES
    if (argc == 2 && std::string(argv[1]) == "--savedata-crypto-selftest") {
        const bool ok = pspweb::crypto::savedata::selftest();
        std::cout << "[savedata-crypto-selftest] " << (ok ? "PASS" : "FAIL")
                  << " PSP mode-3 fixed reference cipher/MAC and tamper rejection\n";
        return ok ? 0 : 1;
    }
    if (argc == 2 && std::string(argv[1]) == "--kirk-selftest") {
        const bool ok = pspweb::crypto::kirk::selftest();
        std::cout << "[kirk-selftest] " << (ok ? "PASS" : "FAIL")
                  << " command 4/7 AES-CBC zero-IV subset and parameter validation\n";
        return ok ? 0 : 1;
    }
    if (argc == 2 && std::string(argv[1]) == "--aes-cbc-selftest") {
        const bool ok = pspweb::crypto::aes128_cbc_selftest();
        std::cout << "[aes-cbc-selftest] " << (ok ? "PASS" : "FAIL")
                  << " NIST SP 800-38A AES-128-CBC encrypt/decrypt, no padding\n";
        return ok ? 0 : 1;
    }
#endif
    if (argc == 2 && std::string(argv[1]) == "--exit-code-selftest") {
        const bool ok = guest_exit_code("exit") == 0 && guest_exit_code("") == 0 &&
                        guest_exit_code("Guest memory access outside PSP RAM") != 0 && guest_exit_code("no threads left") != 0;
        std::cout << "[exit-code-selftest] " << (ok ? "PASS" : "FAIL") << "\n";
        return ok ? 0 : 1;
    }
    if (argc == 3 && std::string(argv[1]) == "--savedata-selftest") {
        const bool ok = pspweb::savedata_persistence_selftest(argv[2]);
        std::cout << "[savedata-selftest] " << (ok ? "PASS" : "FAIL") << " isolated write/restart/read\n";
        return ok ? 0 : 1;
    }
    if (argc == 3 && std::string(argv[1]) == "--savedata-hle-selftest") {
        const bool ok = pspweb::savedata_secure_read_selftest(argv[2]);
        std::cout << "[savedata-hle-selftest] " << (ok ? "PASS" : "FAIL")
                  << " fixture mode-3 metadata and fail-closed authentication\n";
        return ok ? 0 : 1;
    }
    if (argc == 3 && std::string(argv[1]) == "--savedata-secure-write-selftest") {
        const bool ok = pspweb::savedata_secure_write_selftest(argv[2]);
        std::cout << "[savedata-secure-write-selftest] " << (ok ? "PASS" : "FAIL")
                  << " isolated mode-3 create/update/authentication/recovery\n";
        return ok ? 0 : 1;
    }
    if (argc == 4 && std::string(argv[1]) == "--checkpoint-selftest") {
        std::string error;
        const bool ok = pspweb::checkpoint_roundtrip_selftest(argv[3], std::string(argv[2]) == "write", error);
        std::cout << "[checkpoint-selftest] " << (ok ? "PASS" : "FAIL") << (error.empty() ? "" : ": " + error) << "\n";
        return ok ? 0 : 1;
    }
#ifndef __EMSCRIPTEN__
    if (argc == 2 && std::string(argv[1]) == "--settings-selftest") {
        const bool ok = pspweb::native::selftest() && settings_controller_selftest() && pspweb::native::input_selftest() && keyboard_psp_selftest() && settings_hit_selftest();
        std::cout << "[settings-selftest] " << (ok ? "PASS" : "FAIL") << " validation, persistence, recovery and keyboard/controller navigation\n";
        return ok ? 0 : 1;
    }
#endif
    if (argc < 2) {
        std::cerr << "usage: " << argv[0] << " <module.prx|EBOOT.ELF> [--disc dir] [--ms dir] [--frames n]"
                  << " [--dump out.ppm] [--window --checkpoint replay.pspr]\n";
        return 2;
    }
#ifndef __EMSCRIPTEN__
    apply_native_overrides(argc, argv);
#endif
    std::string disc = ".", memstick = ".", dump = "frame.ppm", wav;
    int frames = 600, dump_every = 0;
    std::string manifest;
    bool use_gl = false, threads = true;
    // Pre-scan because --window is a value-less switch in the legacy parser.
    for (int i = 2; i + 1 < argc; ++i) {
        const std::string flag = argv[i], value = argv[i + 1];
        if (flag == "--fxaa") g_post_fxaa = value == "1" || value == "on";
        else if (flag == "--sharpen") g_post_sharpen = value == "1" || value == "on";
        else if (flag == "--fullscreen") g_start_fullscreen = value == "1" || value == "on";
    }
    struct Press { int frame, length; std::uint32_t buttons; };
    std::vector<Press> presses; // --press frame:buttons_hex:length
    struct Stick { int frame, length, x, y; };
    std::vector<Stick> sticks;  // --stick frame:x,y:length (0..255, 128 = centre)
    for (int i = 2; i + 1 < argc; i += 2) {
        const std::string flag = argv[i];
        if (flag == "--disc") disc = argv[i + 1];
        else if (flag == "--ms") memstick = argv[i + 1];
        else if (flag == "--frames") frames = std::stoi(argv[i + 1]);
        else if (flag == "--dump") dump = argv[i + 1];
        else if (flag == "--dump-every") dump_every = std::stoi(argv[i + 1]);
        else if (flag == "--webfs") manifest = argv[i + 1];
        else if (flag == "--gl") use_gl = std::string(argv[i + 1]) != "0";
        else if (flag == "--scale") g_session.scale.store(std::stoi(argv[i + 1]));
        else if (flag == "--fxaa") g_post_fxaa = std::string(argv[i + 1]) == "1" || std::string(argv[i + 1]) == "on";
        else if (flag == "--sharpen") g_post_sharpen = std::string(argv[i + 1]) == "1" || std::string(argv[i + 1]) == "on";
        else if (flag == "--fullscreen") g_start_fullscreen = std::string(argv[i + 1]) == "1" || std::string(argv[i + 1]) == "on";
        else if (flag == "--threads") threads = std::string(argv[i + 1]) != "0";
        else if (flag == "--wav") wav = argv[i + 1];
        else if (flag == "--press") {
            const std::string spec = argv[i + 1];
            const auto a = spec.find(':'), b = spec.rfind(':');
            presses.push_back({std::stoi(spec.substr(0, a)), std::stoi(spec.substr(b + 1u)),
                               static_cast<std::uint32_t>(std::stoul(spec.substr(a + 1u, b - a - 1u), nullptr, 16))});
        } else if (flag == "--stick") {
            const std::string spec = argv[i + 1];
            const auto a = spec.find(':'), comma = spec.find(','), b = spec.rfind(':');
            sticks.push_back({std::stoi(spec.substr(0, a)), std::stoi(spec.substr(b + 1u)),
                              std::stoi(spec.substr(a + 1u, comma - a - 1u)), std::stoi(spec.substr(comma + 1u, b - comma - 1u))});
        }
    }
#ifdef PSPWEB_SDL
    for (int i = 2; i < argc; ++i)
        if (std::string(argv[i]) == "--window") {
            double budget = 25.0;
            int sc = g_native_settings.scale;
            std::filesystem::path checkpoint_path;
            std::vector<pspweb::ReplayInputFrame> replay;
            std::vector<std::string> restart_args{argv[0], argv[1]};
            for (int j = 2; j < argc; ++j) {
                const std::string arg = argv[j];
                if (arg == "--checkpoint") { if (j + 1 < argc) checkpoint_path = argv[++j]; continue; }
                restart_args.push_back(arg);
                if (arg == "--budget" && j + 1 < argc) budget = std::stod(argv[j + 1]);
                if (arg == "--scale" && j + 1 < argc) sc = std::stoi(argv[j + 1]);
            }
            if (!checkpoint_path.empty()) {
                std::string error;
                const std::string game = pspweb::psp_disc_id(disc);
                if (!pspweb::read_replay_checkpoint(checkpoint_path, game, replay, error)) {
                    std::cerr << "[checkpoint] incompatible or unreadable: " << error << "\n";
                    return 2;
                }
                std::cerr << "[checkpoint] accepted replay format v1, game " << game << ", " << replay.size() << " sampled frames\n";
            }
            return run_interactive(argv[1], disc, memstick, sc, budget, checkpoint_path, std::move(replay), restart_args);
        }
#endif
    try {
        if (!start_session(argv[1], disc, memstick, PSPWEB_GUEST_PATH, manifest, disc)) return 1;
        if (!wav.empty()) g_session.kernel->set_audio_sink(&wav_sink);
        if (use_gl) {
            g_session.use_gl = true;
            // The GE (and its GL context) gets a thread of its own unless --threads 0.
            if (threads) g_session.kernel->ge_worker().start(&init_native_gl);
            else init_native_gl();
            std::cout << "[pspweb] GE " << (g_session.kernel->ge_worker().threaded() ? "on its own thread" : "on the main thread") << "\n";
        }
        // Watchdog: reports where the guest spins when no frame completes for 5 s.
        static std::atomic<int> progress{0};
        std::thread([] {
            int last = -1;
            for (;;) {
                std::this_thread::sleep_for(std::chrono::seconds(5));
                const int now = progress.load();
                if (now == last) {
                    const auto &c = g_session.runtime->cpu();
                    std::cerr << "[watchdog] no frame for 5 s: dispatch=0x" << std::hex << psprecomp::runtime_dispatch_pc()
                              << " thread=" << std::dec << psprecomp::runtime_thread_name() << std::hex
                              << " ra=0x" << c.gpr[31] << " sp=0x" << c.gpr[29] << " v0=0x" << c.gpr[2]
                              << " a0=0x" << c.gpr[4] << " a1=0x" << c.gpr[5] << " s0=0x" << c.gpr[16]
                              << " s1=0x" << c.gpr[17] << std::dec << std::endl;
                }
                last = now;
            }
        }).detach();
        int frame = 0;
        auto window_start = std::chrono::steady_clock::now();
        std::uint64_t last_flips = 0;
        while (frame < frames) {
            std::uint32_t buttons = 0u;
            for (const auto &p : presses)
                if (frame >= p.frame && frame < p.frame + p.length) buttons |= p.buttons;
            int lx = 128, ly = 128;
            for (const auto &s : sticks)
                if (frame >= s.frame && frame < s.frame + s.length) lx = s.x, ly = s.y;
            g_session.kernel->set_pad(buttons, static_cast<std::uint8_t>(lx), static_cast<std::uint8_t>(ly));
            if (!step(50.0)) break;
            ++frame;
            progress.store(frame);
            const auto &ge = g_session.kernel->ge().stats();
            if (frame % 60 == 0) {
                std::cout << "[frame " << frame << "] fb=0x" << std::hex << g_session.kernel->display().framebuffer
                          << std::dec << " ge lists=" << ge.lists << " prims=" << ge.prims << " tris=" << ge.triangles
                          << " culled=" << ge.culled
                          << " sprites=" << ge.sprites << " pixels=" << ge.pixels << " transfers=" << ge.transfers
                          << " flips=" << g_session.kernel->display().flips - last_flips
                          << " ge_ms/frame=" << ge.nanoseconds / 60000000.0
                          << " frame_ms=" << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - window_start).count() / 60.0 << "\n";
                window_start = std::chrono::steady_clock::now();
                last_flips = g_session.kernel->display().flips;
                g_session.kernel->ge().reset_stats();
                if (g_session.gl) {
                    std::cout << "[frame " << frame << "] gl draw calls/frame=" << g_session.gl->draw_calls() / 60.0
                              << " downloads/frame=" << g_session.gl->downloads() / 60.0
                              << " uploads/frame=" << g_session.gl->uploads() / 60.0
                              << " upload_kpx/frame=" << g_session.gl->upload_pixels() / 60.0 / 1000.0 << "\n";
                    const auto &p = g_session.gl->passes();
                    std::cout << "[frame " << frame << "] gl passes/frame: alpha=" << p.alpha_resolves / 60.0
                              << " stencil=" << p.stencil_resolves / 60.0 << " reinterpret=" << p.reinterprets / 60.0
                              << " feedback=" << p.feedback_copies / 60.0 << " blits=" << p.blits / 60.0
                              << " extra_mpx=" << p.pixels / 60.0 / 1e6 << "\n";
                    if (std::getenv("PSPWEB_TEXTURE_DIAG") != nullptr) {
                        const auto filters = g_session.gl->texture_filter_stats();
                        std::cout << "[texture-filter] eligible_draws/frame=" << filters.eligible_draws / 60.0
                                  << " anisotropic_draws/frame=" << filters.anisotropic_draws / 60.0 << "\n";
                    }
                    g_session.gl->reset_passes();
                    if (frame >= 900 && std::getenv("PSPWEB_GE_PROFILE") != nullptr) g_session.gl->report_targets();
                    g_session.gl->reset_counters();
                }
                if (frame >= 900) pspweb::Ge::report_targets();
            }
            if (dump_every > 0 && frame % dump_every == 0) {
                capture_gl();
                write_ppm(dump + "." + std::to_string(frame) + ".ppm", g_session.rgba, capture_width(), capture_height());
            }
        }
        std::cout << "[pspweb] ran " << frame << " frames, vcount=" << g_session.kernel->display().vcount
                  << ", framebuffer=0x" << std::hex << g_session.kernel->display().framebuffer << std::dec << "\n";
        capture_gl();
        write_ppm(dump, g_session.rgba, capture_width(), capture_height());
        std::cout << "[pspweb] wrote " << dump << "\n";
        if (!wav.empty()) {
            write_wav(wav);
            std::cout << "[pspweb] wrote " << wav << " (" << g_wav.size() / 2u / 44100.0 << " s)\n";
        }
        g_session.kernel->dump_threads();
    } catch (const std::exception &e) {
        std::cerr << "[pspweb] fatal: " << e.what() << "\n";
        return 1;
    }
    const std::string reason = g_session.kernel ? g_session.kernel->halt_reason() : std::string();
    if (guest_exit_code(reason) != 0) {
        std::cerr << "[pspweb] guest terminated with failure: " << reason << "\n";
    }
    return guest_exit_code(reason);
}

#endif
