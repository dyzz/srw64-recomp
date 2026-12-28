#include "../native/presentation/frame_cost.hpp"
#define HLSL_CPU
#include "launcher_env.hpp"
#include "renderer_fallback.hpp"
#include "renderer_mode.hpp"
#ifndef SRW64_GL_ONLY
#include "hle/rt64_application.h"
#endif
#include "graphics.hpp"
#include "mini_stage.hpp"
#include "debug_protocol.hpp"
#include "audio.hpp"
#include "window_test_control.hpp"
#include "input_mode.hpp"
#include "input_bindings.hpp"
#include "steam_deck.hpp"
#include "game_frame.hpp"
#include "frame_rate.hpp"
#include "stall_watchdog.hpp"
#include "big_cores.hpp"
#include "game_pause.hpp"
#include "game_speed.hpp"
#include "wide_map.hpp"
#include "battle_preload.hpp"
#include "native_marker.hpp"
#include "hd_pack.hpp"
#include "hd_replace.hpp"
#include "mod_library.hpp"
#include "native_map.hpp"
#ifndef SRW64_GL_ONLY
#include "native_gpu.hpp"
#endif
#include "native_portrait.hpp"
#include "native_icon.hpp"
#include "unit_icon_facing.hpp"
#include "native_background.hpp"
#include "native_sprite.hpp"
#include "presentation/image_mode.hpp"
#include "console_log.hpp"
#include "gpu_report.hpp"
#include "startup_failure.hpp"
#ifdef SRW64_NATIVE_DIALOGUE
#include "presentation_settings.hpp"
#include "library.hpp"
#include "settings_window.hpp"
#include "mouse.hpp"
#include "debug_server.hpp"
#include "web_link.hpp"
#include "debug_ui.hpp"
#include "ui/frontend.hpp"
#endif
#ifndef SRW64_GL_ONLY
#include "hle/rt64_workload_queue.h"
#include "hle/rt64_present_queue.h"
#include "../include/rt64_extended_gbi.h"
#endif
#ifdef SRW64_NATIVE_DIALOGUE
#include "native_name_entry.hpp"
#include "link_page.hpp"
#include "battle_page.hpp"
#include "intermission_page.hpp"
#include "upgrade_page.hpp"
#include "parts_page.hpp"
#include "ability_page.hpp"
#include "swap_page.hpp"
#include "save_page.hpp"
#include "title_page.hpp"
#include "native_dialogue.hpp"
#include "post_filter.hpp"
#include "notices.hpp"
#include "gbi_stats.hpp"
#include "ultramodern/ultramodern.hpp"
#endif
#include "librecomp/game.hpp"
#ifdef SRW64_GL_RENDERER
#include "../gl/display_list.hpp"
#include "../gl/gl_renderer.hpp"
#include "../gl/program_cache.hpp"
#include "native_gl.hpp"
#endif
#ifndef SRW64_GL_ONLY
#include "rt64_render_hooks.h"
#ifdef __APPLE__
#include "plume_metal.h"
#endif
#endif
#ifdef __ANDROID__
#include <android/native_window.h>
#include <jni.h>
// Plume's Vulkan swap chain asks for the activity's current window (rt64_android_patches.py).
namespace plume { extern ANativeWindow *(*AndroidCurrentWindow)(); }
// Set when RT64's setup stops on an Adreno driver too old to build its shaders.
namespace RT64 { extern bool AndroidGpuDriverTooOld; }
#endif
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb/stb_image_write.h"
#include <SDL.h>
#include "autosave.hpp"
#include <SDL_syswm.h>
#ifdef __APPLE__
#include <SDL_metal.h>
#else
#include <SDL_vulkan.h>
#endif
#include <array>
#include <map>
#include <atomic>
#include <cstring>
#include <ctime>
#include <fstream>
#include <set>
#include <thread>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>

namespace {
// The settings page's "start in full screen" (presentation.json fullscreen_on_launch), read
// before the window is made; off when there is no file or it says nothing. Desktops only (the
// setting is a PC one): a phone, the Switch and the Vita fill their screens anyway.
#ifndef __SWITCH__
bool saved_fullscreen_on_launch() {
#if defined(__ANDROID__) || defined(__vita__)
    return false;
#else
    const char* path = std::getenv("SRW64_PRESENTATION_SETTINGS");
    if (!path) return false;
    std::ifstream file(std::filesystem::path(reinterpret_cast<const char8_t*>(path)));
    const auto saved = nlohmann::json::parse(file, nullptr, false);
    return saved.is_object() && saved.contains("fullscreen_on_launch") && saved["fullscreen_on_launch"].is_boolean() &&
           saved["fullscreen_on_launch"].get<bool>();
#endif
}
#endif
#ifdef __ANDROID__
// The game's SDL window and its current ANativeWindow, for Plume (rt64_android_patches.py).
SDL_Window* android_window = nullptr;
ANativeWindow* android_current_window() {
    SDL_SysWMinfo wm{};
    SDL_VERSION(&wm.version);
    return SDL_GetWindowWMInfo(android_window, &wm) && wm.subsystem == SDL_SYSWM_ANDROID ? wm.info.android.window : nullptr;
}
#endif
SDL_Window* window;
#ifdef __APPLE__
SDL_MetalView view;
// Metal unless SRW64_GRAPHICS_API=vulkan runs RT64 on MoltenVK (a test of the Vulkan path).
bool metal_backend = true;
#endif
// Completion callbacks for the list the draw hook recorded, run by the presented
// hook after RT64 waits for that submission (all backends but Metal). Both run on
// the present thread.
std::vector<std::function<void(bool)>> after_present;
void run_after_present(bool completed) {
    auto callbacks = std::move(after_present);
    after_present.clear();
    for (auto& callback : callbacks) callback(completed);
}
std::array<uint8_t, 0x1000> dmem{}, imem{};
std::array<uint8_t, 0x40> header{};
uint32_t mi_interrupt{}, dpc_start{}, dpc_end{}, dpc_current{}, dpc_status{};
uint32_t dpc_clock{}, dpc_buffer_busy{}, dpc_pipe_busy{}, dpc_tmem{};
#ifndef SRW64_GL_ONLY
plume::RenderDevice* capture_device;
#endif
struct { std::atomic<uint64_t> used{}, cached{}, limit{}; } replacement_pool;   // RT64's, as of the last display list
int graphics_api = -1;  // RT64's chosen API (RT64::UserConfiguration::GraphicsAPI), for srw64_graphics_info
std::filesystem::path capture_directory;
std::vector<std::string> gpu_names;  // gpu_report's adapters, for the failure message
}  // namespace
#ifdef __SWITCH__
std::string srw64_switch_perf_system();   // switch/switch_platform.cpp: memory and core loads
extern "C" void srw64_switch_background_thread();   // the same: the lowest priority for a helper thread
void srw64_switch_finish_session();
bool srw64_switch_log_flush(int wait_ms);   // the same: what is pending into console.log, now
static bool switch_window_close_requested = false;
const std::vector<uint32_t>& srw64_switch_splash();   // the same: the loading screen's last step
void srw64_switch_drop_splash();
void srw64_switch_error(const std::string& message, const std::string& details);
void srw64_switch_boot_end();   // switch/switch_platform.cpp: the launch's text console goes
#endif
void srw64_error_box(const std::string& message) {
#ifdef _WIN32
    // Topmost, over the game's own window. Not owned by it: that window's thread (the main
    // thread) waits for this one (the renderer's), so it could not take the box's messages.
    std::wstring text(size_t(MultiByteToWideChar(CP_UTF8, 0, message.c_str(), -1, nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, message.c_str(), -1, text.data(), int(text.size()));
    MessageBoxW(nullptr, text.c_str(), L"Marchwind64", MB_OK | MB_ICONERROR | MB_SETFOREGROUND | MB_TOPMOST);
#elif defined(__SWITCH__)
    srw64_switch_error(message, {});   // the system's error box (switch/switch_platform.cpp)
#else
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Marchwind64", message.c_str(), nullptr);
#endif
}
namespace {
// The game cannot draw (no window, or no device RT64 can use): tell the player in their
// language (startup_failure.hpp) and leave, without the crash dump an abort would add to
// what console.log already says. Tool and test runs, not interactive, keep the abort.
[[noreturn]] void graphics_failure(const std::string& detail) {
    const char* interactive = std::getenv("SRW64_INTERACTIVE");
    if (!interactive || std::string(interactive) != "1") std::abort();
#if defined(_WIN32) && !defined(SRW64_GL_ONLY)
    // RT64 passed the check at the start (renderer_fallback.hpp) and failed anyway: the game
    // starts again with the GL renderer, with the same command line, once this process has left.
    if (!srw64::renderer_mode::gl() && srw64::renderer_fallback::hand_over(detail.empty() ? std::string("setup") : detail)) {
        srw64::console_log::flush_now();
        std::_Exit(0);
    }
#endif
    std::string locale = "zh-Hans";
    if (const char* path = std::getenv("SRW64_PRESENTATION_SETTINGS")) {
        std::ifstream file(std::filesystem::path(reinterpret_cast<const char8_t*>(path)));
        const auto saved = nlohmann::json::parse(file, nullptr, false);
        if (saved.is_object() && saved.contains("locale") && saved["locale"].is_string()) locale = saved["locale"].get<std::string>();
        // A language package's locale: its fallback, once the packages are read; English before.
        // Korean, built in though it stands on English, has its own message; Hong Kong reads
        // Taiwan's (it stands on zh-Hant).
        if (const auto style = srw64::localization::style(locale); style != locale && locale != "ko") locale = style;
        if (locale == "zh-Hant-HK") locale = "zh-Hant";
        else if (locale != "ja" && locale != "zh-Hans" && locale != "zh-Hant" && locale != "en" && locale != "ko") locale = "en";
    }
    std::string log;
    if (!capture_directory.empty()) {
        const auto text = (capture_directory / "console.log").u8string();
        log.assign(text.begin(), text.end());
    }
    auto message = srw64::startup_failure::message(locale, gpu_names, log, detail);
#ifdef __ANDROID__
    if (RT64::AndroidGpuDriverTooOld) message = srw64::startup_failure::old_android_driver(locale);
#endif
    srw64_error_box(message);
    fprintf(stderr, "SRW64_GRAPHICS_FAILURE_SHOWN\n");
    srw64::console_log::flush_now();
    std::_Exit(3);
}
uint64_t presented_frames{};
std::string capture_clock = "native_vi_at_draw";
// The screenshot key (F12 or Print Screen unless rebound) asks; the shared UI first takes the
// touch controls and the frame-rate readout off the screen, then arms the shot, and the next
// present goes to screenshots/ in the user folder (srw64_take_screenshot_request).
std::atomic<bool> player_shot_requested{};
std::atomic<bool> player_shot_armed{};
// The HD images as a package requirement (mod_library.hpp builtin_hd), registered once the
// image mode is set up: usable when the HD pack is there and the setting asks for HD; the
// version from the bundle's hd.json beside the art (update_check.cpp reads the same file),
// 0.0.0 for a pack without one. Switching with F6 later leaves it as it is (the packages' data
// cannot change under the units on the map); the new setting counts at the next start.
static void register_hd_requirement(const char* art, bool hd) {
    std::optional<srw64::mods::Version> version;
    if (hd && art && *art) {
        version = srw64::mods::Version{};
        std::ifstream file(std::filesystem::path(art).parent_path() / "hd.json");
        const auto bundle = nlohmann::json::parse(file, nullptr, false);
        if (bundle.is_object() && bundle.contains("version") && bundle["version"].is_string())
            if (const auto v = srw64::mods::parse_version(bundle["version"].get<std::string>())) version = *v;
    }
    srw64::mods::set_builtin(srw64::mods::builtin_hd, version);
}

// Work the GL render thread hands off, in order on one thread of its own: a debug screenshot's
// PNG took a second on the Switch, a second the game stood still.
// Started by the first job. Never destroyed (a joinable std::thread at exit() is
// std::terminate); on the Switch an empty job ends it at exit, as a thread still running once
// main has returned wakes in code hbloader has already unloaded (2026-11-23).
static std::mutex background_mutex;
static std::condition_variable background_wake;
static std::deque<std::function<void()>> background_jobs;
static std::thread* background_worker = nullptr;
void run_in_background(std::function<void()> job) {
    std::lock_guard lock(background_mutex);
    if (!background_worker) {
        background_worker = new std::thread([] {
#ifdef __SWITCH__
            srw64_switch_background_thread();
#endif
            for (;;) {
                std::function<void()> next;
                {
                    std::unique_lock lock(background_mutex);
                    background_wake.wait(lock, [] { return !background_jobs.empty(); });
                    next = std::move(background_jobs.front());
                    background_jobs.pop_front();
                }
                if (!next) return;
                next();
            }
        });
    }
    if (job) background_jobs.push_back(std::move(job));
    background_wake.notify_one();
}
#ifdef __SWITCH__
// The jobs already handed over done, then the thread ended and joined.
static void stop_background() {
    {
        std::lock_guard lock(background_mutex);
        if (!background_worker) return;
        background_jobs.push_back({});
    }
    background_wake.notify_one();
    background_worker->join();
    delete background_worker;
    background_worker = nullptr;
}
#endif
// The Enter of an Alt + Enter (full screen, frontend.cpp) is not START until it is let go,
// whichever key comes up first.
SDL_Scancode alt_enter_key = SDL_SCANCODE_UNKNOWN;
#ifdef __ANDROID__
// SRW64Activity.publishScreenshot over JNI: where the PNG went as the player sees it, or empty.
std::string publish_android_screenshot(const std::filesystem::path& path) {
    auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    auto activity = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!env || !activity) return {};
    std::string shown;
    const jclass type = env->GetObjectClass(activity);
    if (const jmethodID method = env->GetMethodID(type, "publishScreenshot", "(Ljava/lang/String;)Ljava/lang/String;")) {
        const jstring argument = env->NewStringUTF(path.string().c_str());
        if (auto value = static_cast<jstring>(env->CallObjectMethod(activity, method, argument))) {
            if (const char* chars = env->GetStringUTFChars(value, nullptr)) {
                shown = chars;
                env->ReleaseStringUTFChars(value, chars);
            }
            env->DeleteLocalRef(value);
        }
        env->DeleteLocalRef(argument);
    }
    if (env->ExceptionCheck()) { env->ExceptionClear(); shown.clear(); }
    env->DeleteLocalRef(type);
    env->DeleteLocalRef(activity);
    return shown;
}
#endif
// GPU completion thread: writes the picture as a dated PNG and says where it went.
void save_player_screenshot(const uint8_t* rgba, uint32_t width, uint32_t height) {
#ifdef SRW64_NATIVE_DIALOGUE
    const auto folder = srw64::settings::data_folder() / "screenshots";
#else
    const auto folder = capture_directory / "screenshots";
#endif
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char stamp[32];
    std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &local);
    auto path = folder / ("Marchwind64-" + std::string(stamp) + ".png");
    for (int n = 2; std::filesystem::exists(path, error); ++n)
        path = folder / ("Marchwind64-" + std::string(stamp) + "-" + std::to_string(n) + ".png");
    // Opaque whatever the swap chain's alpha holds.
    std::vector<uint8_t> opaque(rgba, rgba + size_t(width) * height * 4);
    for (size_t i = 3; i < opaque.size(); i += 4) opaque[i] = 255;
    const bool written = stbi_write_png(path.string().c_str(), width, height, 4, opaque.data(), width * 4);
    fprintf(stderr, "SRW64_SCREENSHOT %s %s\n", written ? "saved" : "failed", path.string().c_str());
#ifdef __ANDROID__
    // The private folder is out of a player's reach: out to Documents/Marchwind64/screenshots
    // (SRW64Activity.publishScreenshot), and the notice names that.
    if (written) {
        if (const auto shown = publish_android_screenshot(path); !shown.empty()) {
            path = shown;
            fprintf(stderr, "SRW64_SCREENSHOT published %s\n", shown.c_str());
        }
    }
#endif
#ifdef SRW64_NATIVE_DIALOGUE
    auto text = srw64::localization::catalog().ui(written ? "screenshot_saved" : "screenshot_failed");
    if (const auto at = text.find("{path}"); at != std::string::npos) text.replace(at, 6, path.string());
    srw64::notices::post("screenshot", text);
#endif
}
// SDL is polled on the window thread; the game reads one coherent snapshot.
std::atomic<uint32_t> keyboard_state{}, pad_state{};
SDL_GameController* pad{};

// input_bindings.hpp spells SDL's numbers out so it needs no SDL.
static_assert(SDL_SCANCODE_Z == srw64::input::scancode::Z && SDL_SCANCODE_RETURN == srw64::input::scancode::Return &&
              SDL_SCANCODE_SPACE == srw64::input::scancode::Space && SDL_SCANCODE_UP == srw64::input::scancode::Up &&
              SDL_SCANCODE_A == srw64::input::scancode::A && SDL_SCANCODE_ESCAPE == srw64::input::scancode::Escape &&
              SDL_SCANCODE_T == srw64::input::scancode::T && SDL_SCANCODE_1 == srw64::input::scancode::N1 &&
              SDL_SCANCODE_4 == srw64::input::scancode::N4 && SDL_SCANCODE_BACKSPACE == srw64::input::scancode::Backspace);
static_assert(SDL_CONTROLLER_BUTTON_BACK == srw64::input::pad_button::Back && SDL_CONTROLLER_BUTTON_START == srw64::input::pad_button::Start &&
              SDL_CONTROLLER_BUTTON_LEFTSHOULDER == srw64::input::pad_button::LeftShoulder &&
              SDL_CONTROLLER_BUTTON_DPAD_RIGHT == srw64::input::pad_button::DRight && SDL_CONTROLLER_BUTTON_MAX == srw64::input::pad_button::Count);
static_assert(SDL_CONTROLLER_AXIS_RIGHTY == srw64::input::pad_axis::RightY && SDL_CONTROLLER_AXIS_TRIGGERRIGHT == srw64::input::pad_axis::TriggerRight &&
              SDL_CONTROLLER_AXIS_MAX == srw64::input::pad_axis::Count);

// The physical key of the same name as a key the debug interface holds or presses.
SDL_Scancode virtual_scancode(srw64::debug::Key key) {
    static const auto table = [] {
        std::array<SDL_Scancode, srw64::debug::KeyCount> t{};
        for (unsigned k = 0; k < srw64::debug::KeyCount; ++k)
            t[k] = SDL_GetScancodeFromName(std::string(srw64::debug::key_names[k]).c_str());
        return t;
    }();
    return table[key];
}

// At 16:10 the original's 4:3 stays centred, but what the game draws across the whole
// frame reaches the sides: its clear colour (grey in battle), full-screen flashes, the
// after-images the battle copies from earlier frames. Until a scene is widened on purpose
// (docs/design/deck-16x10.md) the sides are black, like the 4:3 picture's pillarbox.
// Each frame says how much of the picture it fills (wide_map::Shape): all of it, the band a
// widened tactical map's view covers, or the original's 4:3 (art not yet drawn wider).
// RT64: the scene picture, its present hook and the renderer (none in the GL-only host).
#ifndef SRW64_GL_ONLY
void mask_sides(plume::RenderCommandList* list, plume::RenderFramebuffer* framebuffer) {
    const float width = float(framebuffer->getWidth()), height = float(framebuffer->getHeight());
    const float scale = srw64::frame::scale(width, height), picture = srw64::frame::width(width, height);
    const auto shape = srw64::wide_map::frame_shape(RT64::GetRenderHookWorkloadId());
    if (shape.fill == srw64::wide_map::Shape::Fill::whole) return;
    float band_left = (picture - srw64::frame::kWidth) / 2, band_right = (picture + srw64::frame::kWidth) / 2;
    if (shape.fill == srw64::wide_map::Shape::Fill::view) { band_left = shape.left; band_right = shape.right; }
    const float origin = (width - picture * scale) / 2;
    const int32_t left = std::max(0, int32_t(std::lround(origin + band_left * scale)));
    const int32_t right = std::min(int32_t(width), int32_t(std::lround(origin + band_right * scale)));
    if (left <= 0 && right >= int32_t(width)) return;
    plume::RenderRect sides[2];
    uint32_t count = 0;
    if (left > 0) sides[count++] = {0, 0, left, int32_t(height)};
    if (right < int32_t(width)) sides[count++] = {right, 0, int32_t(width), int32_t(height)};
    list->setFramebuffer(framebuffer);
    list->clearColor(0, plume::RenderColor(0.f, 0.f, 0.f, 1.f), sides, count);
}

void capture_frame(plume::RenderCommandList* list, plume::RenderFramebuffer* framebuffer) {
    using namespace plume;
    mask_sides(list, framebuffer);
    // For the frame-pacing test (docs/design/60fps.md §9): SRW64_PRESENT_HOOK=0 draws
    // nothing of ours in RT64's present, to see what our drawing costs the present thread.
    static const bool hook_off = std::getenv("SRW64_PRESENT_HOOK") && std::string(std::getenv("SRW64_PRESENT_HOOK")) == "0";
    if (hook_off) { ++presented_frames; srw64::frame_rate::present_sent(); srw64::stall::present_done(); return; }
#ifdef SRW64_NATIVE_DIALOGUE
    srw64::dialogue::gpu_draw(list, framebuffer, RT64::GetRenderHookWorkloadId());
    // Clear workload-keyed guest naming frames before the shared UI renders.
    const auto name_workload=RT64::GetRenderHookWorkloadId();
    const bool name_cover=srw64::names::frame_cover(name_workload);
    if(name_cover) {
#ifdef __APPLE__
        if(metal_backend) {
        auto* name_commands=static_cast<plume::MetalCommandList*>(list);
        name_commands->endActiveRenderEncoder();name_commands->endActiveBlitEncoder();
        auto* pass=MTL::RenderPassDescriptor::renderPassDescriptor();
        auto* color=pass->colorAttachments()->object(0);
        color->setTexture(static_cast<const plume::MetalFramebuffer*>(framebuffer)->colorAttachments[0].getTexture());
        color->setLoadAction(MTL::LoadActionClear);color->setStoreAction(MTL::StoreActionStore);
        color->setClearColor(MTL::ClearColor(.028,.045,.07,1));
        name_commands->mtl->renderCommandEncoder(pass)->endEncoding();
        } else
#endif
        {
            list->setFramebuffer(framebuffer);
            list->clearColor(0, RenderColor(.028f,.045f,.07f,1.f));
        }
    }
    // With a RetroArch preset (post_filter.hpp): the pages that belong to the game picture,
    // then the preset over the picture, its dialogue and those pages, then the rest of the
    // interface (settings, notices, the bezel) sharp on top.
    bool ui_drawn;
    if(srw64::post_filter::active()) {
        const bool pages=srw64::ui::draw(list,framebuffer,name_cover,0);
        ui_drawn=pages;
        const float width = float(framebuffer->getWidth()), height = float(framebuffer->getHeight());
        const float scale = srw64::frame::scale(width, height), picture = srw64::frame::width(width, height);
        const float w = picture * scale, h = srw64::frame::kHeight * scale;
        srw64::post_filter::apply(list, framebuffer, int(std::lround((width - w) / 2)), int(std::lround((height - h) / 2)),
                                  int(std::lround(w)), int(std::lround(h)), picture, pages);
        ui_drawn=srw64::ui::draw(list,framebuffer,name_cover,1) || ui_drawn;
    } else {
        ui_drawn=srw64::ui::draw(list,framebuffer,name_cover);
    }
    srw64_after_gpu(list,[name_workload,name_cover,ui_drawn](bool completed) {
        if(ui_drawn)srw64::ui::presented();
        if(completed)srw64::names::cover_presented(name_workload,name_cover);
    });
#endif
    const uint64_t frame = ++presented_frames;
    srw64::frame_rate::present_sent();
    srw64::stall::present_done();
    const uint64_t vi = srw64_current_vi();
    const std::string clock_name = capture_clock;
    const int image_mode = srw64::presentation::image_mode.current();
    const uint64_t workload = RT64::GetRenderHookWorkloadId();
    srw64::frame_rate::present_workload(workload);
    // Opt-in temporal QA: sample every completed frame, so a single bad present is visible;
    // a frame that changes sharply is also saved whole.
    static const uint64_t trace_begin = std::getenv("SRW64_FRAME_TRACE_FROM") ? std::stoull(std::getenv("SRW64_FRAME_TRACE_FROM")) : UINT64_MAX;
    static const uint64_t trace_end = std::getenv("SRW64_FRAME_TRACE_TO") ? std::stoull(std::getenv("SRW64_FRAME_TRACE_TO")) : 0;
    const bool trace = vi >= trace_begin && vi <= trace_end;
    // A debug-interface screenshot request takes this present; a recording takes every one.
    const auto debug_shot = srw64::debug::screenshots().take();
    const bool recording = srw64::debug::recording().active();
    // The player's screenshot key (F12, Print Screen unless rebound) takes this one too, the window as shown.
    const bool player_shot = player_shot_armed.exchange(false);
    // The Vita renderer's reference picture of a dumped list (gbi_stats.hpp).
    std::string dump_shot;
#ifdef SRW64_NATIVE_DIALOGUE
    dump_shot = srw64::gbi_stats::take_shot(workload);
#endif
    if (!trace && !debug_shot && !recording && !player_shot && dump_shot.empty()) return;
    nlohmann::json dialogue_trace=nullptr;
#ifdef SRW64_NATIVE_DIALOGUE
    if(trace)if(auto snapshot=srw64::dialogue::presented_frame(workload)) {
        unsigned visible=0,active=0;
        for(const auto& box:snapshot->boxes)if(box.visible && !box.layout.pages.empty()) {
            ++visible;if(box.active)++active;
        }
        dialogue_trace={{"visible_boxes",visible},{"active_boxes",active},
            {"locale",snapshot->catalog?snapshot->catalog->locale:srw64::localization::catalog().locale},
            {"automatic",snapshot->auto_read},{"speed",snapshot->speed},{"speed_maximum",srw64::dialogue::Reader::max_speed},{"native_vi",snapshot->vi},
            {"reading_event",snapshot->reading_event},{"history_open",snapshot->history_open},
            {"advance",{{"visible",snapshot->advance.visible},{"permille",snapshot->advance.permille},
                        {"waiting",snapshot->advance.waiting},{"paused",snapshot->advance.paused}}}};
        const auto* focus=snapshot->focused_box();
        dialogue_trace["focus"]=focus?nlohmann::json({{"slot",focus->slot},{"event",focus->event},
            {"active",focus->active},{"page",focus->page},{"pages",focus->layout.pages.size()},
            {"x",focus->x},{"y",focus->y}}):nlohmann::json(nullptr);
    }
#endif
    const uint32_t width = framebuffer->getWidth(), height = framebuffer->getHeight();
    const uint32_t row_pixels = (width + 63) & ~63U;
    auto buffer = std::shared_ptr<RenderBuffer>(capture_device->createBuffer(RenderBufferDesc::ReadbackBuffer((uint64_t)row_pixels * 4 * height)));
#ifdef __ANDROID__
    bool bgra = false;  // the swap chain is R8G8B8A8 there (rt64_android_patches.py)
#else
    bool bgra = true;
#endif
#ifdef __APPLE__
    if (metal_backend) {
    const auto* metal_framebuffer = static_cast<const plume::MetalFramebuffer*>(framebuffer);
    if (metal_framebuffer->colorAttachments.size() != 1) std::abort();
    const auto& attachment = metal_framebuffer->colorAttachments[0];
    bgra = attachment.format == RenderFormat::B8G8R8A8_UNORM;
    if (!bgra && attachment.format != RenderFormat::R8G8B8A8_UNORM) {
        fprintf(stderr, "SRW64_CAPTURE_UNSUPPORTED_FORMAT %u\n", (unsigned)attachment.format);
        return;
    }
    // Metal: a texture-to-buffer blit on the same command buffer, after ending the
    // render encoder and before presentation.
    auto* command_list = static_cast<plume::MetalCommandList*>(list);
    command_list->checkActiveBlitEncoder();
    auto* blit = command_list->activeBlitEncoder;
    blit->copyFromTexture(attachment.getTexture(), 0, 0, MTL::Origin(0, 0, 0), MTL::Size(width, height, 1),
                         static_cast<plume::MetalBuffer*>(buffer.get())->mtl, 0, row_pixels * 4, (uint64_t)row_pixels * 4 * height);
    command_list->endActiveBlitEncoder();
    } else
#endif
    {
        // Vulkan and D3D12: copy RT64's swapchain image (B8G8R8A8, rt64_application.cpp)
        // into the buffer (prepare_rt64.py), then return it to COLOR_WRITE for RT64's
        // present barrier.
        auto* texture = RT64::GetRenderHookSwapChainTexture();
        if (!texture) {
            if (debug_shot) srw64::debug::screenshots().finish(debug_shot->id, {{"error", "no swapchain texture to read back"}});
            return;
        }
        list->barriers(RenderBarrierStage::COPY, RenderTextureBarrier(texture, RenderTextureLayout::COPY_SOURCE));
        list->copyTextureRegion(RenderTextureCopyLocation::PlacedFootprint(buffer.get(), bgra ? RenderFormat::B8G8R8A8_UNORM : RenderFormat::R8G8B8A8_UNORM, width, height, 1, row_pixels),
                                RenderTextureCopyLocation::Subresource(texture));
        list->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(texture, RenderTextureLayout::COLOR_WRITE));
    }
    const bool interactive = std::getenv("SRW64_INTERACTIVE") && std::string(std::getenv("SRW64_INTERACTIVE")) == "1";
    const auto path = capture_directory / (interactive ? "present-latest.png" : "present-" + std::to_string(frame) + ".png");
    srw64_after_gpu(list, [buffer, width, height, row_pixels, bgra, path, frame, vi, clock_name, image_mode, workload, trace, dialogue_trace, debug_shot, recording, player_shot, dump_shot](bool completed) {
        if (!completed) {
            fprintf(stderr, "SRW64_CAPTURE_GPU_FAILED\n");
            if (debug_shot) srw64::debug::screenshots().finish(debug_shot->id, {{"error", "GPU capture failed"}});
            return;
        }
        auto* raw = static_cast<const uint8_t*>(buffer->map());
        std::vector<uint8_t> rgba((uint64_t)width * height * 4);
        for (uint32_t y = 0; y < height; ++y) for (uint32_t x = 0; x < width; ++x) {
            const auto* pixel = raw + ((uint64_t)y * row_pixels + x) * 4;
            auto* out = rgba.data() + ((uint64_t)y * width + x) * 4;
            out[0] = pixel[bgra ? 2 : 0]; out[1] = pixel[1]; out[2] = pixel[bgra ? 0 : 2]; out[3] = pixel[3];
        }
        buffer->unmap();
        bool anomaly=false;
        if(trace) {
            static std::vector<uint8_t> previous;
            static std::ofstream samples(capture_directory/"frame-trace.rgb",std::ios::binary);
            static std::ofstream events(capture_directory/"frame-trace.jsonl");
            std::vector<uint8_t> sample(160*120*3);
            uint64_t difference=0,luminance=0;
            for(unsigned y=0;y<120;++y)for(unsigned x=0;x<160;++x)for(unsigned c=0;c<3;++c) {
                const size_t i=(y*160+x)*3+c;
                sample[i]=rgba[((y*height/120)*width+x*width/160)*4+c];
                luminance+=sample[i];
                if(!previous.empty())difference+=std::abs(int(sample[i])-int(previous[i]));
            }
            const double change=double(difference)/sample.size();
            anomaly=!previous.empty() && change>2;
            samples.write(reinterpret_cast<const char*>(sample.data()),sample.size());samples.flush();
            events<<nlohmann::json({{"present",frame},{"vi",vi},{"workload",workload},{"image_mode",image_mode},
                {"mean_rgb",double(luminance)/sample.size()},{"mean_delta",change},{"width",160},{"height",120},
                {"dialogue",dialogue_trace}}).dump()<<'\n';events.flush();
            previous=std::move(sample);
        }
        if (recording) srw64::debug::recording().add(rgba.data(), width, height);
        if (debug_shot) {
            const bool written = stbi_write_png(debug_shot->path.string().c_str(), width, height, 4, rgba.data(), width * 4);
            srw64::debug::screenshots().finish(debug_shot->id, written
                ? nlohmann::json({{"path", debug_shot->path.string()}, {"present", frame}, {"vi", vi},
                                  {"width", width}, {"height", height}, {"image_mode", image_mode}})
                : nlohmann::json({{"error", "cannot write " + debug_shot->path.string()}}));
        }
        if (player_shot) save_player_screenshot(rgba.data(), width, height);
        if (!dump_shot.empty()) stbi_write_png(dump_shot.c_str(), width, height, 4, rgba.data(), width * 4);
        if(!anomaly)return;
        if (!stbi_write_png(path.string().c_str(), width, height, 4, rgba.data(), width * 4)) std::abort();
        auto metadata_path = path;
        metadata_path.replace_extension("json");
        std::ofstream metadata(metadata_path);
        metadata << "{\"schema\":\"srw64.native-gpu-frame.v1\",\"present\":" << frame
                 << ",\"" << clock_name << "\":" << vi << ",\"width\":" << width << ",\"height\":" << height
                 << ",\"image_mode\":" << image_mode << ",\"GPU_completion\":\"completed\"}\n";
        fprintf(stderr, "SRW64_CAPTURE %s vi=%llu %ux%u\n", path.filename().string().c_str(), (unsigned long long)vi, width, height);
    });
}

class SRW64Renderer final : public ultramodern::renderer::RendererContext {
public:
    SRW64Renderer(uint8_t* rdram, ultramodern::renderer::WindowHandle handle) {
        srw64::marker::configure(capture_directory);
        srw64::hdmap::configure(capture_directory);
        srw64::portraits::install();   // MOD portraits draw without the HD pack too
        srw64::unit_icons::install();  // and MOD map icons
        srw64::backgrounds::initialize(capture_directory);
        RT64::SetRenderHooks([](plume::RenderInterface* rhi, plume::RenderDevice* device) {
            capture_device = device;
#ifdef __APPLE__
            metal_backend = rhi->getCapabilities().shaderFormat == plume::RenderShaderFormat::METAL;
#endif
            srw64::gpu::init(rhi, device);
            {
                const auto format = rhi->getCapabilities().shaderFormat;
                using srw64::post_filter::Backend;
                srw64::post_filter::init(format == plume::RenderShaderFormat::METAL ? Backend::metal :
                                         format == plume::RenderShaderFormat::SPIRV ? Backend::vulkan :
                                         format == plume::RenderShaderFormat::DXIL ? Backend::d3d12 : Backend::none, capture_directory);
            }
            srw64::marker::gpu_init();
            srw64::hdmap::gpu_init();
            srw64::portraits::gpu_init();
            srw64::unit_icons::gpu_init();
            srw64::backgrounds::gpu_init();
            srw64::sprites::gpu_init();
#ifdef SRW64_NATIVE_DIALOGUE
            srw64::dialogue::gpu_init(rhi, device, capture_directory);
            srw64::ui::render_init(rhi,device);
#endif
        }, capture_frame, [] {
            // Nothing is in flight after RT64's last present wait; settle the UI anyway.
            run_after_present(false);
            srw64::post_filter::shutdown();
            srw64::battle_preload::shutdown();
            srw64::marker::shutdown();
            srw64::hdmap::shutdown();
            srw64::portraits::shutdown();
            srw64::unit_icons::shutdown();
            srw64::backgrounds::shutdown();
            srw64::sprites::shutdown();
#ifdef SRW64_NATIVE_DIALOGUE
            srw64::ui::render_shutdown();
            srw64::dialogue::gpu_shutdown();
#endif
            srw64::gpu::shutdown();
        });
        RT64::SetRenderHookPresented([](unsigned long long) { run_after_present(true); });
        RT64::Application::Core core{};
#if defined(__APPLE__)
        core.window.window = handle.window;
        core.window.view = handle.view;
#elif defined(_WIN32)
        core.window = handle.window;
#elif defined(__ANDROID__)
        // ultramodern hands over the SDL window; Plume wants its ANativeWindow.
        SDL_SysWMinfo info{};
        SDL_VERSION(&info.version);
        if (!SDL_GetWindowWMInfo(handle, &info) || info.subsystem != SDL_SYSWM_ANDROID) std::abort();
        core.window = info.info.android.window;
        // Back from the background the activity has a new window (rt64_android_patches.py):
        // Plume asks SDL for it when it remakes the swap chain; null while there is none.
        android_window = handle;
        plume::AndroidCurrentWindow = android_current_window;
#else
        core.window = handle;
#endif
        core.checkInterrupts = [] {};
        core.HEADER = header.data();
        core.RDRAM = rdram;
        core.DMEM = dmem.data();
        core.IMEM = imem.data();
        core.MI_INTR_REG = &mi_interrupt;
        core.DPC_START_REG = &dpc_start;
        core.DPC_END_REG = &dpc_end;
        core.DPC_CURRENT_REG = &dpc_current;
        core.DPC_STATUS_REG = &dpc_status;
        core.DPC_CLOCK_REG = &dpc_clock;
        core.DPC_BUFBUSY_REG = &dpc_buffer_busy;
        core.DPC_PIPEBUSY_REG = &dpc_pipe_busy;
        core.DPC_TMEM_REG = &dpc_tmem;
        auto* vi = ultramodern::renderer::get_vi_regs();
#define SRW64_VI(name) core.name = &vi->name
        SRW64_VI(VI_STATUS_REG); SRW64_VI(VI_ORIGIN_REG); SRW64_VI(VI_WIDTH_REG);
        SRW64_VI(VI_INTR_REG); SRW64_VI(VI_V_CURRENT_LINE_REG); SRW64_VI(VI_TIMING_REG);
        SRW64_VI(VI_V_SYNC_REG); SRW64_VI(VI_H_SYNC_REG); SRW64_VI(VI_LEAP_REG);
        SRW64_VI(VI_H_START_REG); SRW64_VI(VI_V_START_REG); SRW64_VI(VI_V_BURST_REG);
        SRW64_VI(VI_X_SCALE_REG); SRW64_VI(VI_Y_SCALE_REG);
#undef SRW64_VI
        RT64::ApplicationConfiguration configuration;
        configuration.useConfigurationFile = false;
        app = std::make_unique<RT64::Application>(core, configuration);
        using GraphicsAPI = RT64::UserConfiguration::GraphicsAPI;
#ifdef __APPLE__
        app->userConfig.graphicsAPI = GraphicsAPI::Metal;
#else
        // RT64 picks Vulkan on Linux, and D3D12 with a Vulkan fallback on Windows.
        app->userConfig.graphicsAPI = GraphicsAPI::Automatic;
#endif
        // SRW64_GRAPHICS_API=vulkan (MoltenVK on a Mac), d3d12 or metal: for tests, and on
        // Windows for players whose GPU fails under D3D12 (the launcher passes it, launch.cpp).
        if (const char* api = std::getenv("SRW64_GRAPHICS_API")) {
            const std::string name = api;
            if (name == "vulkan") app->userConfig.graphicsAPI = GraphicsAPI::Vulkan;
            else if (name == "d3d12") app->userConfig.graphicsAPI = GraphicsAPI::D3D12;
            else if (name == "metal") app->userConfig.graphicsAPI = GraphicsAPI::Metal;
        }
        app->userConfig.resolution = std::getenv("SRW64_NATIVE_RESOLUTION") && std::string(std::getenv("SRW64_NATIVE_RESOLUTION")) == "1"
            ? RT64::UserConfiguration::Resolution::WindowIntegerScale : RT64::UserConfiguration::Resolution::Original;
        if (const char* scale = std::getenv("SRW64_RESOLUTION_SCALE")) {
            char* end = nullptr;
            const long value = std::strtol(scale, &end, 10);
            if (end == scale || *end || value < 1 || value > 8) {
                fprintf(stderr, "SRW64_INVALID_RESOLUTION_SCALE %s\n", scale);
                std::abort();
            }
            app->userConfig.resolution = RT64::UserConfiguration::Resolution::Manual;
            app->userConfig.resolutionMultiplier = value;
        }
        fprintf(stderr, "SRW64_RENDER_RESOLUTION mode=%d multiplier=%.0f\n",
                int(app->userConfig.resolution), app->userConfig.resolutionMultiplier);
        configure_aspect(srw64::frame::kWidth);   // the window's shape is known from the first frame
        // Frames between the game's 30 (RT64 interpolation, docs/design/60fps.md): the
        // player's setting (refresh_rate, the original 30 by default), or for tests
        // SRW64_REFRESH_RATE=display|original|<rate>.
        app->userConfig.refreshRate = refresh_rate_setting();
        app->userConfig.refreshRateTarget = 60;   // the "60" choice (Manual), capped at the display's rate by RT64
        if (const char* rate = std::getenv("SRW64_REFRESH_RATE")) {
            const std::string value = rate;
            char* end = nullptr;
            const long target = std::strtol(rate, &end, 10);
            if (value == "display") app->userConfig.refreshRate = RT64::UserConfiguration::RefreshRate::Display;
            else if (value == "original") app->userConfig.refreshRate = RT64::UserConfiguration::RefreshRate::Original;
            else if (end != rate && !*end && target >= 10 && target <= 1000) {
                app->userConfig.refreshRate = RT64::UserConfiguration::RefreshRate::Manual;
                app->userConfig.refreshRateTarget = int(target);
            }
            refresh_rate_fixed = true;
        }
        fprintf(stderr, "SRW64_REFRESH_RATE mode=%d target=%d\n", int(app->userConfig.refreshRate), app->userConfig.refreshRateTarget);
        // 4x MSAA; SRW64_MSAA=0/2/4/8 for comparisons. RT64 falls back when the device
        // lacks the sample count; native draws follow the scene target's sample count.
        app->userConfig.antialiasing = RT64::UserConfiguration::Antialiasing::MSAA4X;
#ifdef __ANDROID__
        // A phone GPU (docs/design/android-port.md): no MSAA, 8-bit colour targets (RT64
        // picks 16-bit when device memory exceeds 512 MB, which shared memory always does)
        // and no idle compute work to keep the GPU clock up.
        app->userConfig.antialiasing = RT64::UserConfiguration::Antialiasing::None;
        app->userConfig.internalColorFormat = RT64::UserConfiguration::InternalColorFormat::Standard;
        app->userConfig.idleWorkActive = false;
#endif
#ifdef SRW64_NATIVE_DIALOGUE
        // The player's switch (settings msaa), read before the device starts.
        if (!srw64::settings::msaa_at_start()) app->userConfig.antialiasing = RT64::UserConfiguration::Antialiasing::None;
#endif
        if (const char* msaa = std::getenv("SRW64_MSAA")) {
            const std::string value = msaa;
            app->userConfig.antialiasing = value == "0" ? RT64::UserConfiguration::Antialiasing::None
                : value == "2" ? RT64::UserConfiguration::Antialiasing::MSAA2X
                : value == "8" ? RT64::UserConfiguration::Antialiasing::MSAA8X
                : RT64::UserConfiguration::Antialiasing::MSAA4X;
        }
        // For comparisons with the Android settings: SRW64_COLOR_FORMAT=standard (8-bit) or high.
        if (const char* color = std::getenv("SRW64_COLOR_FORMAT")) {
            const std::string value = color;
            if (value == "standard") app->userConfig.internalColorFormat = RT64::UserConfiguration::InternalColorFormat::Standard;
            else if (value == "high") app->userConfig.internalColorFormat = RT64::UserConfiguration::InternalColorFormat::High;
        }
        fprintf(stderr, "SRW64_MSAA samples=%u\n", app->userConfig.msaaSampleCount());
        app->userConfig.developerMode = false;
        const auto result = app->setup(0);
        switch (app->chosenGraphicsAPI) {
        case RT64::UserConfiguration::GraphicsAPI::D3D12: chosen_api = ultramodern::renderer::GraphicsApi::D3D12; break;
        case RT64::UserConfiguration::GraphicsAPI::Vulkan: chosen_api = ultramodern::renderer::GraphicsApi::Vulkan; break;
        default: chosen_api = ultramodern::renderer::GraphicsApi::Metal; break;
        }
        fprintf(stderr, "SRW64_GRAPHICS_API %d\n", int(app->chosenGraphicsAPI));
        graphics_api = int(app->chosenGraphicsAPI);
        setup_result = result == RT64::Application::SetupResult::Success
            ? ultramodern::renderer::SetupResult::Success : ultramodern::renderer::SetupResult::GraphicsDeviceNotFound;
        if (setup_result != ultramodern::renderer::SetupResult::Success) {
            fprintf(stderr, "SRW64_RT64_SETUP_FAILED result=%d\n", (int)result);
#ifdef __ANDROID__
            // The Pixel 3's old driver crashes destroying the device; the game leaves anyway.
            if (!RT64::AndroidGpuDriverTooOld)
#endif
            app.reset();
            graphics_failure({});
        }
        else {
            if (const char* directory = std::getenv("SRW64_TEXTURE_DUMP")) {
                std::filesystem::create_directories(directory);
                app->state->dumpingTexturesDirectory = directory;
            }
            const std::string art_folder = srw64::hd_pack::art_folder();
            const char* art = art_folder.empty() ? nullptr : art_folder.c_str();
            const char* hd_available = std::getenv("SRW64_HD_AVAILABLE");
            if (hd_available && std::string(hd_available)=="0") {
                srw64::presentation::image_mode.configure(false);
                const nlohmann::json status={{"schema","srw64.image-mode.v1"},{"mode","original"},
                    {"hd_available",false},{"model_5600","original"},{"vi",srw64_current_vi()}};
                std::ofstream(capture_directory/"image-mode.json")<<status.dump(2)<<'\n';
                fprintf(stderr,"SRW64_IMAGE_MODE original hd_available=0\n");
            }
            if (const char* directory = art ? art : std::getenv("SRW64_FONT_PACK")) {
                if (!app->textureCache->loadReplacementDirectory(RT64::ReplacementDirectory(directory))) {
                    fprintf(stderr, "SRW64_FONT_PACK_FAILED %s\n", directory);
                    std::abort();
                }
                fprintf(stderr, "SRW64_TEXTURE_PACK_LOADED %s\n", directory);
                if(art) {
                    // The compiled/released RT64 manifest keeps each texture's family.
                    // Only map unit icons are affected by their independent preference.
                    std::ifstream file(std::filesystem::path(directory) / "rt64.json");
                    nlohmann::json database;
                    file >> database;
                    for(const auto& row:database.at("textures"))if(row.value("kind","")=="icon")
                        map_icon_hashes.push_back(std::stoull(row.at("hashes").at("rt64").get<std::string>(),nullptr,16));
                    const char* mode=std::getenv("SRW64_IMAGE_MODE");
                    srw64::presentation::image_mode.configure(mode && std::string(mode)=="hd");
                    register_hd_requirement(art, mode && std::string(mode)=="hd");
                    apply_images();
                    // Whole-image portraits ship beside the RT64 pack; they chain their
                    // native draw hooks after marker/hdmap.
                    srw64::portraits::configure(directory, capture_directory);
                    srw64::backgrounds::configure(directory, capture_directory);
                }
                const auto map_spec = std::filesystem::path(directory) / "srw64-worldmap-hd.json";
                if (std::filesystem::exists(map_spec)) {
                    std::ifstream input(map_spec);
                    input >> worldmap_spec;
                    // The Earth surfaces 5602-5606 of the story world map, 64 px tiles redrawn at 512.
                    const auto region = [](const nlohmann::json& id) { return id.is_number_unsigned() && id >= 5602 && id <= 5606; };
                    const bool regions = worldmap_spec.contains("resources") && !worldmap_spec.at("resources").empty() &&
                        std::all_of(worldmap_spec.at("resources").begin(), worldmap_spec.at("resources").end(), region);
                    if (worldmap_spec.at("schema") != "srw64.worldmap-hd.v1" || worldmap_spec.at("source_tile_size") != 64 || !regions)
                        throw std::runtime_error("Unsupported HD world-map specification");
                    worldmap_tile_size = worldmap_spec.at("replacement_tile_size").get<unsigned>();
                    if (worldmap_tile_size != 512)
                        throw std::runtime_error("Unsupported HD world-map tile density");
                    for (const auto& hash : worldmap_spec.at("hashes")) {
                        const auto value = hash.get<std::string>();
                        if (value.size() != 16 || value.find_first_not_of("0123456789abcdef") != std::string::npos)
                            throw std::runtime_error("Invalid HD world-map hash");
                        worldmap_hashes.push_back(std::stoull(value,nullptr,16));
                    }
                }
            }
            // Scene sprites: HD title frames from the art pack, and the story text drawn
            // natively with or without one. Chained after the portraits.
            srw64::sprites::configure(art ? std::filesystem::path(art) : std::filesystem::path(), capture_directory);
        }
    }
    bool valid() override { return app != nullptr; }
    bool update_config(const ultramodern::renderer::GraphicsConfig&, const ultramodern::renderer::GraphicsConfig&) override { return false; }
    void enable_instant_present() override {}
#ifdef __ANDROID__
    // Where a frame's time goes on the phone (docs/design/android-port.md): logged every
    // 60 display lists while the port is tuned.
    struct Timing {
        using clock = std::chrono::steady_clock;
        clock::time_point last{};
        double gap = 0, images = 0, lists = 0, screen = 0, gap_max = 0, lists_max = 0;
        unsigned count = 0, screens = 0;
        static double ms(clock::time_point a, clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); }
    } timing;
#endif
    void send_dl(const OSTask* task) override {
        srw64::frame_rate::list_sent();
#ifdef __ANDROID__
        srw64::big_cores::update(srw64::game_speed::running.load());
#endif
        const uint32_t original_rate = app->sharedQueueResources->viOriginalRate;
        srw64::frame_rate::original_rate.store(original_rate, std::memory_order_relaxed);
        if (!original_rate) srw64::frame_rate::lists_without_rate.fetch_add(1, std::memory_order_relaxed);
        if (srw64::draw_skip::skip(app->core.RDRAM, task->t.data_ptr & 0x3FFFFFF)) {
            // Undrawn at 3x or 4x on a slow device (draw_skip.hpp); what the game's hooks
            // queued for this picture goes with it.
            srw64::wide_map::take_shape();
#ifdef SRW64_NATIVE_DIALOGUE
            srw64::dialogue::take_frame(task->t.data_ptr & 0x3FFFFFF, task->t.data_size, display_copy, app->core.RDRAM);
#endif
            return;
        }
        // RT64 guesses the game's frame rate from its VI history, three equal gaps between
        // pictures or none; at 120 Hz a GPU finishing either side of an 8 ms tick rarely gives
        // three (the Seeker: half the gaps 3 or 5 ticks at 1x), and without a rate it does not
        // interpolate. The step rate is known here (game_speed.hpp), less the lists left
        // undrawn (draw_skip.hpp); RT64 clears it after each workload. SRW64_RT64_RATE_HINT=0 leaves the guess to RT64 for comparison.
        static const bool rate_hint = [] {
            const char* hint = std::getenv("SRW64_RT64_RATE_HINT");
            return !(hint && std::string(hint) == "0");
        }();
        if (rate_hint && srw64::sched_rate::factor() == 2) app->state->setRefreshRate(uint16_t(srw64::game_speed::picture_rate()));
#ifdef __ANDROID__
        const auto t0 = Timing::clock::now();
        if (timing.last != Timing::clock::time_point{}) {
            const double gap = Timing::ms(timing.last, t0);
            timing.gap += gap;
            timing.gap_max = std::max(timing.gap_max, gap);
        }
        timing.last = t0;
#endif
        apply_images();
        {
            uint64_t used, cached, limit;
            app->textureCache->getReplacementPoolStats(used, cached, limit);
            replacement_pool.used = used; replacement_pool.cached = cached; replacement_pool.limit = limit;
        }
#ifdef __ANDROID__
        trim_for_background();
        const auto t1 = Timing::clock::now();
#endif
        apply_aspect();
        apply_refresh_rate();
        app->state->rsp->reset();
        app->interpreter->loadUCodeGBI(task->t.ucode & 0x3FFFFFF, task->t.ucode_data & 0x3FFFFFF, true);
        // What this frame fills of the picture, from its draws (wide_map::Shape).
        const auto shape=srw64::wide_map::take_shape();
        // A picture wider than 4:3 keeps the original's rectangles centred until a scene
        // places them wider (wide_map.cpp); a rectangle as wide as the screen stretches
        // across the picture (RT64's own rule): fades, dimming, flashes and letterbox bars,
        // never pictures (the game draws those in tiles). 3D widens: the world map, the
        // title's and the prologue's lines, the battle's ground, units and effects. The
        // same as gEXEnable at the head of the display list; RT64 clears it with every
        // workload. Always on, 4:3 too: the game thread wrote this list for the picture
        // as it was then, and a window just made 4:3 must still read its extended commands
        // as such (read as F3DEX2, a 16-byte one splits in two and its offset word can be a
        // G_BRANCH_Z into nothing). F3DEX2 has no opcode 0x64 of its own.
        app->state->enableExtendedGBI(RT64_EXTENDED_OPCODE);
        const uint32_t start=task->t.data_ptr & 0x3FFFFFF;
        bool native_text=false;
#ifdef SRW64_NATIVE_DIALOGUE
        auto native_frame=srw64::dialogue::take_frame(start,task->t.data_size,display_copy,app->core.RDRAM);
        native_text=bool(native_frame);
        srw64::dialogue::queue_frame(app->state->workloadId+1,native_frame);
        const bool name_cover=srw64::names::request().visible;
        srw64::names::queue_cover(app->state->workloadId+1,name_cover);
#endif
        srw64::wide_map::queue_shape(app->state->workloadId+1,shape);
        // The native dialogue submits an edited copy of the display list.
#ifdef __ANDROID__
        const auto t2 = Timing::clock::now();
#endif
        // The display list's commands and modes, counted for the Vita study (gbi_stats.hpp;
        // only with the debug interface and SRW64_GBI_STATS). Before RT64 reads the list:
        // the game thread, told the RSP is done, may already be rewriting the sub-lists
        // it keeps at fixed addresses.
        srw64::gbi_stats::record(native_text ? display_copy.data() : app->core.RDRAM, app->core.RDRAM, start, task->t.data_size);
        srw64::gbi_stats::dump(native_text ? display_copy.data() : app->core.RDRAM, app->core.RDRAM, start, task->t.data_size, app->state->workloadId+1);
        app->processDisplayLists(native_text ? display_copy.data() : app->core.RDRAM, start, 0, true);
#ifdef __ANDROID__
        const auto t3 = Timing::clock::now();
        timing.images += Timing::ms(t0, t1);
        timing.lists += Timing::ms(t2, t3);
        timing.lists_max = std::max(timing.lists_max, Timing::ms(t2, t3));
        if (++timing.count == 60) {
            fprintf(stderr, "SRW64_TIMING lists=60 gap=%.1f/%.1f images=%.1f process=%.1f/%.1f screens=%u screen=%.1f ms (mean/max)\n",
                    timing.gap / 59, timing.gap_max, timing.images / 60, timing.lists / 60, timing.lists_max,
                    timing.screens, timing.screens ? timing.screen / timing.screens : 0.0);
            timing = Timing{.last = timing.last};
        }
#endif
        srw64::wide_map::queue_shape(app->state->workloadId,shape);
#ifdef SRW64_NATIVE_DIALOGUE
        srw64::dialogue::queue_frame(app->state->workloadId,native_frame);
        srw64::names::queue_cover(app->state->workloadId,name_cover);
#endif
        audit_worldmap();
    }
    void send_dummy_workload(uint32_t) override {}
    void update_screen() override {
        // Paused (game_pause.hpp): no new picture comes, and RT64 presents only a changed
        // screen. The last present again, as RT64's own debugger pause does (State::updateScreen),
        // so the UI drawn over it and the screenshot key, both taken at a present, go on.
        if (srw64::game_pause::on() && app->presentQueue) {
            app->presentQueue->waitForPresentId(app->state->presentId);
            app->presentQueue->waitForIdle();
            app->state->advancePresent(app->presentQueue->presents[app->presentQueue->previousWriteCursor()], true);
            app->presentQueue->repeatLastPresent();
            return;
        }
#ifdef __ANDROID__
        const auto t0 = Timing::clock::now();
        app->updateScreen();
        timing.screen += Timing::ms(t0, Timing::clock::now());
        ++timing.screens;
#else
        app->updateScreen();
#endif
    }
    void shutdown() override { srw64::gbi_stats::flush(); if (app) app->end(); }
    uint32_t get_display_framerate() const override { return 60; }
    float get_resolution_scale() const override { return 1.0f; }
private:
    // A picture wider than the original renders that much more of the original's width
    // (RT64 Manual at the picture's ratio, game_frame.hpp); extended origins reach its
    // edges (Expand: all the way). Otherwise the plain 4:3 picture.
    void configure_aspect(float width) {
        using AspectRatio = RT64::UserConfiguration::AspectRatio;
        const bool wide = width > srw64::frame::kWidth;
        app->userConfig.aspectRatio = wide ? AspectRatio::Manual : AspectRatio::Original;
        app->userConfig.aspectTarget = width / srw64::frame::kHeight;
        app->userConfig.extAspectRatio = wide ? AspectRatio::Expand : AspectRatio::Original;
        aspect_width = width;
        srw64::frame::picture_width = width;
    }
    // The picture follows the window, and the settings window turns it on or off while
    // the game runs; RT64 reads the configuration again for each workload.
    // The player's refresh-rate setting as RT64's; follows a change while running.
    bool refresh_rate_fixed = false;
    RT64::UserConfiguration::RefreshRate refresh_rate_setting() const {
        auto rate = srw64::settings::RefreshRate::Original;
#ifdef SRW64_NATIVE_DIALOGUE
        rate = srw64::settings::refresh_rate();
#endif
        // 60 is RT64's Manual target (refreshRateTarget, set once at start).
        return rate == srw64::settings::RefreshRate::Original ? RT64::UserConfiguration::RefreshRate::Original :
               rate == srw64::settings::RefreshRate::Sixty ? RT64::UserConfiguration::RefreshRate::Manual :
                                                              RT64::UserConfiguration::RefreshRate::Display;
    }
    // While the game runs faster (game_speed.hpp) RT64 does not interpolate: 2x already shows
    // 60 pictures a second, 3x and 4x 90 and 120, and the pictures in between take the GPU
    // time the faster steps need (with "display" the 120 Hz Seeker ran 2x at 1x's 30 steps,
    // each display list 26 ms). The setting comes back once the game has run at
    // its own speed for a second, so the enemy phase's turns to the response page do not flap.
    uint64_t hurried_until_vi = 0;
    bool interpolation_paused() {
        const uint64_t vi = srw64_current_vi();
        if (srw64::game_speed::running.load()) hurried_until_vi = vi + 60;
        return vi < hurried_until_vi;
    }
    void apply_refresh_rate() {
        if (refresh_rate_fixed) return;
        const auto wanted = interpolation_paused() ? RT64::UserConfiguration::RefreshRate::Original : refresh_rate_setting();
        if (app->userConfig.refreshRate == wanted) return;
        app->userConfig.refreshRate = wanted;
        app->updateUserConfig(false);
        fprintf(stderr, "SRW64_REFRESH_RATE mode=%d\n", int(wanted));
    }
    void apply_aspect() {
        uint32_t w, h;
        {
            auto& shared = *app->sharedQueueResources;
            std::scoped_lock lock(shared.configurationMutex);
            w = shared.swapChainWidth; h = shared.swapChainHeight;
        }
        const float width = srw64::frame::width(float(w), float(h));
        if (width == aspect_width) return;
        configure_aspect(width);
        app->updateUserConfig(false);
        fprintf(stderr, "SRW64_ASPECT width=%.2f window=%ux%u\n", width, w, h);
    }
    float aspect_width = 0;
    std::vector<uint64_t> map_icon_hashes;
    int applied_map_icons = -1;
#ifdef __ANDROID__
    // Out of sight the system may end the process for its memory (autosave.hpp): once the
    // background save is written, the replacements no picture uses and the pool of spare
    // textures go, before the game is held. Replacements load again as they are drawn.
    bool trimmed_for_background = false;
    void trim_for_background() {
        if (!srw64::autosave::trim_wanted()) { trimmed_for_background = false; return; }
        if (trimmed_for_background) return;
        trimmed_for_background = true;
        auto& cache = *app->textureCache;
        // The drain apply_images() does: nothing in flight uses what goes.
        app->workloadQueue->waitForWorkloadId(app->state->workloadId);
        app->presentQueue->waitForPresentId(app->state->presentId);
        app->workloadQueue->waitForIdle(); app->presentQueue->waitForIdle();
        size_t evicted = 0, pooled = 0;
        uint64_t cached_before = 0, cached_after = 0;
        {
            std::unique_lock lock(cache.textureMapMutex);
            auto& replacements = cache.textureMap.replacementMap;
            cached_before = replacements.cachedTexturePoolSize;
            const auto limit = replacements.maxTexturePoolSize;
            const auto first = cache.textureMap.evictedTextures.size();
            replacements.maxTexturePoolSize = 0;
            replacements.evict(cache.textureMap.evictedTextures);
            replacements.maxTexturePoolSize = limit;
            evicted = cache.textureMap.evictedTextures.size() - first;
            cached_after = replacements.cachedTexturePoolSize;
            // As decrementLock() does at zero, without keeping them in the pool.
            if (cache.lockCounter == 0) {
                for (auto* texture : cache.textureMap.evictedTextures) delete texture;
                cache.textureMap.evictedTextures.clear();
            }
        }
        {
            std::unique_lock lock(cache.texturePoolMutex);
            for (const auto& [key, textures] : cache.texturePool) pooled += textures.size();
            cache.texturePool.clear();
        }
        // The HD layers' pictures, then everything they retired, while nothing in flight reads them.
        srw64::marker::trim_background();
        srw64::sprites::trim_background();
        srw64::portraits::trim_background();
        srw64::backgrounds::trim_background();
        srw64::hdmap::trim_background();
        srw64::gpu::flush_retired();
        srw64::autosave::trimmed();
        fprintf(stderr, "SRW64_BACKGROUND_TRIM replacements=%zu cached=%llu->%llu pooled=%zu\n", evicted,
                (unsigned long long)cached_before, (unsigned long long)cached_after, pooled);
    }
#endif
    void apply_images() {
        auto& mode=srw64::presentation::image_mode;
        bool hd_icons=true;
#ifdef SRW64_NATIVE_DIALOGUE
        hd_icons=srw64::settings::hd_map_unit_icons();
#endif
        if(!mode.enabled() || (mode.current()==int(mode.requested()) && applied_map_icons==int(hd_icons)))return;
        const bool hd=mode.requested();
        // Matches RT64's configuration-change drain. A mutex alone would let
        // a workload mix original UV scales with replacement descriptors.
        app->workloadQueue->waitForWorkloadId(app->state->workloadId);
        app->presentQueue->waitForPresentId(app->state->presentId);
        app->workloadQueue->waitForIdle();app->presentQueue->waitForIdle();
        {
            std::unique_lock lock(app->textureCache->textureMapMutex);
            auto& map=app->textureCache->textureMap;
            map.replacementMapEnabled=hd;
            if(applied_map_icons!=int(hd_icons)) {
                for(const auto hash:map_icon_hashes) {
                    if(hd_icons)map.replacementBlockedHashes.erase(hash);
                    else map.replacementBlockedHashes.insert(hash);
                    // Refresh cached descriptors, including those already seen on this map.
                    if(const auto it=map.hashMap.find(hash);it!=map.hashMap.end())++map.versions[it->second];
                }
                ++map.globalVersion;
            }
        }
        applied_map_icons=hd_icons;
        srw64::unit_icon_facing::replaced=hd && hd_icons && !map_icon_hashes.empty();   // where a mirrored icon starts
        worldmap_verified=0;
        mode.acknowledge(hd);
        nlohmann::json status={{"schema","srw64.image-mode.v1"},{"mode",hd?"hd":"original"},
            {"hd_available",true},
            {"map_unit_icons",hd && hd_icons?"hd":"original"},
            {"map_unit_icons_preference",hd_icons?"hd":"original"},
            {"map_unit_icon_hashes",map_icon_hashes.size()},
            {"model_5600",srw64::marker::replacement_enabled()?"waterdrop":"original"},
            {"vi",srw64_current_vi()},{"workload",app->state->workloadId}};
        const auto pending=capture_directory/"image-mode.pending.json";
        std::ofstream(pending)<<status.dump(2)<<'\n';
        std::filesystem::rename(pending,capture_directory/"image-mode.json");
        std::ofstream(capture_directory/"image-mode-events.jsonl",std::ios::app)<<status.dump()<<'\n';
        fprintf(stderr,"SRW64_IMAGE_MODE %s vi=%llu\n",hd?"hd":"original",(unsigned long long)srw64_current_vi());
    }
    void audit_worldmap() {
        if (worldmap_hashes.empty() || worldmap_verified == worldmap_hashes.size()) return;
        // Once a second: a play session rarely sees all 213 tiles, so this would otherwise
        // take RT64's texture-map lock and walk the table on every display list, battles included.
        if (++worldmap_audit_lists < 30) return;
        worldmap_audit_lists = 0;
        nlohmann::json observed = nlohmann::json::array();
        {
            // Read the exact cache values consumed by RT64's GPU tile builder.
            // Do not call useTexture here: diagnostics must not alter eviction.
            std::unique_lock lock(app->textureCache->textureMapMutex);
            const auto& map = app->textureCache->textureMap;
            if (!map.replacementMapEnabled) return;
            for (size_t i=0; i<worldmap_hashes.size(); ++i) {
                auto found = map.hashMap.find(worldmap_hashes[i]);
                if (found == map.hashMap.end()) continue;
                const auto index = found->second;
                if (!map.textureReplacements[index]) continue;
                const auto original = map.cachedTextureDimensions[index];
                const auto replacement = map.cachedTextureReplacementDimensions[index];
                const auto scale = map.textureScales[index];
                if (original.x != 64 || original.y != 64 || replacement.x != worldmap_tile_size ||
                    replacement.y != worldmap_tile_size || scale.x != worldmap_tile_size/64 || scale.y != scale.x)
                    throw std::runtime_error("HD world map did not reach RT64 at its declared resolution");
                observed.push_back({{"hash",worldmap_spec.at("hashes").at(i)},
                    {"original_size",{original.x,original.y}}, {"replacement_size",{replacement.x,replacement.y}},
                    {"texture_coordinate_scale",{scale.x,scale.y}}});
            }
        }
        if (observed.size() <= worldmap_verified) return;
        worldmap_verified = observed.size();
        nlohmann::json report = {{"schema","srw64.worldmap-texture-runtime.v1"},
            {"evidence_scope","live RT64 texture cache used by the GPU tile builder"},
            {"native_vi",srw64_current_vi()}, {"expected_count",worldmap_hashes.size()},
            {"observed_count",worldmap_verified}, {"textures",observed}};
        std::ofstream(capture_directory/"worldmap-texture-runtime.json") << report.dump(2) << '\n';
        if (worldmap_verified == worldmap_hashes.size())
            fprintf(stderr,"SRW64_WORLDMAP_HD verified=%zu source=64 replacement=%u scale=%u vi=%llu\n",
                worldmap_verified,worldmap_tile_size,worldmap_tile_size/64,(unsigned long long)srw64_current_vi());
    }
    std::unique_ptr<RT64::Application> app;
    nlohmann::json worldmap_spec;
    std::vector<uint64_t> worldmap_hashes;
    unsigned worldmap_audit_lists = 0;
    size_t worldmap_verified=0;
    unsigned worldmap_tile_size=0;
    std::vector<uint8_t> display_copy;
};
#endif  // SRW64_GL_ONLY
}

#ifdef SRW64_GL_RENDERER
namespace {
// The PS Vita's renderer on the desktop (docs/design/psv-port.md, V1): with
// SRW64_RENDERER=gl the game's display lists go through src/gl's interpreter and an OpenGL
// 2.1 context on the window instead of RT64. The host's own layers (dialogue text, pages,
// window frames, HD art) are not drawn yet; the debug interface's screenshots are.
SDL_GLContext gl_context = nullptr;
bool gl_mode() {
#ifdef SRW64_GL_ONLY
    return true;
#else
    // SRW64_RENDERER=gl (development), SRW64_GRAPHICS_API=gl (the player's choice, kept by
    // launch.cpp), or Windows' check at the start (renderer_fallback.hpp). Decided once,
    // before the window: the window, the UI's renderer and the HD layers follow it.
    static const bool value = [] {
        const auto gl = [](const char* name) { const char* v = std::getenv(name); return v && std::string(v) == "gl"; };
        return gl("SRW64_RENDERER") || gl("SRW64_GRAPHICS_API") || srw64::renderer_fallback::gl_chosen();
    }();
    return value;
#endif
}
std::string gl_device;   // GL_RENDERER, for srw64_graphics_info

#ifdef __vita__
// vitaGL's start: on its own thread from the host's beginning (srw64_vita_graphics_begin), so
// that the shader compiler's loading and the pools overlap the dialogue data's; the
// renderer waits for it.
std::thread vita_graphics;
void vita_graphics_init() {
    // vitaGL owns the screen (SDL's window only carries input): 960 x 544, the shader
    // compiler of libshacccg.suprx. Its pools have fixed sizes: given a threshold
    // instead, it takes every byte above it, and the game's threads and the system's
    // own allocations have nothing left (Vita3K fell over at the first frame).
    // The video memory pool is what the console has left, less a margin: a console
    // has 96 MiB of it free, minus the boot screen's buffer still shown, and a pool
    // asked for larger than that is not made at all; vitaGL then fits every texture
    // in the RAM pools and waits a second at each allocation it cannot (the opening
    // text took 4 s a frame).
    srw64::app::boot_step("graphics init");
    SceKernelFreeMemorySizeInfo free_memory{};
    free_memory.size = sizeof free_memory;
    sceKernelGetFreeMemorySize(&free_memory);
    const int cdram_pool = std::max(free_memory.size_cdram - 4 * 1024 * 1024, 16 * 1024 * 1024) & ~(256 * 1024 - 1);
    vglInitWithCustomSizes(0, 960, 544, 12 * 1024 * 1024, cdram_pool, 16 * 1024 * 1024, 0, SCE_GXM_MULTISAMPLE_NONE);
    std::fprintf(stderr, "SRW64_VITA_GL_POOLS cdram=%d MiB of %d MiB free\n", cdram_pool >> 20, free_memory.size_cdram >> 20);
    vglWaitVblankStart(GL_FALSE);
    // VitaSDK's vitaGL draws its own splash screen from a thread until the first frame is
    // presented; the game takes a while to its first picture, and Vita3K falls over under
    // that thread. A black frame now ends it.
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    vglSwapBuffers(GL_FALSE);
    srw64_vita_progress_end();   // vitaGL's frames are on the screen now, not the boot screen
    srw64::app::boot_step("graphics ready");
}
#endif

#ifdef __SWITCH__
// A folder's names, from one listing (the program cache looks up no file that is not there).
std::set<std::string> list_folder(const std::filesystem::path& folder) {
    std::set<std::string> names;
    std::error_code error;
    for (std::filesystem::directory_iterator entry(folder, error), end; !error && entry != end; entry.increment(error))
        names.insert(entry->path().filename().string());
    return names;
}
extern "C" uint64_t srw64_screen_updates_skipped_count();   // switch-runtime events.cpp
// The Switch's performance lines (docs/design/switch-port.md): every 5 s on stderr (console.log,
// nxlink, the debug interface's console.log), what the graphics thread did with its time.
struct SwitchPerf {
    using clock = std::chrono::steady_clock;
    clock::time_point window = clock::now();
    unsigned lists = 0, presents = 0, kept = 0;
    double interpret = 0, draw = 0, dialogue_take = 0, list_max = 0, gl_draw = 0, gl_collect = 0, host_layers = 0;
    double picture = 0, overlays = 0, ui = 0, readback = 0, swap = 0, present_max = 0, swap_max = 0;
    uint64_t skipped_at = 0;
    srw64::n64gl::ProgramStats programs_at{};
    static double ms(clock::time_point from, clock::time_point to) { return std::chrono::duration<double, std::milli>(to - from).count(); }
    void report(size_t programs_held) {
        const auto now = clock::now();
        const double seconds = std::chrono::duration<double>(now - window).count();
        if (seconds < 5) return;
        const uint64_t skipped = srw64_screen_updates_skipped_count();
        const auto programs = srw64::n64gl::program_stats();
        auto& gl = srw64::n64gl::gl_stats();
        const auto per = [](double total, unsigned count) { return count ? total / count : 0.0; };
        std::fprintf(stderr,
            "SRW64_PERF %.1fs lists=%.1f/s list=%.2fms(interp %.2f draw %.2f dlg %.2f max %.1f) "
            "presents=%.1f/s kept=%u skipped=%llu present=%.2fms(picture %.2f overlays %.2f ui %.2f read %.2f swap %.2f; max %.1f swap max %.1f) "
            "programs=%zu linked+%u(%.0fms) loaded+%u(%.0fms) "
            "gl(draw %.0fms collect %.0fms layers %.0fms; uploads %u %.1fMB %.0fms in %u page flushes; copies %u %.0fms; dialogue raster %.0fms patches %u %.1fMB %.0fms; "
            "quads %u %.1fMB %.0fms) %s %s\n",
            seconds, lists / seconds, per(interpret + draw + dialogue_take, lists), per(interpret, lists), per(draw, lists),
            per(dialogue_take, lists), list_max, presents / seconds, kept, (unsigned long long)(skipped - skipped_at),
            per(picture + overlays + ui + readback + swap, presents), per(picture, presents), per(overlays, presents), per(ui, presents),
            per(readback, presents), per(swap, presents), present_max, swap_max, programs_held,
            programs.linked - programs_at.linked, programs.link_ms - programs_at.link_ms,
            programs.loaded - programs_at.loaded, programs.load_ms - programs_at.load_ms,
            gl_draw, gl_collect, host_layers, gl.uploads, gl.upload_bytes / 1048576.0, gl.upload_ms, gl.page_flushes, gl.copies, gl.copy_ms,
            gl.raster_ms, gl.patches, gl.patch_bytes / 1048576.0, gl.patch_ms, gl.quads, gl.quad_bytes / 1048576.0, gl.quad_ms,
            srw64::ui::perf_line().c_str(), ::srw64_switch_perf_system().c_str());
        gl = {};
        *this = SwitchPerf{};
        skipped_at = skipped;
        programs_at = programs;
    }
};
#endif

#ifdef __SWITCH__
// The loading screen's last step over the whole window (srw64_switch_splash), until the game
// shows a picture of its own: from the window's first frame, through the game's first frames
// and the BANPRESTO logo's fade from black. False when there is none.
struct Splash {
    GLuint texture = 0, framebuffer = 0;
    bool draw(int width, int height) {
        if (!framebuffer) {
            const auto& pixels = srw64_switch_splash();
            if (pixels.size() != size_t(1280) * 720) return false;
            glGenTextures(1, &texture);
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1280, 720, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            glGenFramebuffers(1, &framebuffer);
            glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        }
        // Rows top first in the picture, bottom first in GL: flipped by the blit.
        glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        glBlitFramebuffer(0, 0, 1280, 720, 0, height, width, 0, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return true;
    }
    void release() {
        if (framebuffer) { glDeleteFramebuffers(1, &framebuffer); glDeleteTextures(1, &texture); }
        framebuffer = texture = 0;
    }
};
// Whether the window's back buffer holds more than black: read back at 32 x 18 (a blit, then
// 2.3 KB), only while the splash still waits for the game.
bool shows_picture(int width, int height) {
    static GLuint texture = 0, framebuffer = 0;
    if (!framebuffer) {
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 32, 18, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glGenFramebuffers(1, &framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffer);
    glBlitFramebuffer(0, 0, width, height, 0, 0, 32, 18, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    uint8_t pixels[32 * 18 * 4];
    glReadPixels(0, 0, 32, 18, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    int lit = 0;
    for (size_t i = 0; i < sizeof pixels; i += 4) lit += std::max({pixels[i], pixels[i + 1], pixels[i + 2]}) > 40;
    if (lit < 20) return false;   // a few lit cells: a fade's first frames, a stray sprite
    glDeleteFramebuffers(1, &framebuffer); glDeleteTextures(1, &texture);
    framebuffer = texture = 0;
    return true;
}
#endif

class GLRenderer final : public ultramodern::renderer::RendererContext {
public:
    explicit GLRenderer(uint8_t* rdram) : rdram(rdram) {
        // The context was made on the window thread (srw64_create_window); it is this
        // thread's from here on, the graphics thread's, which also presents.
        if (SDL_GL_MakeCurrent(window, gl_context) != 0) graphics_failure(SDL_GetError());
        SDL_GL_SetSwapInterval(0);
        // The picture at three times the original's lines on the consoles. On Windows this host
        // is the fallback for PCs RT64 cannot use (renderer_fallback.hpp), old or without a GPU
        // driver, and draws at two; at one on a renderer that draws on the CPU (Microsoft's WARP,
        // SwiftShader, llvmpipe). A battle on WARP with four cores: 25-27 of the game's 30 frames
        // at three, all 30 at two (1.25 cores) and one (0.9) (docs/design/windows-gl-fallback.md).
        // The host's own layers (text, portraits, pages) keep the window's resolution.
#ifdef _WIN32
        int scale = 2;
#else
        int scale = 3;
#endif
        {
            const std::string device = (const char*)glGetString(GL_RENDERER);
            for (const char* cpu : {"Basic Render Driver", "SwiftShader", "llvmpipe", "softpipe", "WARP"})
                if (device.find(cpu) != std::string::npos) {
                    scale = 1;
                    std::fprintf(stderr, "SRW64_GL_QUALITY software renderer (%s): scale 1\n", cpu);
                    break;
                }
        }
#ifdef SRW64_NATIVE_DIALOGUE
        // The player's choice in the settings window (画面精细度), over the automatic one.
        if (const unsigned chosen = srw64::settings::picture_scale_at_start()) scale = int(chosen);
#endif
        if (const char* value = std::getenv("SRW64_GL_SCALE")) scale = std::clamp(std::atoi(value), 1, 8);
        renderer = std::make_unique<srw64::n64gl::Renderer>(srw64::n64gl::kPictureWidth * scale, srw64::n64gl::kPictureHeight * scale);
        interpreter = std::make_unique<srw64::n64gl::Interpreter>([this](uint64_t key) { return renderer->known(key); });
#ifdef __vita__
        // The shader programs compiled on earlier runs, and where this run's go (prepare_data.cpp
        // makes the folder): every program of the renderer, the host's layers and the UI.
        {
            const std::filesystem::path kept = "ux0:data/Marchwind64/shaders";
            srw64::n64gl::keep_programs(kept, list_folder(kept));
        }
#endif
#ifdef __SWITCH__
        // Every program compiled on earlier runs: kept as binaries when Mesa gives them
        // (program_cache.cpp), and the game's combiner programs linked now, ahead of the frames
        // that need them (Mesa here keeps no shader cache of its own; a first compile stalled
        // the frame that needed it). shaders/combiners.txt lists the keys, one a line.
        {
            const std::filesystem::path kept = "/switch/Marchwind64/shaders";
            std::error_code ignored;
            std::filesystem::create_directories(kept, ignored);
            srw64::n64gl::keep_programs(kept, list_folder(kept));
            std::vector<uint32_t> keys;
            std::ifstream listed(kept / "combiners.txt");
            for (std::string line; std::getline(listed, line);)
                if (!line.empty()) keys.push_back(uint32_t(std::stoul(line, nullptr, 16)));
            const auto start = SwitchPerf::clock::now();
            renderer->prewarm(keys);
            combiner_keys = renderer->program_keys();
            std::fprintf(stderr, "SRW64_SHADERS prewarmed %zu of %zu combiner programs in %.0f ms\n", combiner_keys.size(),
                         keys.size(), SwitchPerf::ms(start, SwitchPerf::clock::now()));
        }
#endif
        // The host's tagged draws: the tag's second word is the draw's id (two letters and a number).
        interpreter->classify([](uint32_t w0, uint32_t w1) { return (w0 >> 16) == 0x0053 ? w1 : 0u; });
        setup_result = ultramodern::renderer::SetupResult::Success;
        chosen_api = ultramodern::renderer::GraphicsApi::Auto;
        fprintf(stderr, "SRW64_GRAPHICS_API gl %s / %s scale=%d\n", (const char*)glGetString(GL_VERSION), (const char*)glGetString(GL_RENDERER), scale);
        gl_device = std::string((const char*)glGetString(GL_VERSION)) + " / " + (const char*)glGetString(GL_RENDERER);
        {   // The compressed formats the driver lists (ASTC there is decoded on the CPU: hd_texture.hpp).
            GLint count = 0;
            glGetIntegerv(GL_NUM_COMPRESSED_TEXTURE_FORMATS, &count);
            std::vector<GLint> formats(size_t(std::max(0, count)));
            if (count > 0) glGetIntegerv(GL_COMPRESSED_TEXTURE_FORMATS, formats.data());
            const auto has = [&](GLint f) { return std::find(formats.begin(), formats.end(), f) != formats.end(); };
            fprintf(stderr, "SRW64_GL_COMPRESSED formats=%d astc4x4=%d astc6x6=%d bptc=%d\n", count, has(0x93B0), has(0x93B4), has(0x8E8C));
        }
#ifdef SRW64_NATIVE_DIALOGUE
        srw64::ui::render_init_gl();
#endif
        // The original pictures: the Vita carries no HD art (docs/design/psv-port.md). Not
        // original_only(), which the HD layers read as "no switch", that is HD where they can.
        // The Switch's NRO carries the HD pack, prepared for its GPU (tools/release/switch/prepare-hd): HD by
        // default, the settings' switch back to the originals; elsewhere the pack the launcher
        // gives RT64 (hd_pack.hpp).
        const std::filesystem::path art = srw64::hd_pack::art_folder();
        std::filesystem::path hd_art = art;
        {
            std::error_code missing;
            const bool hd = !hd_art.empty() && std::filesystem::exists(hd_art / "srw64-portraits-hd.json", missing);
            if (!hd) hd_art.clear();
            // Each HD layer's start, timed (SRW64_BOOT_HD).
            auto layer_start = std::chrono::steady_clock::now();
            const auto timed = [&](const char* name) {
                const auto now = std::chrono::steady_clock::now();
                fprintf(stderr, "SRW64_BOOT_HD %s %.0f ms\n", name, std::chrono::duration<double, std::milli>(now - layer_start).count());
                layer_start = now;
            };
            if (hd) {
                srw64::backgrounds::initialize(capture_directory);
                srw64::portraits::configure(hd_art, capture_directory);
                timed("portraits");
                srw64::backgrounds::configure(hd_art, capture_directory);
                timed("backgrounds");
                // The RT64 texture pack: the interpreter keys tiles as RT64 does, the renderer
                // draws the pack's picture in their place.
                srw64::hd_replace::configure(hd_art);
                timed("rt64");
                // The world map's models and marker, the battle's baked scenery and water
                // (native_marker.cpp), recognised by the interpreter as RT64 recognises them.
                // Beside RT64 (Windows' fallback) too: there the launcher's SRW64_NATIVE_MARKER
                // and SRW64_NATIVE_MODELS name the packs.
                srw64::marker::configure(capture_directory, hd_art.parent_path() / "native-marker", hd_art.parent_path() / "native-models");
                timed("models");
                interpreter->classify_meshes([](const uint8_t* rdram, uint32_t address, uint32_t segment4) {
                    return srw64::marker::classify_gl(rdram, address, segment4);
                });
                interpreter->replacements([](uint64_t key) { return srw64::hd_replace::has(key); });
                renderer->replacement_hook([](uint64_t key, uint8_t wrap_s, uint8_t wrap_t, bool linear, uint16_t& w, uint16_t& h) {
                    return GLuint(srw64::hd_replace::texture(key, wrap_s, wrap_t, linear, w, h));
                });
                fprintf(stderr, "SRW64_HD_ART %s\n", hd_art.string().c_str());
            }
            srw64::presentation::image_mode.configure(hd);
            register_hd_requirement(hd ? hd_art.string().c_str() : nullptr, srw64::presentation::image_mode.requested());
#ifdef __SWITCH__
            preload_battles = hd;
#endif
        }
        // The host's tagged draws (window frames, story and title text) from the modules that
        // tag them, as SRW64Renderer configures them; the sprite layer's HD frames (title, units,
        // battle sprites) from the same art.
        const auto sprites_start = std::chrono::steady_clock::now();
        srw64::hdmap::configure(capture_directory);
        srw64::portraits::install();   // MOD portraits draw without the HD pack too
        srw64::unit_icons::install();  // and MOD map icons
        const auto maps_done = std::chrono::steady_clock::now();
        srw64::sprites::configure(art, capture_directory);
        fprintf(stderr, "SRW64_BOOT_HD maps %.0f ms sprites %.0f ms\n", std::chrono::duration<double, std::milli>(maps_done - sprites_start).count(),
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - maps_done).count());
        renderer->native_hook([](const srw64::n64gl::Command& command, int width, int height) {
            if (srw64::marker::draw_gl(command, width, height)) return;
            srw64::native_gl::draw(command, width, height);
        });
    }
    bool valid() override { return true; }
    bool update_config(const ultramodern::renderer::GraphicsConfig&, const ultramodern::renderer::GraphicsConfig&) override { return false; }
    void enable_instant_present() override {}
    void send_dl(const OSTask* task) override {
        srw64::frame_rate::list_sent();
        const uint32_t start = task->t.data_ptr & 0x3FFFFFF;
        bool native_text = false;
#ifdef __SWITCH__
        const auto t0 = SwitchPerf::clock::now();
#endif
#ifdef SRW64_NATIVE_DIALOGUE
        ++workload;
        auto native_frame = srw64::dialogue::take_frame(start, task->t.data_size, display_copy, rdram);
        native_text = bool(native_frame);
        srw64::dialogue::queue_frame(workload, native_frame);
        srw64::names::queue_cover(workload, srw64::names::request().visible);
        srw64::gbi_stats::record(native_text ? display_copy.data() : rdram, rdram, start, task->t.data_size);
#endif
#ifdef __SWITCH__
        const auto t1 = SwitchPerf::clock::now();
#endif
        frame.clear();
        // The originals or HD as the settings ask (nothing to drain here, unlike RT64's cache).
        {
            auto& mode = srw64::presentation::image_mode;
            if (mode.enabled() && mode.current() != int(mode.requested())) mode.acknowledge(mode.requested());
        }
        // The picture follows the screen's shape, 4:3 to 16:9 (game_frame.hpp), as RT64's does
        // (at 16:9, 426.7 original pixels: 1280 target pixels at the scale of 3, the original
        // 160 in from each side). The game thread sizes the tactical map's view from it
        // (wide_map.cpp), the host's layers place themselves by it (frame::scale).
        {
            int w = 0, h = 0;
            SDL_GL_GetDrawableSize(window, &w, &h);
            const float picture = srw64::frame::width(float(w), float(h));
            srw64::frame::picture_width = picture;
            interpreter->picture_width(picture);
        }
        const auto cost_start = std::chrono::steady_clock::now();
        const auto shape = srw64::wide_map::take_shape();
        interpreter->run(rdram, start, frame, native_text ? display_copy.data() : nullptr, native_text ? task->t.data_size : 0);
#ifdef __SWITCH__
        const auto t2 = SwitchPerf::clock::now();
#endif
        const auto cost_run = std::chrono::steady_clock::now();
#ifdef __SWITCH__
        if (preload_battles && srw64::presentation::image_mode.current() == 1) {
            if (!preload_started) {
                srw64::hd_replace::warm(capture_directory / "battle-textures.txt");
                preload_started = true;
            }
            srw64::hd_replace::prepare(frame);
        }
#endif
        renderer->draw(frame);
        srw64::hd_replace::end_frame();
#ifdef __SWITCH__
        const auto t2a = SwitchPerf::clock::now();
#endif
        renderer->collect();
#ifdef __SWITCH__
        const auto t2b = SwitchPerf::clock::now();
#endif
        const auto cost_drawn = std::chrono::steady_clock::now();
        srw64::native_gl::end_frame();
        {
            // A list that held the screen up says what it met for the first time (frame_cost.hpp).
            const auto cost_end = std::chrono::steady_clock::now();
            const auto span = [](auto from, auto to) { return std::chrono::duration<double, std::milli>(to - from).count(); };
            srw64::frame_cost::end_list(span(cost_start, cost_end), span(cost_start, cost_run), span(cost_run, cost_drawn), span(cost_drawn, cost_end));
        }
#ifdef __SWITCH__
        const auto t3 = SwitchPerf::clock::now();
        perf.gl_draw += SwitchPerf::ms(t2, t2a);
        perf.gl_collect += SwitchPerf::ms(t2a, t2b);
        perf.host_layers += SwitchPerf::ms(t2b, t3);
        perf.dialogue_take += SwitchPerf::ms(t0, t1);
        perf.interpret += SwitchPerf::ms(t1, t2);
        perf.draw += SwitchPerf::ms(t2, t3);
        perf.list_max = std::max(perf.list_max, SwitchPerf::ms(t0, t3));
        ++perf.lists;
        // A combiner program first linked in this frame: the list for the next start.
        if (renderer->programs_held() != combiner_keys.size()) {
            combiner_keys = renderer->program_keys();
            std::string text;
            for (const uint32_t key : combiner_keys) { char line[16]; std::snprintf(line, sizeof line, "%08x\n", key); text += line; }
            std::ofstream("/switch/Marchwind64/shaders/combiners.txt", std::ios::trunc) << text;
        }
        perf.report(renderer->programs_held());
#endif
        // The workload whose overlays go with this colour image when the VI shows it, and how
        // much of the picture it fills (wide_map::Shape).
        image_workloads[frame.color_image] = workload;
        image_shapes[frame.color_image] = shape;
    }
    void send_dummy_workload(uint32_t) override {}
    void update_screen() override {
        int width = 0, height = 0;
        // osViBlack (800B6620) blanks the VI: ultramodern writes an H_START of 0, which RT64
        // presents as black (VI::visible). The game draws behind it, e.g. each battle animation
        // lays out both units with the camera on the attacker before its fade-in.
        const bool vi_black = ultramodern::renderer::get_vi_regs()->VI_H_START_REG == 0;
        SDL_GL_GetDrawableSize(window, &width, &height);
        // A recording reads every present back. At 120 VIs a second that takes longer than a
        // VI: the updates pile up in front of the game's display lists and it stands still.
        // One present for each of the recording's frames is what it keeps anyway, and where a
        // present costs more than such a frame, the game gets as long as the last one took.
        struct RecordedCost {
            std::chrono::steady_clock::time_point begin{};
            std::chrono::steady_clock::time_point *end = nullptr;
            std::chrono::steady_clock::duration *cost = nullptr;
            ~RecordedCost() { if (end) { *end = std::chrono::steady_clock::now(); *cost = *end - begin; } }
        } recorded;
        if (srw64::debug::recording().active()) {
            const int64_t tick = srw64::debug::recording().tick_at(srw64_current_vi());
            const auto now = std::chrono::steady_clock::now();
            if ((tick == recorded_tick || now - recorded_end < recorded_cost) &&
                !srw64::debug::screenshots().wanted() && !player_shot_armed.load()) return;
            recorded_tick = tick;
            recorded.begin = now;
            recorded.end = &recorded_end;
            recorded.cost = &recorded_cost;
        }
        // The game shows a new picture every second or third VI; the rest of the time the
        // screen would be drawn again as it is (as on the PS Vita, where that was 9 ms a VI).
        // The same colour image not drawn since, the same dialogue frame, the shared UI's
        // pages and readout asking for the same draws as the last time (probe_gl) and no
        // capture wanted: the screen keeps the last swap. On the Switch and Windows; elsewhere
        // with SRW64_GL_KEEP=1, to try it (which also prints the counts).
        if (keep_swaps) {
            const uint32_t origin = ultramodern::renderer::get_vi_regs()->VI_ORIGIN_REG & 0x3FFFFFF;
            const uint32_t image = vi_black ? 0 : renderer->image_at(origin);
            const auto found = image_workloads.find(image);
            // The window's size counts too, so a resized window is drawn again at once.
            ScreenKey key{image, renderer->drawn_at(image), found != image_workloads.end() ? found->second : 0, 0, width, height};
            const bool captured = srw64::debug::screenshots().wanted() || srw64::debug::recording().active() ||
                                  player_shot_armed.load();
            // Asking the UI costs a walk of its documents (2-4 ms with the Library open, a
            // Switch, 2026-11-20). While the game shows 30 pictures a second the next one
            // comes within 33 ms and draws the UI with it: the UI is asked only once the
            // picture has stood that long.
            const auto now = std::chrono::steady_clock::now();
            const bool same_picture = key.image == last_screen.image && key.drawn == last_screen.drawn &&
                                      key.workload == last_screen.workload;
            const bool recent = now - last_swap < std::chrono::milliseconds(30);
            key.ui = last_screen.ui;
#ifdef SRW64_NATIVE_DIALOGUE
            if (!(same_picture && recent && !captured))
                key.ui = srw64::ui::probe_gl(width, height, key.workload && srw64::names::frame_cover(key.workload));
#endif
            if (key == last_screen && !captured) {
#ifdef __SWITCH__
                ++perf.kept;
                perf.report(renderer->programs_held());
#else
                ++kept_swaps;
#endif
                return;
            }
            last_screen = key;
            last_swap = now;
#ifndef __SWITCH__
            // The trial's count, where there are no performance lines.
            if (++drawn_swaps + kept_swaps >= 300 && report_swaps) {
                std::fprintf(stderr, "SRW64_GL_KEEP kept=%u drawn=%u ui=%016llx\n", kept_swaps, drawn_swaps, (unsigned long long)key.ui);
                kept_swaps = drawn_swaps = 0;
            }
#endif
        }
#ifdef __SWITCH__
        const auto p0 = SwitchPerf::clock::now();
#endif
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, width, height);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        // The picture (4:3 to 16:9) as large as the window allows, centred.
        const float picture = renderer->picture();
        const int picture_width = std::min(width, int(std::lround(height * picture / srw64::n64gl::kPictureHeight)));
        const int picture_height = int(std::lround(picture_width * srw64::n64gl::kPictureHeight / picture));
        const int picture_x = (width - picture_width) / 2, picture_y = (height - picture_height) / 2;
        const uint32_t origin = ultramodern::renderer::get_vi_regs()->VI_ORIGIN_REG & 0x3FFFFFF;
        if (!vi_black) renderer->present(origin, picture_x, picture_y, picture_width, picture_height);
#ifdef __SWITCH__
        // Until the game's picture is more than black, the splash instead of it.
        if (!splash_done && (splash_done = shows_picture(width, height))) { splash.release(); srw64_switch_drop_splash(); }
        if (!splash_done) {
            if (!splash.draw(width, height)) splash_done = true;
            else { SDL_GL_SwapWindow(window); return; }
        }
#endif
        // Black beside what the frame fills: a scene not yet drawn wider keeps the original's
        // 4:3, a narrow tactical map its view (mask_sides on RT64).
        if (picture > srw64::n64gl::kPictureWidth) {
            const auto found = image_shapes.find(renderer->image_at(origin));
            const auto shape = found == image_shapes.end() ? srw64::wide_map::Shape{} : found->second;
            if (shape.fill != srw64::wide_map::Shape::Fill::whole) {
                float band_left = (picture - srw64::n64gl::kPictureWidth) / 2, band_right = (picture + srw64::n64gl::kPictureWidth) / 2;
                if (shape.fill == srw64::wide_map::Shape::Fill::view) { band_left = shape.left; band_right = shape.right; }
                const float per = picture_width / picture;
                const int left = std::max(0, int(std::lround(picture_x + band_left * per)));
                const int right = std::min(width, int(std::lround(picture_x + band_right * per)));
                glEnable(GL_SCISSOR_TEST);
                glClearColor(0, 0, 0, 1);
                if (left > 0) { glScissor(0, 0, left, height); glClear(GL_COLOR_BUFFER_BIT); }
                if (right < width) { glScissor(right, 0, width - right, height); glClear(GL_COLOR_BUFFER_BIT); }
                glDisable(GL_SCISSOR_TEST);
            }
        }
#ifdef __SWITCH__
        const auto p1 = SwitchPerf::clock::now();
        SwitchPerf::clock::time_point p2 = p1;
#endif
#ifdef SRW64_NATIVE_DIALOGUE
        const auto shown = image_workloads.find(renderer->image_at(origin));
        const uint64_t shown_workload = shown != image_workloads.end() ? shown->second : 0;
        if (shown_workload) srw64::dialogue::gl_draw(shown_workload, uint32_t(width), uint32_t(height));
#ifdef __SWITCH__
        p2 = SwitchPerf::clock::now();
#endif
        // The name page's cover, then the shared UI's pages over everything (capture_frame's order).
        const bool name_cover = shown_workload && srw64::names::frame_cover(shown_workload);
        if (name_cover) {
            glClearColor(.028f, .045f, .07f, 1.f);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        if (srw64::ui::draw_gl(width, height, name_cover)) srw64::ui::presented();
        if (shown_workload) srw64::names::cover_presented(shown_workload, name_cover);
#endif
#ifdef __SWITCH__
        const auto p3 = SwitchPerf::clock::now();
#endif
        const uint64_t frame_number = ++presented_frames;
        srw64::frame_rate::present_sent();
        srw64::stall::present_done();
        // The window as shown, read back for the debug interface's screenshot and recording
        // and the player's F12, as capture_frame does on RT64.
        const auto shot = srw64::debug::screenshots().take();
        const bool recording = srw64::debug::recording().active();
        const bool player_shot = player_shot_armed.exchange(false);
        if (shot || recording || player_shot) {
            std::vector<uint8_t> pixels(size_t(width) * height * 4);
            glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            auto upright = [width, height](const std::vector<uint8_t>& pixels) {
                std::vector<uint8_t> rows(pixels.size());
                for (int y = 0; y < height; ++y)
                    std::memcpy(rows.data() + size_t(y) * width * 4, pixels.data() + size_t(height - 1 - y) * width * 4, size_t(width) * 4);
                for (size_t i = 3; i < rows.size(); i += 4) rows[i] = 255;
                return rows;
            };
            if (recording || player_shot) {
                const auto rows = upright(pixels);
                if (recording) srw64::debug::recording().add(rows.data(), uint32_t(width), uint32_t(height));
                if (player_shot) save_player_screenshot(rows.data(), uint32_t(width), uint32_t(height));
            }
            if (shot) {
                const auto vi = srw64_current_vi();
                run_in_background([shot = *shot, pixels = std::move(pixels), upright, width, height, frame_number, vi] {
                    const auto rows = upright(pixels);
                    const bool written = stbi_write_png(shot.path.string().c_str(), width, height, 4, rows.data(), width * 4);
                    srw64::debug::screenshots().finish(shot.id, written
                        ? nlohmann::json({{"path", shot.path.string()}, {"present", frame_number}, {"vi", vi},
                                          {"width", width}, {"height", height}, {"renderer", "gl"}})
                        : nlohmann::json({{"error", "cannot write " + shot.path.string()}}));
                });
            }
        }
#ifdef __SWITCH__
        const auto p4 = SwitchPerf::clock::now();
#endif
        SDL_GL_SwapWindow(window);
#ifdef __SWITCH__
        const auto p5 = SwitchPerf::clock::now();
        if (SwitchPerf::ms(p0, p5) >= 40.0) {
            std::fprintf(stderr, "SRW64_PRESENT_SLOW frame=%llu vi=%llu workload=%llu start_us=%lld total=%.1f "
                         "picture=%.1f dialogue=%.1f ui=%.1f capture=%.1f swap=%.1f ms\n",
                         (unsigned long long)frame_number, (unsigned long long)srw64_current_vi(),
                         (unsigned long long)last_screen.workload,
                         (long long)std::chrono::duration_cast<std::chrono::microseconds>(p0.time_since_epoch()).count(),
                         SwitchPerf::ms(p0, p5), SwitchPerf::ms(p0, p1), SwitchPerf::ms(p1, p2),
                         SwitchPerf::ms(p2, p3), SwitchPerf::ms(p3, p4), SwitchPerf::ms(p4, p5));
        }
        perf.picture += SwitchPerf::ms(p0, p1);
        perf.overlays += SwitchPerf::ms(p1, p2);
        perf.ui += SwitchPerf::ms(p2, p3);
        perf.readback += SwitchPerf::ms(p3, p4);
        perf.swap += SwitchPerf::ms(p4, p5);
        perf.present_max = std::max(perf.present_max, SwitchPerf::ms(p0, p5));
        perf.swap_max = std::max(perf.swap_max, SwitchPerf::ms(p4, p5));
        ++perf.presents;
        perf.report(renderer->programs_held());
#endif
    }
    void shutdown() override {
        srw64::gbi_stats::flush();
#ifdef SRW64_NATIVE_DIALOGUE
        srw64::ui::render_shutdown_gl();
        srw64::dialogue::gl_shutdown();
#endif
#ifdef __SWITCH__
        srw64::hd_replace::stop();
#endif
        srw64::battle_preload::shutdown();
        srw64::native_gl::shutdown();
        srw64::sprites::shutdown();
        srw64::hdmap::shutdown();
        renderer.reset();
        interpreter.reset();
        // The context goes back before this thread ends (ultramodern's graphics thread calls
        // this last). A context still current on a thread that is gone is never destroyed: on
        // the Switch its window surface kept the display layer's buffers and the GPU channel,
        // so nvdrv never gave back its transfer memory and the exit's eglTerminate waited
        // forever in libnx's _nvCleanup (tmemWaitForPermission). Single-threaded homebrew
        // release it on the thread that tears down, which is why they exit.
        glFinish();
        SDL_GL_MakeCurrent(window, nullptr);
#ifdef __SWITCH__
        std::fprintf(stderr, "SRW64_SWITCH_TEARDOWN the graphics thread released its context\n");
#endif
    }
    uint32_t get_display_framerate() const override { return 60; }
    float get_resolution_scale() const override { return 1.0f; }
private:
    uint8_t* rdram;
#ifdef __SWITCH__
    bool preload_battles = false, preload_started = false;
#endif
    std::unique_ptr<srw64::n64gl::Renderer> renderer;
#ifdef __SWITCH__
    // The loading screen's last step (switch_platform.cpp), on the window from its first swap
    // until the game draws a picture of its own (the BANPRESTO logo): the game's first second
    // or two is black frames.
    Splash splash;
    bool splash_done = false;   // the game has shown a picture of its own
#endif
    std::unique_ptr<srw64::n64gl::Interpreter> interpreter;
    srw64::n64gl::Frame frame;
    std::vector<uint8_t> display_copy;
    uint64_t workload = 0;
    std::map<uint32_t, uint64_t> image_workloads;
    std::map<uint32_t, srw64::wide_map::Shape> image_shapes;
    // What the last swap showed (update_screen): the colour image, the frame that drew it,
    // the dialogue frame over it, what the shared UI drew (its pages and the readout) and the
    // window's size.
    struct ScreenKey {
        uint32_t image = 0, drawn = 0;
        uint64_t workload = 0, ui = 0;
        int width = 0, height = 0;
        bool operator==(const ScreenKey&) const = default;
    };
    ScreenKey last_screen{};
    std::chrono::steady_clock::time_point last_swap{};
    int64_t recorded_tick = -1;   // the recording's frame presented last
    std::chrono::steady_clock::time_point recorded_end{};    // when that present was done
    std::chrono::steady_clock::duration recorded_cost{};     // and how long it took
#if defined(__SWITCH__) || defined(_WIN32)
    // On Windows a 120 Hz VI asked for four swaps a picture, each a full redraw: three of
    // them the same, the most of a battle's cost on a CPU renderer.
    const bool keep_swaps = true;
#else
    const bool keep_swaps = std::getenv("SRW64_GL_KEEP") != nullptr;
#endif
#ifndef __SWITCH__
    const bool report_swaps = std::getenv("SRW64_GL_KEEP") != nullptr;
    unsigned kept_swaps = 0, drawn_swaps = 0;
#endif
#ifdef __SWITCH__
    SwitchPerf perf;
    std::vector<uint32_t> combiner_keys;
#endif
};
}  // namespace
#ifdef __vita__
void srw64_vita_graphics_begin() { vita_graphics = std::thread(vita_graphics_init); }
#endif
#ifndef SRW64_GL_ONLY
// renderer_mode.hpp: the HD layers prepare their pictures for the renderer chosen here.
bool srw64::renderer_mode::gl() { return gl_mode(); }
#endif
#endif

std::unique_ptr<ultramodern::renderer::RendererContext> srw64_create_renderer(
    uint8_t* rdram, ultramodern::renderer::WindowHandle handle) {
#ifdef SRW64_GL_RENDERER
    if (gl_mode()) {
#ifdef SRW64_NATIVE_DIALOGUE
        srw64::settings::set_renderer_features({false, false, false, true});   // the settings window says so
#endif
        return std::make_unique<GLRenderer>(rdram);
    }
#endif
#ifdef SRW64_GL_ONLY
    (void)handle;
    return nullptr;
#else
    return std::make_unique<SRW64Renderer>(rdram, handle);
#endif
}

ultramodern::renderer::WindowHandle srw64_create_window(void*) {
#ifdef __ANDROID__
    // The back key and gesture are B (the on-screen controller, frontend.cpp), not the
    // system's "leave the activity", which would end the game without its save.
    SDL_SetHint("SDL_ANDROID_TRAP_BACK_BUTTON", "1");
#endif
#ifdef _WIN32
    // A scaled screen (4K at 150 % or 200 %) gets the picture and the pages at its own pixels,
    // not drawn at the scaled size and stretched by Windows: per-monitor DPI awareness, the
    // window in points as on a Mac (SDL_GetWindowSizeInPixels for the drawable, frontend.cpp).
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_SCALING, "1");
#endif
    gpu_names = srw64::gpu_report::log();
#ifdef __SWITCH__
    srw64_switch_boot_end();   // the screen is the window's from here
#endif
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMECONTROLLER | (srw64_audio_enabled() ? SDL_INIT_AUDIO : 0)) != 0) {
        fprintf(stderr, "SRW64_SDL_INIT_FAILED %s\n", SDL_GetError());
        std::abort();
    }
#ifdef __SWITCH__
    // The Switch's controllers by their labels, not by position (SDL's own mapping puts A on
    // the bottom button, Nintendo's B): A confirms and B goes back as in every Switch game,
    // and the hints show the letters (pad_family stays 0, lettered A B X Y).
    SDL_GameControllerAddMapping("000038f853776974636820436f6e7400,Switch Controller,"
        "a:b0,b:b1,x:b2,y:b3,back:b11,start:b10,leftshoulder:b6,rightshoulder:b7,lefttrigger:b8,righttrigger:b9,"
        "leftstick:b4,rightstick:b5,dpup:b13,dpdown:b15,dpleft:b12,dpright:b14,leftx:a0,lefty:a1,rightx:a2,righty:a3,");
#endif
    // UI and dialogue need display pixels regardless of the game's internal render scale.
#ifdef __APPLE__
    constexpr Uint32 surface = SDL_WINDOW_METAL;
#elif defined(_WIN32)
    // Plume makes both the D3D12 and the Vulkan swapchain from the HWND. SDL_WINDOW_VULKAN
    // would load Vulkan first and fail the window on a PC without a working Vulkan driver
    // ("doesn't implement the VK_KHR_surface extension"), before RT64 tries D3D12.
    constexpr Uint32 surface = 0;
#else
    constexpr Uint32 surface = SDL_WINDOW_VULKAN;
#endif
    // A handheld fills its screen, Game Mode or Desktop Mode; a desktop opens a window (View
    // menu, F11 or the settings page for full screen, frontend.cpp), or full screen when the
    // player chose "start in full screen" (presentation.json fullscreen_on_launch, read here
    // because settings::window_init only loads the file once the window exists).
    const bool deck = srw64::on_steam_deck();
    if (deck) srw64::input::pad_family = 1;  // Deck icons before the controller has reported
    // Android: the activity hides the system bars itself (SRW64Activity).
#ifdef __SWITCH__
    const bool fills_screen = true;   // the screen's 1280 x 720, or the TV's when docked
#else
    // Big Picture is RecompLauncher's view for a controller and the couch (launcher_env.hpp).
    const bool fills_screen = deck || srw64::launcher_env::big_picture() || saved_fullscreen_on_launch();
#endif
    Uint32 surface_flags = surface;
#ifdef SRW64_GL_RENDERER
    if (gl_mode()) {
#if defined(__SWITCH__) || defined(_WIN32)
        // OpenGL ES 2 on the Switch's Mesa (src/gl/gl_api.hpp); it gives ES 3.2. On Windows
        // through EGL, ANGLE's libEGL.dll beside the game, not WGL's opengl32.dll.
#ifdef _WIN32
        SDL_SetHint(SDL_HINT_OPENGL_ES_DRIVER, "1");
#endif
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#else
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
#endif
        surface_flags = SDL_WINDOW_OPENGL;
    }
#endif
    // A Steam Deck's 1280 x 800 is the reference (game_frame.hpp); the Deck fills its screen.
    window = SDL_CreateWindow("Marchwind64", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                              1280, 800, surface_flags | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI |
                              (fills_screen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) |
                              (std::getenv("SRW64_BACKGROUND") && std::string(std::getenv("SRW64_BACKGROUND")) == "1" ? SDL_WINDOW_HIDDEN : 0));
    if (!window) {
        const std::string error = SDL_GetError();
        fprintf(stderr, "SRW64_WINDOW_FAILED %s\n", error.c_str());
        graphics_failure(error);
    }
    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
#ifndef __SWITCH__   // the Switch's SDL has no window-manager info, nor needs it (the window is returned)
    if (!SDL_GetWindowWMInfo(window, &info)) std::abort();
#endif
#ifdef __SWITCH__
    // The GL context before the UI's start (its fonts and pages take a while), and the loading
    // screen in it at once: the window was black from here to the game's first frame.
    gl_context = SDL_GL_CreateContext(window);
    if (!gl_context) graphics_failure(SDL_GetError());
    {
        int w = 0, h = 0;
        SDL_GL_GetDrawableSize(window, &w, &h);
        Splash first;
        if (first.draw(w, h)) { SDL_GL_SwapWindow(window); first.release(); }
    }
#endif
#ifdef SRW64_NATIVE_DIALOGUE
    srw64::ui::window_init(window,capture_directory);
    srw64::settings::window_init(window,capture_directory);
#endif
#ifdef SRW64_GL_RENDERER
    if (gl_mode()) {
        // Made here, on the window thread, and handed to the graphics thread (GLRenderer).
#ifndef __SWITCH__
        gl_context = SDL_GL_CreateContext(window);
        if (!gl_context) graphics_failure(SDL_GetError());
#endif
        SDL_GL_MakeCurrent(window, nullptr);
#if defined(__APPLE__)
        return {info.info.cocoa.window, nullptr};
#elif defined(_WIN32)
        return {info.info.win.window, GetCurrentThreadId()};
#else
        return window;
#endif
    }
#endif
#if defined(__APPLE__) && !defined(SRW64_GL_ONLY)
    view = SDL_Metal_CreateView(window);
    if (!view) std::abort();
    static_cast<CA::MetalLayer*>(SDL_Metal_GetLayer(view))->setFramebufferOnly(false);
    return {info.info.cocoa.window, SDL_Metal_GetLayer(view)};
#elif defined(__APPLE__)
    return {info.info.cocoa.window, nullptr};
#elif defined(_WIN32)
    return {info.info.win.window, GetCurrentThreadId()};
#else
    return window;
#endif
}

void srw64_after_gpu(plume::RenderCommandList* list, std::function<void(bool completed)> callback) {
#if defined(__APPLE__) && !defined(SRW64_GL_ONLY)
    if (metal_backend) {
        static_cast<plume::MetalCommandList*>(list)->mtl->addCompletedHandler([callback = std::move(callback)](MTL::CommandBuffer* command) {
            callback(command->status() == MTL::CommandBufferStatusCompleted);
        });
        return;
    }
#endif
    (void)list;
    after_present.push_back(std::move(callback));
}

void srw64_update_window(void*) {
#ifdef __SWITCH__
    // The runtime calls this every millisecond. On the Switch the shared UI's update took
    // 0.15-0.4 ms a time, 13-36% of a core, and held the UI lock the render thread's draw
    // waits for (200-600 ms of every 5 s); 125 times a second keeps input and pages prompt.
    {
        using clock = std::chrono::steady_clock;
        static clock::time_point next{};
        const auto now = clock::now();
        if (now < next) {
            std::this_thread::sleep_for(next - now);
            return;
        }
        next = now + std::chrono::milliseconds(8);
    }
#endif
    srw64::qa::update_window(window, capture_directory, srw64_current_vi());
#ifndef SRW64_NATIVE_DIALOGUE
    if (player_shot_requested.exchange(false)) player_shot_armed = true;
#endif
#ifdef SRW64_NATIVE_DIALOGUE
    srw64::settings::update();
    srw64::settings::control(window,capture_directory);
    srw64::ui::update();
    srw64::library::prepare();
    srw64::settings_window::control(capture_directory);
    srw64::debug::service_main();
    srw64::web_link::service();
    // A native page owns the keyboard: no F6/F8 and no Esc-to-quit meanwhile.
    const bool editing_name=srw64::battle_page::owns_input() || srw64::intermission_page::owns_input() || srw64::upgrade_page::owns_input() || srw64::parts_page::owns_input() || srw64::ability_page::owns_input() || srw64::swap_page::owns_input() || srw64::save_page::owns_input() || srw64::title_page::owns_input() || srw64::names::owns_input() || srw64::link_page::owns_input();
#else
    const bool editing_name=false;
#endif
    // The application's name; a settings file that could not be saved says so after it.
    static bool title_error{};
    static std::string title_label;
#ifdef SRW64_NATIVE_DIALOGUE
    const bool failed=srw64::settings::failed();
    const auto error_label=failed?srw64::localization::catalog().ui("settings_error"):std::string();
#else
    const bool failed=false;
    const std::string error_label;
#endif
    if(failed!=title_error || error_label!=title_label) {
        title_error=failed;title_label=error_label;
        SDL_SetWindowTitle(window,(std::string("Marchwind64")+(failed?" | "+error_label:"")).c_str());
    }
    // The bindings, copied again only when the Controls page changes them (the screenshot
    // key below, the held inputs after the events).
    static srw64::input::Bindings bindings = srw64::input::live_bindings().get();
    static uint64_t bindings_revision = srw64::input::live_bindings().revision();
    if (const auto revision = srw64::input::live_bindings().revision(); revision != bindings_revision) {
        bindings = srw64::input::live_bindings().get();
        bindings_revision = revision;
    }
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        // One controller at a time: the first one connected, replaced when it leaves.
        if(event.type==SDL_CONTROLLERDEVICEADDED) {
            if(!pad && (pad=SDL_GameControllerOpen(event.cdevice.which))) {
                // Hint icons follow the controller. Steam Input shows games a virtual controller,
                // which SDL reports as an Xbox one unless Steam says it is a PlayStation or
                // Nintendo pad; on the Deck, anything else is the Deck's own controls. The
                // bindings are by position, so every family plays the same defaults.
                const auto type=SDL_GameControllerGetType(pad);
                const char* name=SDL_GameControllerName(pad);
                srw64::input::pad_family=
                    type==SDL_CONTROLLER_TYPE_PS3 || type==SDL_CONTROLLER_TYPE_PS4 || type==SDL_CONTROLLER_TYPE_PS5?2:
                    type==SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO?3:
                    srw64::on_steam_deck() || (name && std::string(name).find("Steam Deck")!=std::string::npos)?1:0;
                fprintf(stderr,"SRW64_PAD name=\"%s\" type=%d family=%d\n",name?name:"",int(type),int(srw64::input::pad_family.load()));
            }
            continue;
        }
        if(event.type==SDL_CONTROLLERDEVICEREMOVED) {
            if(pad && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad))==event.cdevice.which){SDL_GameControllerClose(pad);pad=nullptr;}
            continue;
        }
        if(event.type==SDL_KEYDOWN && (event.key.keysym.mod & KMOD_ALT) &&
           (event.key.keysym.scancode==SDL_SCANCODE_RETURN || event.key.keysym.scancode==SDL_SCANCODE_KP_ENTER))
            alt_enter_key=event.key.keysym.scancode;
        // Screenshots on every screen, the settings window and our pages included, by the
        // keys bound to them (F12 and Print Screen unless rebound). A key event, not the held
        // state below: Windows hands Print Screen over as a press and release at once. Not
        // while the Controls page waits for a key, nor a key that types while text is entered.
        if(event.type==SDL_KEYDOWN && !event.key.repeat && !(event.key.keysym.mod & (KMOD_GUI|KMOD_ALT|KMOD_CTRL|KMOD_SHIFT))
#ifdef SRW64_NATIVE_DIALOGUE
           && !srw64::ui::capturing_input()
#endif
           ) {
            const auto key=event.key.keysym.scancode;
            const auto* action=srw64::input::action_of_key(bindings,int(key));
            const bool function_key=(key>=SDL_SCANCODE_F1 && key<=SDL_SCANCODE_F12) || (key>=SDL_SCANCODE_F13 && key<=SDL_SCANCODE_F24) || key==SDL_SCANCODE_PRINTSCREEN;
            if(action && *action==srw64::input::Action::Screenshot && (function_key || !SDL_IsTextInputActive())) {
                player_shot_requested=true;
                continue;
            }
        }
#ifdef SRW64_NATIVE_DIALOGUE
        // A key or a controller button takes the map cursor back from the mouse (mouse.hpp).
        if((event.type==SDL_KEYDOWN && !event.key.repeat) || event.type==SDL_CONTROLLERBUTTONDOWN ||
           (event.type==SDL_CONTROLLERAXISMOTION && std::abs(int(event.caxis.value))>16000))
            srw64::mouse::other_input();
        if(event.type==SDL_WINDOWEVENT)srw64::mouse::event(event,window);   // focus and leaving, whoever takes it
        if(event.type!=SDL_QUIT && srw64::ui::event(event)){srw64::mouse::ui_took(event,window);continue;}
        if(srw64::settings::owns_input() && event.type!=SDL_QUIT && !(event.type==SDL_WINDOWEVENT && event.window.event==SDL_WINDOWEVENT_CLOSE))continue;
        // What the shared UI left of the mouse goes to the original's screens.
        if(srw64::mouse::event(event,window))continue;
#endif
        if(!editing_name && event.type==SDL_KEYDOWN && event.key.keysym.sym==SDLK_F6 && !event.key.repeat &&
           SDL_GetKeyboardFocus()==window && !(event.key.keysym.mod & (KMOD_GUI|KMOD_ALT|KMOD_CTRL)))
            srw64::presentation::image_mode.toggle();
        if(!editing_name && event.type==SDL_KEYDOWN && event.key.keysym.sym==SDLK_F8 && !event.key.repeat &&
           SDL_GetKeyboardFocus()==window && !(event.key.keysym.mod & (KMOD_GUI|KMOD_ALT|KMOD_CTRL)))
            srw64::mini_stage::hotkey();
#ifdef SRW64_NATIVE_DIALOGUE
        // F5 reads the dialogue text files again (docs/guide/dialogue-text.md).
        if(!editing_name && event.type==SDL_KEYDOWN && event.key.keysym.sym==SDLK_F5 && !event.key.repeat &&
           SDL_GetKeyboardFocus()==window && !(event.key.keysym.mod & (KMOD_GUI|KMOD_ALT|KMOD_CTRL)))
            srw64::dialogue::request_reload();
#endif
        const bool escape = !editing_name && event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE && SDL_GetKeyboardFocus() == window;
#ifdef SRW64_NATIVE_DIALOGUE
        // Esc on the game picture is the cancel button where the screen has something to
        // cancel, and asks whether to quit only on the title (mouse.hpp escape_buttons;
        // 2026-12-07 players reached for it to back out of the original's menus and lost the
        // game, 2026-12-08 the user: Esc as cancel). Our pages took it above.
        if (escape) {
            if (!event.key.repeat) srw64::mouse::escape();
            continue;
        }
#endif
        if (event.type == SDL_QUIT || (event.type==SDL_WINDOWEVENT && event.window.event==SDL_WINDOWEVENT_CLOSE && event.window.windowID==SDL_GetWindowID(window)) || escape) {
#ifdef __SWITCH__
            if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_CLOSE)
                switch_window_close_requested = true;
#endif
            fprintf(stderr, "SRW64_WINDOW_QUIT event=%u vi=%llu\n", event.type, (unsigned long long)srw64_current_vi());
            ultramodern::quit();
        }
    }
    // Presses from the debug interface take the same paths as the SDL events
    // above. F7 goes through the same SDL composition and repeat gates.
    for (const auto key : srw64::debug::keyboard().take_presses()) {
        if (key == srw64::debug::F12) { player_shot_requested = true; continue; }
#ifdef SRW64_NATIVE_DIALOGUE
        {
            SDL_Event e{};e.type=SDL_KEYDOWN;
            e.key.keysym.sym=SDL_GetKeyFromName(std::string(srw64::debug::key_names[key]).c_str());
            // With the physical key too: the bindings (input_bindings.hpp) go by scancode.
            e.key.keysym.scancode=virtual_scancode(key);
            const bool consumed=srw64::ui::event(e);e.type=SDL_KEYUP;srw64::ui::event(e);
            if(consumed)continue;
        }
        if (srw64::settings::owns_input()) continue;
#endif
        if (editing_name) continue;
        if (key == srw64::debug::F6) srw64::presentation::image_mode.toggle();
        else if (key == srw64::debug::F8) srw64::mini_stage::hotkey();
#ifdef SRW64_NATIVE_DIALOGUE
        else if (key == srw64::debug::F5) srw64::dialogue::request_reload();
#endif
        else if (key == srw64::debug::Escape) {
#ifdef SRW64_NATIVE_DIALOGUE
            srw64::mouse::escape();   // as the player's Esc; `quit` ends the game
#else
            fprintf(stderr, "SRW64_WINDOW_QUIT event=debug vi=%llu\n", (unsigned long long)srw64_current_vi());
            ultramodern::quit();
#endif
        }
    }
    const uint32_t virtual_keys = srw64::debug::keyboard().held();
    uint32_t state = 0;
#ifdef SRW64_NATIVE_DIALOGUE
    int key_count=0;const auto* modal_keys=SDL_GetKeyboardState(&key_count);
    bool keys_released=true;
    for(int i=0;i<key_count;++i)if(modal_keys[i]){keys_released=false;break;}
    if(virtual_keys)keys_released=false;
    srw64::settings::release_input_when(keys_released);
#endif
    if (!editing_name) {
        const Uint8* keys = SDL_GetKeyboardState(nullptr);
        if (alt_enter_key != SDL_SCANCODE_UNKNOWN && !keys[alt_enter_key]) alt_enter_key = SDL_SCANCODE_UNKNOWN;
        // Physical positions stay stable across keyboard layouts. Do not pass
        // macOS application shortcuts through as game input. Physical keys need
        // window focus; keys held through the debug interface do not, since it
        // drives the game while another application is in front.
        const bool physical = SDL_GetKeyboardFocus() == window && !(SDL_GetModState() & (KMOD_GUI | KMOD_ALT | KMOD_CTRL));
        // The keys are the player's bindings (input_bindings.hpp). Keys the debug interface
        // holds keep the classic layout whatever is bound, as the native pages take them.
        if (physical)
            state |= srw64::input::key_mask(bindings, [&](int key) { return key >= 0 && key < SDL_NUM_SCANCODES && keys[key] && key != alt_enter_key; });
        static const auto classic = srw64::input::classic_keys();
        state |= srw64::input::key_mask(classic, [&](int key) {
            for (unsigned k = 0; k < srw64::debug::KeyCount; ++k)
                if ((virtual_keys & srw64::debug::bit(srw64::debug::Key(k))) && virtual_scancode(srw64::debug::Key(k)) == key) return true;
            return false;
        });
    }
    // Controller: the same N64 mask as the keyboard table above. Native pages
    // that own the pad read it through srw64_pad_state(); the game never sees
    // it then, because each page's input() filter swallows the buttons.
    uint32_t buttons = 0;
    // The player's controller bindings (input_bindings.hpp). The defaults keep the host's
    // own buttons (docs/design/steam-deck-controls.md): View opens the settings window
    // (Steam Deck: no keyboard needed), the triggers serve dialogue and the map's enemy
    // cycling, and Z is Y alone, so L2 + Menu cannot make the original's quit-the-stage Z + START.
    if (pad)
        buttons = srw64::input::pad_mask(bindings,
            [&](uint8_t b) { return SDL_GameControllerGetButton(pad, SDL_GameControllerButton(b)) != 0; },
            [&](uint8_t a) { return int(SDL_GameControllerGetAxis(pad, SDL_GameControllerAxis(a))); });
    buttons |= srw64::debug::pad().load(std::memory_order_relaxed);
#ifdef SRW64_NATIVE_DIALOGUE
    // The on-screen controller on a phone (touch_pad.hpp), as a controller.
    buttons |= srw64::ui::touch_buttons();
#endif
    // A controller button bound to the screenshot, on its press (the keys go by their events above).
    static bool shot_held = false;
    const bool shot_now = (buttons & srw64::input::pad_screenshot) != 0;
#ifdef SRW64_NATIVE_DIALOGUE
    if (shot_now && !shot_held && !srw64::ui::capturing_input()) player_shot_requested = true;
#else
    if (shot_now && !shot_held) player_shot_requested = true;
#endif
    shot_held = shot_now;
    // Controller play hides the pointer; the mouse or touch screen brings it back.
    static int cursor=-1;
    // A still pointer over the original's screens goes too, back as soon as it moves (mouse.hpp).
#ifdef SRW64_NATIVE_DIALOGUE
    const bool idle=srw64::mouse::pointer_idle();
    srw64::mouse::update_pointer(window);
#else
    const bool idle=false;
#endif
    const int wanted=srw64::input::pad_hints || idle ? SDL_DISABLE : SDL_ENABLE;
    if(cursor!=wanted)SDL_ShowCursor(cursor=wanted);
    pad_state.store(buttons, std::memory_order_relaxed);
    keyboard_state.store(state | buttons, std::memory_order_relaxed);
}
uint32_t srw64_pad_state() { return pad_state.load(std::memory_order_relaxed); }
std::string srw64_pad_name() {
    const char* name = pad ? SDL_GameControllerName(pad) : nullptr;
    if (!name) return "";
    // The Deck's own controls reach a game through Steam Input's virtual controller.
    if (srw64::input::pad_family == 1 && std::string(name).starts_with("Steam Virtual")) return "Steam Deck";
    return name;
}
uint32_t srw64_keyboard_state() { return keyboard_state.load(std::memory_order_relaxed); }
void srw64_request_screenshot() { player_shot_requested = true; }
bool srw64_take_screenshot_request() { return player_shot_requested.exchange(false); }
void srw64_arm_screenshot() { player_shot_armed = true; }
bool srw64_screenshot_armed() { return player_shot_armed.load(); }

nlohmann::json srw64_window_status() {
    if (!window) return nullptr;
    int width = 0, height = 0, pixel_width = 0, pixel_height = 0;
    SDL_GetWindowSize(window, &width, &height);
#ifdef SRW64_GL_RENDERER
    if (gl_mode()) SDL_GL_GetDrawableSize(window, &pixel_width, &pixel_height);
#endif
#ifndef SRW64_GL_ONLY
#ifdef SRW64_GL_RENDERER
    else
#endif
#ifdef __APPLE__
    SDL_Metal_GetDrawableSize(window, &pixel_width, &pixel_height);
#else
    SDL_Vulkan_GetDrawableSize(window, &pixel_width, &pixel_height);
#endif
#endif
    return {{"focused", SDL_GetKeyboardFocus() == window}, {"width", width}, {"height", height},
            {"fullscreen", (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0},
            {"pixel_width", pixel_width}, {"pixel_height", pixel_height}, {"title", SDL_GetWindowTitle(window)}};
}

// The graphics API and the GPU as plume describes it, for a bug report (bug_report.hpp).
nlohmann::json srw64_graphics_info() {
#ifdef SRW64_GL_RENDERER
    if (gl_mode()) return {{"api", "OpenGL"}, {"device", gl_device}};
#endif
#ifdef SRW64_GL_ONLY
    return {{"api", "none"}};
#else
    using API = RT64::UserConfiguration::GraphicsAPI;
    const char* api = graphics_api < 0 ? "none" : graphics_api == int(API::D3D12) ? "D3D12" :
                      graphics_api == int(API::Vulkan) ? "Vulkan" : graphics_api == int(API::Metal) ? "Metal" : "other";
    nlohmann::json info = {{"api", api}};
    if (capture_device) {
        const auto& d = capture_device->getDescription();
        using Vendor = plume::RenderDeviceVendor;
        info["device"] = d.name;
        info["vendor"] = d.vendor == Vendor::AMD ? "AMD" : d.vendor == Vendor::NVIDIA ? "NVIDIA" : d.vendor == Vendor::INTEL ? "Intel" :
                         d.vendor == Vendor::APPLE ? "Apple" : "other";
        info["driver_version"] = d.driverVersion;
        info["video_memory_mb"] = d.dedicatedVideoMemory >> 20;
    }
    // What the pictures hold: the host's HD layers, and RT64's replacement cache.
    const auto held = srw64::gpu::held();
    info["held_mb"] = {{"layer_textures", held.textures >> 20}, {"layer_buffers", held.buffers >> 20},
                       {"replacements_used", replacement_pool.used.load() >> 20}, {"replacements_cached", replacement_pool.cached.load() >> 20},
                       {"replacements_limit", replacement_pool.limit.load() >> 20}};
    return info;
#endif
}

nlohmann::json srw64_mouse_inject(const nlohmann::json& params) {
    if (!window) throw std::runtime_error("the game window is not open yet");
    static float last_x = 0, last_y = 0;
    const std::string action = params.value("action", std::string("click"));
    const float x = params.value("x", last_x), y = params.value("y", last_y);
    const std::string name = params.value("button", std::string("left"));
    const uint8_t button = name == "right" ? SDL_BUTTON_RIGHT : name == "middle" ? SDL_BUTTON_MIDDLE :
                           name == "x1" ? SDL_BUTTON_X1 : name == "x2" ? SDL_BUTTON_X2 : SDL_BUTTON_LEFT;
    if (action != "move" && action != "down" && action != "up" && action != "click" && action != "wheel")
        throw std::invalid_argument("action must be move, down, up, click or wheel");
    const Uint32 id = SDL_GetWindowID(window);
    const auto move = [&] {
        SDL_Event e{};
        e.type = SDL_MOUSEMOTION; e.motion.windowID = id; e.motion.which = 0;
        e.motion.x = int(std::lround(x)); e.motion.y = int(std::lround(y));
        e.motion.xrel = int(std::lround(x - last_x)); e.motion.yrel = int(std::lround(y - last_y));
        SDL_PushEvent(&e);
        last_x = x; last_y = y;
    };
    const auto press = [&](bool down) {
        SDL_Event e{};
        e.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP; e.button.windowID = id; e.button.which = 0;
        e.button.button = button; e.button.state = down ? SDL_PRESSED : SDL_RELEASED; e.button.clicks = 1;
        e.button.x = int(std::lround(x)); e.button.y = int(std::lround(y));
        SDL_PushEvent(&e);
    };
    if (params.contains("x") || params.contains("y") || action == "move") move();
    if (action == "down" || action == "click") press(true);
    if (action == "up" || action == "click") press(false);
    if (action == "wheel") {
        // `amount` up and down, `amount_x` sideways (right positive).
        const float amount = params.value("amount", params.contains("amount_x") ? 0.f : 1.f), sideways = params.value("amount_x", 0.f);
        SDL_Event e{};
        e.type = SDL_MOUSEWHEEL; e.wheel.windowID = id; e.wheel.which = 0;
        e.wheel.y = int(amount); e.wheel.x = int(sideways); e.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
#if SDL_VERSION_ATLEAST(2, 0, 18)
        e.wheel.preciseY = amount; e.wheel.preciseX = sideways;
#endif
        SDL_PushEvent(&e);
    }
    return {{"delivery", "SDL events"}, {"action", action}, {"point", {x, y}}, {"button", name}};
}

nlohmann::json srw64_window_control(const nlohmann::json& params) {
    if (!window) throw std::runtime_error("the game window is not open yet");
    if (params.contains("width") || params.contains("height")) {
        int width = 0, height = 0;
        SDL_GetWindowSize(window, &width, &height);
        width = params.value("width", width);
        height = params.value("height", height);
        // Same range as the window QA control (window-control.txt).
        if (width < 640 || width > 2560 || height < 480 || height > 1600)
            throw std::invalid_argument("window size must be 640..2560 x 480..1600");
        SDL_SetWindowSize(window, width, height);
    }
    // Bring the game to the front: the paths that need real window focus
    // (physical keys, the name page's key check, first-click activation).
    if (params.value("front", false)) SDL_RaiseWindow(window);
#ifdef SRW64_NATIVE_DIALOGUE
    if (params.value("close", false)) srw64::debug_ui::close_game_window();
#endif
    return srw64_window_status();
}

void srw64_keyboard_input(uint16_t* buttons, float* x, float* y) {
    uint32_t state = keyboard_state.load(std::memory_order_relaxed) | *buttons;
#ifdef SRW64_NATIVE_DIALOGUE
    state=srw64::settings::filter_input(state);
#endif
    // START held while the original boots opens its Controller Pak manager, whose
    // osPfs calls the runtime lacks (the host aborts). A START that is down in the
    // first two seconds is ignored until it has been released.
    static bool boot_start = true;
    if (boot_start && srw64_current_vi() >= 120 && !(state & 0x1000)) boot_start = false;
    if (boot_start) state &= ~0x1000U;
    *buttons = static_cast<uint16_t>(state);
    *x = float(bool(state & (1U << 19))) - float(bool(state & (1U << 18)));
    *y = float(bool(state & (1U << 16))) - float(bool(state & (1U << 17)));
}

void srw64_destroy_window() {
#ifdef SRW64_NATIVE_DIALOGUE
    srw64::settings::shutdown();
    srw64::settings_window::shutdown();
    srw64::ui::shutdown();
#endif
    keyboard_state = 0;
    if (pad) { SDL_GameControllerClose(pad); pad = nullptr; }
    srw64_close_audio();
#ifdef __SWITCH__
    // The ordinary way out, as other homebrew: the context, the window and EGL torn down, main
    // returns and libnx hands back to hbloader. Should that teardown hang again (it waited
    // forever in _nvCleanup while the graphics thread kept the context, see GLRenderer::
    // shutdown), the system is asked to end the application after three seconds instead.
    static std::atomic<bool> torn_down{false};
    const auto teardown_start = std::chrono::steady_clock::now();
    stop_background();
    std::thread fallback;   // joined below: no thread of ours may outlive main (stop_background)
    if (switch_window_close_requested) {
        fallback = std::thread([] {
            for (int i = 0; i < 300 && !torn_down.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (torn_down.load()) return;
            std::fprintf(stderr, "SRW64_SWITCH_TEARDOWN still not done after 3 s: asking the system to end the application\n");
            srw64_switch_finish_session();
        });
    }
#endif
#ifdef SRW64_GL_RENDERER
    if (gl_context) { SDL_GL_DeleteContext(gl_context); gl_context = nullptr; }
#endif
#ifdef __APPLE__
    if (view) SDL_Metal_DestroyView(view);
#endif
    SDL_DestroyWindow(window);
    SDL_Quit();
#ifdef __SWITCH__
    torn_down = true;
    if (fallback.joinable()) fallback.join();
    std::fprintf(stderr, "SRW64_SWITCH_TEARDOWN window and EGL closed in %.0f ms\n",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - teardown_start).count());
    srw64_switch_log_flush(500);   // the writer thread's quarter second would not come again
#endif
}

void srw64_set_capture_directory(const std::filesystem::path& path) { capture_directory = path; }
void srw64_set_capture_clock(const char* name) { capture_clock = name; }
