// The Switch's platform layer (docs/design/switch-port.md, S0): what the runtime and the
// host ask of the system that libnx answers differently from the desktop.
#include <switch.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <malloc.h>
#include <cstring>
#include <atomic>
#include <memory>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <thread>
#include <string>
#include <string_view>
#include <sys/iosupport.h>
#include <sys/socket.h>
#include <cerrno>
#include <fcntl.h>
#include <iterator>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "../hd_pack.hpp"
#include "../stall_watchdog.hpp"
#include "heap_layout.hpp"
#include "ultramodern/ultramodern.hpp"
#include "stb/stb_image.h"

// Horizon has no call to name a thread; the name places it instead. libnx starts every
// thread on core 0, where SDL's audio thread then got about half of real time (the
// DK64Recomp-NX port, which runs the same runtime): the graphics thread goes to core 2,
// the game's threads (one runs at a time), the VI, timer and RSP task threads to core 1,
// and core 0 stays with the main thread and the audio.
// Every thread the program makes, for the performance lines' CPU time per thread
// (srw64_switch_perf_system): its handle, the name ultramodern gives it, else where it was
// made (return addresses into the NRO, for addr2line on the matching ELF).
namespace {
struct Watched { Handle handle; char name[24]; uintptr_t made[4]; u64 last; };
std::mutex watched_mutex;
std::vector<Watched> watched;
uintptr_t module_base() {
    static const uintptr_t base = [] {
        MemoryInfo info{};
        u32 page = 0;
        svcQueryMemory(&info, &page, reinterpret_cast<u64>(&module_base));
        return uintptr_t(info.addr);
    }();
    return base;
}
void watch_thread(Handle handle, const char* name, const uintptr_t* made) {
    std::lock_guard lock(watched_mutex);
    for (auto& entry : watched)
        if (entry.handle == handle) {
            if (name) std::snprintf(entry.name, sizeof entry.name, "%s", name);
            return;
        }
    Watched entry{handle, {}, {}, 0};
    if (name) std::snprintf(entry.name, sizeof entry.name, "%s", name);
    if (made) std::memcpy(entry.made, made, sizeof entry.made);
    watched.push_back(entry);
}
void unwatch_thread(Handle handle) {
    std::lock_guard lock(watched_mutex);
    std::erase_if(watched, [&](const Watched& entry) { return entry.handle == handle; });
}
}

namespace ultramodern {
void set_native_thread_name(const std::string& name) {
    watch_thread(threadGetCurHandle(), name.c_str(), nullptr);
    int core = -1;
    if (name == "Gfx Thread") core = 2;
    else for (const char* game_side : {"VI Thread", "Timer Thread", "SP Task Thread", "Game"})
        if (name.rfind(game_side, 0) == 0) core = 1;
    if (core >= 0) svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, 1u << core);
    // One above the helpers that share its core (srw64_switch_background_thread): time-sliced
    // with them, a frame's work waited behind a glyph or a decode (an 80 ms "upload" of an
    // 82 x 100 glyph). It blocks between frames (about a third of the core), so they still run.
    if (name == "Gfx Thread") svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3A);
}
// Priorities stay libnx's default for new threads, 0x3B: the level Horizon time-slices (the
// Gfx thread alone goes one above, over its core's helpers).
// Ranked as the desktop does (0x2C-0x30 for VI, timer and game), a thread that waited by
// yielding never let a less urgent one on its core run again, and the game stopped at its
// first dialogue on the world map while the VI went on.
void set_native_thread_priority(ThreadPriority) {}
}

// A helper thread that must never hold up the ones it serves (the UI's picture reader, the
// screenshot writer, the log writer, the HD decoders): on the Gfx thread's core 2, away from
// the window thread on core 0, at the priority Horizon time-slices (0x3B) so it shares the core
// rather than waits for it. On core 0 the UI's update waited 30-40 ms for the picture reader's
// decodes; at the lowest priority (0x3F), on either core, a busy thread starved it: pages never
// got their HD pictures, and the UI waited 35 ms a frame on the lock it held when preempted.
extern "C" void srw64_switch_background_thread() {
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, 2, 1u << 2);
    svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3B);
}

// stdout and stderr (console_log.hpp): one device for both that keeps the last 512 KiB in
// memory (the debug interface serves it as console.log: Horizon will not open or even stat a
// file another handle is writing), appends to the run's console.log once it is known, and
// sends to nxlink when the NRO was pushed with it. The file is written by a thread of its own
// a quarter second at a time: a write to the SD card took up to most of a second now and
// then, and the thread that printed (the render thread's SRW64_PERF, the UI's) waited it out.
static int nxlink_socket = -1;
bool srw64_switch_nxlink() { return nxlink_socket >= 0; }
namespace {
std::mutex log_mutex;
std::condition_variable log_wake;
std::string log_tail, log_pending;
int log_file = -1;
bool log_writer = false;
// Joined at exit (userAppExit): a thread still running once main has returned wakes in code
// hbloader has already unloaded (2168-0001 after the settings page's exit, 2026-11-23).
bool log_stop = false;
std::thread* log_thread = nullptr;
constexpr size_t log_keep = 512 * 1024;
ssize_t log_write(struct _reent*, void*, const char* data, size_t size) {
    std::lock_guard lock(log_mutex);
    log_tail.append(data, size);
    if (log_tail.size() > log_keep + log_keep / 4) log_tail.erase(0, log_tail.size() - log_keep);
    if (log_file >= 0 && log_pending.size() < log_keep) log_pending.append(data, size);
    if (nxlink_socket >= 0) ::send(nxlink_socket, data, size, MSG_DONTWAIT);
    return ssize_t(size);
}
extern "C" void srw64_switch_background_thread();
void write_log_file() {
    srw64_switch_background_thread();
    std::unique_lock lock(log_mutex);
    while (!log_stop) {
        log_wake.wait_for(lock, std::chrono::milliseconds(250));
        if (log_pending.empty() || log_file < 0) continue;
        std::string chunk;
        chunk.swap(log_pending);
        const int file = log_file;
        lock.unlock();
        (void)!::write(file, chunk.data(), chunk.size());
        lock.lock();
    }
}
const devoptab_t log_device = {.name = "log", .write_r = log_write};
void install_log() {
    devoptab_list[STD_OUT] = &log_device;
    devoptab_list[STD_ERR] = &log_device;
}
}
void srw64_switch_log_to(const char* path) {
    std::lock_guard lock(log_mutex);
    if (log_file >= 0) ::close(log_file);
    log_file = ::open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (log_file >= 0) (void)!::write(log_file, log_tail.data(), log_tail.size());
    if (!log_writer) {
        log_writer = true;
        log_thread = new std::thread(write_log_file);   // until userAppExit
    }
}
// What is pending into console.log now, for the stall watchdog before it breaks: written by a
// thread of its own, waited for at most `wait_ms` (the SD card may be what stalls).
bool srw64_switch_log_flush(int wait_ms) {
    auto done = std::make_shared<std::atomic<bool>>(false);
    std::thread([done] {
        std::string chunk;
        int file;
        {
            std::lock_guard lock(log_mutex);
            chunk.swap(log_pending);
            file = log_file;
        }
        if (file >= 0 && !chunk.empty()) (void)!::write(file, chunk.data(), chunk.size());
        *done = true;
    }).detach();
    for (int waited = 0; !*done && waited < wait_ms; waited += 10) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return *done;
}
std::string srw64_switch_log_tail() {
    std::lock_guard lock(log_mutex);
    return log_tail;
}

extern "C" {
// libnx's own: the arguments hbmenu passed, argv[0] the NRO's path ("sdmc:/switch/...").
extern int __system_argc;
extern char** __system_argv;
}

// The NRO's path without its device: "/switch/Marchwind64/Marchwind64.nro". sdmc: is the
// default device, and a path without one is absolute to std::filesystem (a "sdmc:/" path
// is relative there, and fs::absolute would put the working folder in front of it).
// Where the HD pack prepared for the GPU is: the NRO's romfs (a release), else beside the NRO
// in hd/ (development: package.py --hd sends it once, the NRO stays small); "" for none.
std::string srw64_switch_program_path();
std::string srw64_switch_hd_art() {
    // A packed HD folder (art.pack, version 2) is the device "hd:" (hd_pack.cpp): everything
    // of the folder comes out of the one file. Else the folder's loose files, as before.
    if (const auto packed = srw64::hd_pack::mount(); !packed.empty()) return packed;
    std::error_code missing;
    if (std::filesystem::exists("romfs:/hd/art/srw64-portraits-hd.json", missing)) return "romfs:/hd/art";
    const auto beside = std::filesystem::path(srw64_switch_program_path()).parent_path() / "hd" / "art";
    if (std::filesystem::exists(beside / "srw64-portraits-hd.json", missing)) return beside.string();
    return {};
}
// Where the player finds that pack, for the MOD manager's art page: the art folder above may be
// on the device "hd:", which is no place on the card. The hd folder beside the NRO, the NRO
// itself when it carries the pack, "" for none.
std::string srw64_switch_hd_place() {
    if (srw64_switch_hd_art().empty()) return {};
    const std::string program = srw64_switch_program_path();
    std::error_code missing;
    for (const char* carried : {"romfs:/hd/art.pack", "romfs:/hd/art/srw64-portraits-hd.json"})
        if (std::filesystem::exists(carried, missing)) return program;
    return (std::filesystem::path(program).parent_path() / "hd").string();
}
std::string srw64_switch_program_path() {
    if (__system_argc < 1 || !__system_argv || !__system_argv[0]) return {};
    std::string path = __system_argv[0];
    if (path.rfind("sdmc:", 0) == 0) path.erase(0, 5);
    return path;
}

// The console's language as a BCP 47 code (zh-Hans, zh-Hant, ja, en-US...), for the first
// launch (runtime.cpp, preferred_languages).
std::string srw64_switch_language() {
    std::string language;
    if (R_SUCCEEDED(setInitialize())) {
        u64 code = 0;
        if (R_SUCCEEDED(setGetSystemLanguage(&code))) language.assign(reinterpret_cast<const char*>(&code), strnlen(reinterpret_cast<const char*>(&code), sizeof code));
        setExit();
    }
    return language;
}

// The launch on screen until the game's window takes it: the loading screen staged beside the
// NRO (tools/release/switch/splash.py: splash/base-<locale>.png, the language's logo on the
// Steam art's navy, and step-<locale>-<n>.png, what is loading, in the game's language), blitted into libnx's framebuffer with a
// bar under it, a step at a time (app::boot_step, which also logs SRW64_BOOT). Without the
// pictures, the screen stays as it is. srw64_switch_boot_end gives the screen to the window.
namespace {
enum class Boot { Off, Shown, Over };
Boot boot = Boot::Off;
Framebuffer boot_frame;
struct Picture { std::vector<uint32_t> pixels; int width = 0, height = 0; };
Picture boot_base;
std::string boot_locale;
// The first launch's import of the ROM first (app/console_data.cpp, about half a minute), then
// every launch's start; each part fills the bar on its own.
constexpr const char* kBootSteps[] = {"prepare: start", "import: text", "prepare: dialogue",
                                      "host start", "dialogue load", "host setup", "text pages", "game start"};
constexpr int kBootStepCount = int(sizeof kBootSteps / sizeof kBootSteps[0]);
constexpr int kImportSteps = 3;
Picture load_picture(const std::string& path) {
    Picture picture;
    int channels = 0;
    if (unsigned char* data = stbi_load(path.c_str(), &picture.width, &picture.height, &channels, 4)) {
        picture.pixels.assign(reinterpret_cast<const uint32_t*>(data), reinterpret_cast<const uint32_t*>(data) + size_t(picture.width) * picture.height);
        stbi_image_free(data);
    }
    return picture;
}
// The game's language: the settings run_prepared reads (it sets SRW64_LOCALE before the host
// starts, after this screen is up), else the console's.
std::string boot_language() {
    std::string locale;
    if (const char* chosen = std::getenv("SRW64_LOCALE"); chosen && *chosen) locale = chosen;
    else {
        const auto settings = std::filesystem::path(srw64_switch_program_path()).parent_path() / "presentation.json";
        if (FILE* file = std::fopen(settings.string().c_str(), "rb")) {
            char text[4096] = {};
            const size_t got = std::fread(text, 1, sizeof text - 1, file);
            std::fclose(file);
            const std::string json(text, got);
            if (const auto at = json.find("\"locale\""); at != std::string::npos)
                if (const auto open = json.find('"', json.find(':', at)); open != std::string::npos)
                    locale = json.substr(open + 1, json.find('"', open + 1) - open - 1);
        }
        if (locale.empty()) locale = srw64_switch_language();
    }
    // The saved zh-Hant, or the console's zh-Hant / zh-TW (it has no Hong Kong code).
    if (locale.rfind("zh-Hant", 0) == 0 || locale.rfind("zh-TW", 0) == 0) return "zh-Hant";
    if (locale.rfind("zh", 0) == 0) return "zh-Hans";
    if (locale.rfind("ja", 0) == 0) return "ja";
    if (locale.rfind("ko", 0) == 0) return "ko";
    return "en";
}
// One premultiplied-alpha "over" of a straight RGBA pixel (bytes R, G, B, A) onto an opaque one.
inline uint32_t over(uint32_t below, uint32_t above) {
    const uint32_t a = above >> 24;
    if (a == 255) return above | 0xFF000000u;
    if (a == 0) return below;
    uint32_t out = 0xFF000000u;
    for (int shift = 0; shift < 24; shift += 8) {
        const uint32_t s = (above >> shift) & 0xFF, d = (below >> shift) & 0xFF;
        out |= ((s * a + d * (255 - a) + 127) / 255) << shift;
    }
    return out;
}
std::vector<uint32_t> boot_last;   // the last step's screen, for the window until the game draws
// One step's screen into `frame` (1280 x 720, `row` pixels a line); with `percent`, the MOD
// packages unpacking instead (step-<locale>-mods.png), the bar filled to it.
void compose_boot(int step, uint32_t* frame, size_t row, int percent = -1) {
    const std::string folder = std::filesystem::path(srw64_switch_program_path()).parent_path().string() + "/splash/";
    const Picture text = load_picture(folder + "step-" + boot_locale + "-" + (percent < 0 ? std::to_string(step) : std::string("mods")) + ".png");
    for (int y = 0; y < 720; ++y) std::memcpy(frame + size_t(y) * row, boot_base.pixels.data() + size_t(y) * 1280, 1280 * 4);
    if (text.width == 1280)
        for (int y = 0; y < text.height && 560 + y < 720; ++y)
            for (int x = 0; x < 1280; ++x) {
                uint32_t& at = frame[size_t(560 + y) * row + x];
                at = over(at, text.pixels[size_t(y) * 1280 + x]);
            }
    // The bar: a faint track, filled to this step.
    const int part = step < kImportSteps ? kImportSteps : kBootStepCount - kImportSteps;
    const int left = 440, width = 400, filled = percent >= 0 ? width * percent / 100 : width * ((step < kImportSteps ? step : step - kImportSteps) + 1) / part;
    for (int y = 640; y < 644; ++y)
        for (int x = left; x < left + width; ++x) {
            uint32_t& at = frame[size_t(y) * row + x];
            at = x < left + filled ? 0xFF28C8FFu : over(at, 0x28FFFFFFu);   // amber (R 255, G 200, B 40); white at 16 %
        }
}
void draw_boot(int step, int percent = -1) {
    if (boot_base.width != 1280 || boot_base.height != 720) return;
    u32 stride = 0;
    auto* frame = static_cast<uint32_t*>(framebufferBegin(&boot_frame, &stride));
    compose_boot(step, frame, stride / 4, percent);
    framebufferEnd(&boot_frame);
    if (step == kBootStepCount - 1) {
        boot_last.resize(1280 * 720);
        compose_boot(step, boot_last.data(), 1280);
    }
}
}
// app::boot_step's lines ("dialogue load 0.9 s"), which also go to stderr as SRW64_BOOT.
void srw64_switch_boot_line(const char* line) {
    if (boot == Boot::Over) return;
    if (boot == Boot::Off) {
        const std::string folder = std::filesystem::path(srw64_switch_program_path()).parent_path().string() + "/splash/";
        boot_locale = boot_language();
        boot_base = load_picture(folder + "base-" + boot_locale + ".png");
        if (boot_base.width != 1280 || boot_base.height != 720) { boot = Boot::Over; return; }
        if (R_FAILED(framebufferCreate(&boot_frame, nwindowGetDefault(), 1280, 720, PIXEL_FORMAT_RGBA_8888, 2))) { boot = Boot::Over; return; }
        framebufferMakeLinear(&boot_frame);
        boot = Boot::Shown;
    }
    const std::string text = line;
    // "mods: install 37% 120.3 s" (mod_library.hpp set_unpack_progress, host.cpp).
    if (constexpr std::string_view mods = "mods: install "; text.rfind(mods, 0) == 0) {
        draw_boot(0, std::min(100, std::atoi(text.c_str() + mods.size())));
        return;
    }
    for (int n = 0; n < kBootStepCount; ++n)
        if (text.rfind(kBootSteps[n], 0) == 0) draw_boot(n);
}
void srw64_switch_boot_end() {
    if (boot == Boot::Shown) framebufferClose(&boot_frame);
    boot_base = {};
    boot = Boot::Over;
}
// The loading screen's last step (1280 x 720, bytes R G B A), for the game's window to show
// until the game shows a picture (graphics.cpp); empty when there was none, or once dropped.
const std::vector<uint32_t>& srw64_switch_splash() { return boot_last; }
void srw64_switch_drop_splash() { boot_last = {}; boot_last.shrink_to_fit(); }

// The system's side of a performance line (graphics.cpp, SwitchPerf): the process's memory and
// each application core's load since the last line (from the kernel's idle tick counts).
std::string srw64_switch_perf_system() {
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    const u64 tick = armGetSystemTick();
    char text[160];
    // libnx takes the whole heap at start (used is nearly total). malloc's own count
    // (mallinfo) would say what the program holds, but it locks the allocator and walks the
    // whole heap: ~30 ms in which every thread that allocates stalls, once a line. (A core's
    // idle count is only given for the asking thread's own core, so the load is per thread below.)
    std::snprintf(text, sizeof text, "memory=%lluMiB threads", (unsigned long long)(total >> 20));
    (void)used;
    // The threads that took more than 3% of a core since the last line.
    std::string line = text;
    std::lock_guard lock(watched_mutex);
    static u64 last_line_tick = 0;
    const u64 span = last_line_tick && tick > last_line_tick ? tick - last_line_tick : 0;
    last_line_tick = tick;
    for (auto& entry : watched) {
        u64 ticks = 0;
        if (R_FAILED(svcGetInfo(&ticks, InfoType_ThreadTickCount, entry.handle, TickCountInfo_Total))) continue;
        const double share = span ? 100.0 * double(ticks - entry.last) / double(span) : 0.0;
        entry.last = ticks;
        if (share < 3) continue;
        char part[96];
        if (entry.name[0]) std::snprintf(part, sizeof part, " [%s %.0f%%]", entry.name, share);
        else std::snprintf(part, sizeof part, " [%lx/%lx/%lx %.0f%%]", (unsigned long)entry.made[0], (unsigned long)entry.made[1],
                           (unsigned long)entry.made[2], share);
        line += part;
    }
    return line;
}

// libnx's normal AM termination commands for an application and a library applet
// (_appletSelfExit / _appletExitProcessAndReturn). Invoke them after the runtime
// has joined the guest threads, before SDL's EGL teardown waits on nv transfer memory.
void srw64_switch_finish_session() {
    const bool library = appletGetAppletType() == AppletType_LibraryApplet;
    Service* session = library ? appletGetServiceSession_LibraryAppletSelfAccessor()
                               : appletGetServiceSession_SelfController();
    std::fprintf(stderr, "SRW64_SWITCH_EXIT requesting %s exit\n", library ? "library applet" : "application");
    srw64_switch_log_flush(500);
    Result rc = serviceDispatch(session, library ? 10 : 0);
    if (R_SUCCEEDED(rc)) {
        // AM terminates the process. libnx also sleeps after a successful exit request.
        for (;;) svcSleepThread(1000000000);
    }
    std::fprintf(stderr, "SRW64_SWITCH_EXIT rejected result=0x%x\n", rc);
    srw64_switch_log_flush(500);
}

// Started as an application (a game held R on, or the title override) and not from the
// album, where a library applet gets about 370 MiB in all (switch-port.md, the smoke run).
bool srw64_switch_application() {
    const AppletType type = appletGetAppletType();
    return type == AppletType_Application || type == AppletType_SystemApplication;
}

// A message on libnx's text console until + is pressed: for the album, where the error
// applet cannot be started (it ended in Atmosphère's fatal screen, 2128-0500, on the
// first try) and there is no window yet.
void srw64_switch_message(const std::string& message) {
    std::fprintf(stderr, "SRW64_SWITCH_MESSAGE %s\n", message.c_str());
    consoleInit(nullptr);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    std::printf("\n  Marchwind64\n\n  %s\n\n  Press + to leave.\n", message.c_str());
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        consoleUpdate(nullptr);
    }
    consoleExit(nullptr);
}

// The system's error box: the message in a dialog, the details behind its button. Only an
// application can start it (srw64_switch_message otherwise).
void srw64_switch_error(const std::string& message, const std::string& details) {
    std::fprintf(stderr, "SRW64_SWITCH_ERROR %s\n%s\n", message.c_str(), details.c_str());
    if (!srw64_switch_application()) {
        srw64_switch_message(details.empty() ? message : message + "\n\n  " + details);
        return;
    }
    ErrorApplicationConfig config;
    if (R_FAILED(errorApplicationCreate(&config, message.substr(0, 2047).c_str(),
                                        details.empty() ? nullptr : details.substr(0, 2047).c_str()))) return;
    errorApplicationShow(&config);
}

extern "C" {

// GPU memory the driver may map: 8 MiB by default, where GL uploads failed with
// GL_OUT_OF_MEMORY once enough textures lived (DK64Recomp-NX).
u32 __nx_nv_transfermem_size = 32 * 1024 * 1024;

// Threads: libnx gives a thread made without a stack 128 KiB, too little for the
// recompiled code's frames; 1 MiB, as on the desktop's smallest. And it cannot detach a
// thread (std::thread::detach threw ENOSYS). Detaching succeeds here and the thread is
// kept in a list: once it has ended (its handle is signalled) the next thread made joins
// it, which closes its handle and frees its stack. Left alone they stayed until the
// program ended, each against the process's limit of threads: a battle line spoken from a
// voice MOD is a thread of its own (music.cpp battle_quote), and the 73rd line of a demo
// loop could not make one (std::system_error, abort; a Switch, 2026-11-20).
struct __pthread_t;
extern "C" void* __syscall_thread_join(struct __pthread_t* thread);
extern "C" char __tls_start[], __tls_end[];   // libnx's linker script: the thread-local block
namespace {
// Where a call came from: the frame records' return addresses above it, as module offsets.
void callers(uintptr_t (&out)[4], int skip) {
    const uintptr_t base = module_base();
    auto* frame = static_cast<uintptr_t*>(__builtin_frame_address(0));
    for (int depth = 0, kept = 0; frame && depth < 12 && kept < 4; ++depth) {
        const uintptr_t at = frame[1];
        if (at > base && at - base < (64u << 20) && depth >= skip) out[kept++] = at - base;
        auto* next = reinterpret_cast<uintptr_t*>(frame[0]);
        if (next <= frame) break;
        frame = next;
    }
}

// Each thread made through pthreads (std::thread, SDL): its stack, where it was made, and
// whether and from where it was detached and joined, kept after the join in a ring. Two
// starts and a screenshot (2026-11-23) faulted on a fresh allocation inside a 1 MiB stack
// that was still mapped (borrowed): the exception handler names the thread whose stack that
// is, and whether it still ran (a heap whose records were overwritten) or had been joined
// (its stack freed twice). A join of a thread not alive here is reported when it happens.
// libnx's struct __pthread_t starts with its Thread: handle, owns_stack, stack_mem,
// stack_mirror, stack_sz (thread.h).
struct StackRecord {
    uintptr_t pthread, stack, mirror, size;
    u32 handle;
    std::atomic<u32> state;   // 0 unused, 1 running, 2 detached, 3 joining, 4 joined
    uintptr_t made[4], detached_by[4], joined_by[4];
    u64 made_tick, joined_tick;
};
constexpr size_t kStackRecords = 8192;   // a battle's HD batches make two helpers each
std::atomic<u64> threads_made{0};
std::atomic<u64> threads_unrecorded{0};   // made while every record belonged to a live thread
StackRecord stack_records[kStackRecords];
std::atomic<size_t> stack_next{0};
std::mutex stack_mutex;
StackRecord* stack_record(uintptr_t pthread, bool live) {
    for (auto& r : stack_records) {
        const u32 state = r.state.load();
        if (r.pthread == pthread && (live ? state == 1 || state == 2 : state != 0)) return &r;
    }
    return nullptr;
}
void record_stack(struct __pthread_t* thread) {
    const auto* words = reinterpret_cast<const uintptr_t*>(thread);
    const uintptr_t tls = (uintptr_t(__tls_end - __tls_start) + 0xF) & ~uintptr_t(0xF);
    std::lock_guard lock(stack_mutex);
    ++threads_made;
    // The oldest record of a thread that has ended. One still running, detached or in its
    // join keeps its record: a join waiting on its thread writes the record once it returns,
    // and a slot taken meanwhile was a new thread's record marked joined, with a stack that
    // still ran said to be left mapped. Every record live: this thread goes unrecorded.
    size_t next = stack_next.load();
    const size_t index = srw64::switch_heap::pick_slot(next, kStackRecords, [](size_t i) { return stack_records[i].state.load(); });
    stack_next = next;
    if (index == kStackRecords) {
        if (threads_unrecorded++ == 0) std::fprintf(stderr, "SRW64_THREAD_RECORDS_FULL %zu threads live, later ones go unrecorded\n", kStackRecords);
        return;
    }
    auto& r = stack_records[index];
    r.state = 0;
    r.pthread = uintptr_t(thread);
    r.handle = *reinterpret_cast<const u32*>(thread);
    r.stack = words[1]; r.mirror = words[2];
    r.size = (tls + words[3] + 0x126F) & ~uintptr_t(0xFFF);   // as threadClose unmaps it
    std::memset(r.made, 0, sizeof r.made); std::memset(r.detached_by, 0, sizeof r.detached_by);
    std::memset(r.joined_by, 0, sizeof r.joined_by);
    callers(r.made, 3);
    r.made_tick = armGetSystemTick(); r.joined_tick = 0;
    r.state = 1;
}
std::mutex detached_mutex;
std::vector<struct __pthread_t*> detached;
void join_ended_threads() {
    std::vector<struct __pthread_t*> ended;
    {
        std::lock_guard lock(detached_mutex);
        std::erase_if(detached, [&](struct __pthread_t* thread) {
            // libnx's struct __pthread_t starts with its Thread, whose first member is the handle.
            if (R_FAILED(svcWaitSynchronizationSingle(*reinterpret_cast<const Handle*>(thread), 0))) return false;
            ended.push_back(thread);
            return true;
        });
    }
    for (auto* thread : ended) {
        unwatch_thread(*reinterpret_cast<const Handle*>(thread));
        __syscall_thread_join(thread);
    }
}
}
int __real___syscall_thread_create(struct __pthread_t** thread, void* (*function)(void*), void* argument, void* stack, size_t size);
int __wrap___syscall_thread_create(struct __pthread_t** thread, void* (*function)(void*), void* argument, void* stack, size_t size) {
    if (!stack && !size) size = 1024 * 1024;
    join_ended_threads();
    const int result = __real___syscall_thread_create(thread, function, argument, stack, size);
    if (result == 0 && thread && *thread) {
        // Where it was made: the frame records' return addresses above this call, as offsets.
        uintptr_t made[4] = {};
        callers(made, 2);
        // libnx's struct __pthread_t starts with its Thread, whose first member is the handle.
        watch_thread(*reinterpret_cast<const Handle*>(*thread), nullptr, made);
        record_stack(*thread);
    }
    return result;
}
int __syscall_thread_detach(struct __pthread_t* thread) {
    {
        std::lock_guard lock(stack_mutex);
        if (auto* r = stack_record(uintptr_t(thread), true)) { callers(r->detached_by, 1); r->state = 2; }
        else std::fprintf(stderr, "SRW64_THREAD_DETACH_UNKNOWN %p\n", static_cast<void*>(thread));
    }
    std::lock_guard lock(detached_mutex);
    detached.push_back(thread);
    return 0;
}
void* __real___syscall_thread_join(struct __pthread_t* thread);
void* __wrap___syscall_thread_join(struct __pthread_t* thread) {
    StackRecord* r;
    const char* seen = "never seen";
    {
        std::lock_guard lock(stack_mutex);
        r = stack_record(uintptr_t(thread), true);
        if (r) { callers(r->joined_by, 1); r->state = 3; }   // kept: record_stack skips a join
        else if (stack_record(uintptr_t(thread), false)) seen = "joined before";
        else if (threads_unrecorded.load()) seen = "never seen, records were full";
    }
    if (!r) {
        uintptr_t by[4] = {};
        callers(by, 1);
        std::fprintf(stderr, "SRW64_THREAD_JOIN_UNKNOWN %p (%s) by +0x%lx +0x%lx +0x%lx +0x%lx\n", static_cast<void*>(thread),
                     seen, by[0], by[1], by[2], by[3]);
    }
    void* value = __real___syscall_thread_join(thread);
    if (r) {
        // Copied out before the record is let go: once it says joined, a new thread may take it.
        uintptr_t stack, size, made[4], joined_by[4];
        {
            std::lock_guard lock(stack_mutex);
            stack = r->stack; size = r->size;
            std::memcpy(made, r->made, sizeof made); std::memcpy(joined_by, r->joined_by, sizeof joined_by);
            r->joined_tick = armGetSystemTick(); r->state = 4;
        }
        // libnx's join ignores threadClose's result: a stack it could not unmap stays mapped
        // (borrowed) for good. Said at once, with where the thread came from.
        MemoryInfo info{};
        u32 page = 0;
        if (stack && R_SUCCEEDED(svcQueryMemory(&info, &page, stack)) && (info.attr & MemAttr_IsBorrowed))
            std::fprintf(stderr, "SRW64_THREAD_STACK_STILL_MAPPED stack=0x%lx+0x%lx made=+0x%lx,+0x%lx,+0x%lx,+0x%lx joined_by=+0x%lx,+0x%lx,+0x%lx\n",
                         stack, size, made[0], made[1], made[2], made[3], joined_by[0], joined_by[1], joined_by[2]);
    }
    return value;
}

// The save files and the run's state are written to a temporary name and renamed over
// the old file; FAT on the SD card refuses to rename onto an existing file
// (std::filesystem::rename threw in on_vi's live-state.json), so the old one goes first.
int __real_rename(const char* from, const char* to);
int __wrap_rename(const char* from, const char* to) {
    if (__real_rename(from, to) == 0) return 0;
    const int failure = errno;
    struct stat source{}, target{};
    if (stat(from, &source) != 0 || stat(to, &target) != 0 || S_ISDIR(target.st_mode) || unlink(to) != 0) {
        errno = failure;
        return -1;
    }
    return __real_rename(from, to);
}

// std::filesystem::copy_file ends by setting the copy's mode with fchmod, which libnx does
// not implement (ENOSYS, "cannot copy file: Function not implemented" for the save card).
// FAT has no modes to set: succeed.
int __wrap_fchmod(int, mode_t) { return 0; }
int __wrap_chmod(const char*, mode_t) { return 0; }

// A crash is left to Atmosphère's creport (sdmc:/atmosphere/crash_reports, switch-port.md
// "Crashes"): it walks the stack with the modules' addresses. abort() (fail(), a failed
// assert, std::terminate) would only end the process, so it breaks into the kernel
// instead, which creport reports the same way (--wrap=abort, src/host/CMakeLists.txt).
void __wrap_abort() {
    std::fputs("SRW64_ABORT\n", stderr);
    std::fflush(stderr);
    srw64_switch_log_flush(500);   // console.log is written a quarter second at a time
    svcBreak(BreakReason_Panic, 0, 0);
    __builtin_unreachable();
}

// Before creport: what the faulting address is. Two starts on 2026-11-23 ended in a memset of
// a fresh allocation (4 and 10 MB) that met pages of the heap no longer accessible part way
// through: memory given back to the heap while still borrowed (a thread's stack mapped with
// svcMapMemory, a transfer memory), which creport does not show. Each fault writes the
// address's region and those on either side (type, attributes, permission) into console.log,
// then returns, so creport reports it as before.
extern "C" {
alignas(16) u8 __nx_exception_stack[0x10000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);
void __libnx_exception_handler(ThreadExceptionDump* ctx);
}
namespace {
void exception_write(const char* text, size_t size) {
    // The faulting thread may hold the log's lock: then straight to the file, unordered.
    if (std::unique_lock lock(log_mutex, std::try_to_lock); lock) {
        log_tail.append(text, size);
        if (log_file >= 0) {
            if (!log_pending.empty()) (void)!::write(log_file, log_pending.data(), log_pending.size());
            log_pending.clear();
            (void)!::write(log_file, text, size);
        }
    } else if (log_file >= 0) {
        (void)!::write(log_file, text, size);
    }
    if (nxlink_socket >= 0) ::send(nxlink_socket, text, size, MSG_DONTWAIT);
}
void exception_region(const char* which, u64 address) {
    MemoryInfo info{};
    u32 page = 0;
    char line[256];
    int n;
    if (R_FAILED(svcQueryMemory(&info, &page, address)))
        n = std::snprintf(line, sizeof line, "SRW64_EXCEPTION_MEMORY %s 0x%llx: query failed\n", which, (unsigned long long)address);
    else
        n = std::snprintf(line, sizeof line, "SRW64_EXCEPTION_MEMORY %s 0x%llx in 0x%llx+0x%llx type=0x%x attr=0x%x perm=%u ipc=%u device=%u\n", which,
                          (unsigned long long)address, (unsigned long long)info.addr, (unsigned long long)info.size, info.type & 0xFF, info.attr,
                          info.perm, info.ipc_refcount, info.device_refcount);
    if (n > 0) exception_write(line, std::min<size_t>(size_t(n), sizeof line - 1));
}
}
void __libnx_exception_handler(ThreadExceptionDump* ctx) {
    const u64 base = module_base(), far = ctx->far.x;
    u64 thread = 0;
    svcGetThreadId(&thread, CUR_THREAD_HANDLE);
    char line[256];
    const int n = std::snprintf(line, sizeof line, "SRW64_EXCEPTION desc=0x%x pc=+0x%llx lr=+0x%llx far=0x%llx sp=0x%llx thread=%llu\n",
                                ctx->error_desc, (unsigned long long)(ctx->pc.x - base), (unsigned long long)(ctx->lr.x - base),
                                (unsigned long long)far, (unsigned long long)ctx->sp.x, (unsigned long long)thread);
    if (n > 0) exception_write(line, std::min<size_t>(size_t(n), sizeof line - 1));
    MemoryInfo info{};
    u32 page = 0;
    exception_region("fault", far);
    if (R_SUCCEEDED(svcQueryMemory(&info, &page, far))) {
        if (info.addr) exception_region("before", info.addr - 1);
        exception_region("after", info.addr + info.size);
        // Thread stacks in the faulting region (StackRecord): whose, and whether it still ran.
        static const char* const states[] = {"unused", "running", "detached", "joining", "joined"};
        int found = 0;
        for (const auto& r : stack_records) {
            const u32 state = r.state.load();
            if (!state || r.stack >= info.addr + info.size || r.stack + r.size <= info.addr) continue;
            char stack_line[512];
            const int m = std::snprintf(stack_line, sizeof stack_line,
                "SRW64_EXCEPTION_STACK %s pthread=0x%lx handle=0x%x stack=0x%lx+0x%lx mirror=0x%lx made=+0x%lx,+0x%lx,+0x%lx,+0x%lx"
                " detached_by=+0x%lx,+0x%lx joined_by=+0x%lx,+0x%lx,+0x%lx age_ms=%llu\n",
                states[std::min<u32>(state, 4)], r.pthread, r.handle, r.stack, r.size, r.mirror, r.made[0], r.made[1], r.made[2], r.made[3],
                r.detached_by[0], r.detached_by[1], r.joined_by[0], r.joined_by[1], r.joined_by[2],
                (unsigned long long)armTicksToNs(armGetSystemTick() - r.made_tick) / 1000000);
            if (m > 0) exception_write(stack_line, std::min<size_t>(size_t(m), sizeof stack_line - 1));
            ++found;
        }
        if (!found) {
            char none[160];
            const int m = std::snprintf(none, sizeof none, "SRW64_EXCEPTION_STACK none recorded there (%llu threads made, the last %zu kept, %llu unrecorded)\n",
                                        (unsigned long long)threads_made.load(), kStackRecords, (unsigned long long)threads_unrecorded.load());
            if (m > 0) exception_write(none, std::min<size_t>(size_t(m), sizeof none - 1));
        }
    }
    // Returning is enough: libnx then breaks (__libnx_exception_returnentry calls svcBreak) with
    // the thread's frame pointer as it was, so creport walks the original stack. Calling
    // svcReturnFromException here instead was a bad SVC that came back into this handler.
}

// The heap, as libnx sets it up (init.c's weak __libnx_initheap), then kept to its largest
// stretch of plain memory. Under hbloader the NRO gets the heap the one before it used, and
// hbmenu runs first in the same process: a thread it left behind keeps its stack mapped
// (borrowed, no access) inside that heap. newlib knows nothing of it and in time handed those
// pages out: a fresh 4 or 10 MB allocation faulted part way through (two starts and a
// screenshot, 2026-11-23: a 0x101000 borrowed region, the size of a 1 MiB thread stack, that
// none of this program's threads had made). Each region that is not read-write heap without
// attributes is noted (logged by userAppInit once stdout is up) and left out, and so is all
// that follows a query the kernel failed or answered with a region not holding the address
// (heap_layout.hpp, tested on a computer). With nothing usable left the program stops here,
// with libnx's heap error, rather than give newlib memory that faults later.
extern "C" char* fake_heap_start;
extern "C" char* fake_heap_end;
extern "C" __attribute__((weak)) size_t __nx_heap_size;
static_assert(srw64::switch_heap::kTypeHeap == MemType_Heap && srw64::switch_heap::kPermRw == Perm_Rw);
namespace {
// Written before main's constructors run (init.c calls the heap first): constinit keeps it
// out of them, or the layout would be wiped once they did.
constinit srw64::switch_heap::Layout heap_layout{};
}
void __libnx_initheap(void) {
    void* addr = nullptr;
    size_t size = 0;
    if (envHasHeapOverride()) {
        addr = envGetHeapOverrideAddr();
        size = envGetHeapOverrideSize();
    } else {
        size = &__nx_heap_size ? __nx_heap_size : 0;
        if (!size) {
            u64 total = 0, used = 0;
            svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
            svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
            size = used + 0x200000 < total ? (total - used - 0x200000) & ~u64(0x1FFFFF) : 0;
            if (!size) size = 0x20000000;
        }
        if (R_FAILED(svcSetHeapSize(&addr, size))) diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_HeapAllocFailed));
    }
    heap_layout = srw64::switch_heap::choose(reinterpret_cast<u64>(addr), size, [](u64 at, srw64::switch_heap::Region& region) {
        MemoryInfo info{};
        u32 page = 0;
        if (R_FAILED(svcQueryMemory(&info, &page, at))) return false;
        region = {info.addr, info.size, info.type, info.attr, info.perm};
        return true;
    });
    if (!heap_layout.usable()) diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_HeapAllocFailed));
    fake_heap_start = reinterpret_cast<char*>(heap_layout.start);
    fake_heap_end = reinterpret_cast<char*>(heap_layout.start + heap_layout.size);
}

// Before main and after it (libnx's weak hooks): the sockets, and stdout and stderr to
// nxlink on the Mac that pushed the NRO (tools/release/switch/README.txt).
namespace {
// The GPU at its docked clock in handheld too, as DK64Recomp-NX's "docked GPU" profile does:
// apm's configuration for the normal (handheld) mode, 768 MHz, else its fallback (460.8 MHz,
// RAM 1600 MHz). Docked runs the boost mode's configuration and is left alone. The console's
// own configuration comes back while the game is out of focus (the HOME menu) and at exit.
constexpr u32 kApmDockedGpu = 0x00010001, kApmDockedGpuFallback = 0x92220007;
bool apm_open = false, apm_changed = false;
u32 apm_original = 0;
AppletHookCookie focus_cookie;

void raise_gpu() {
    if (!apm_open || apm_changed || R_FAILED(apmGetPerformanceConfiguration(ApmPerformanceMode_Normal, &apm_original))) return;
    Result rc = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, kApmDockedGpu);
    if (R_FAILED(rc)) rc = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, kApmDockedGpuFallback);
    apm_changed = R_SUCCEEDED(rc);
    std::printf("SRW64_SWITCH apm handheld GPU raised: 0x%x (was 0x%08x)\n", rc, apm_original);
}

void restore_gpu() {
    if (!apm_changed) return;
    apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, apm_original);
    apm_changed = false;
}

void on_focus(AppletHookType type, void*) {
    if (type != AppletHookType_OnFocusState) return;
    if (appletGetFocusState() == AppletFocusState_InFocus) raise_gpu();
    else restore_gpu();
}
}  // namespace

void userAppInit() {
    watch_thread(threadGetCurHandle(), "main", nullptr);
    // The socket only: the log device (above) sends to it, never waiting on the Mac (a
    // blocked write, the console's Wi-Fi asleep, stopped the thread that logged in
    // MegaMan64Recomp-NX). A line may be lost instead.
    if (R_SUCCEEDED(socketInitializeDefault())) nxlink_socket = nxlinkConnectToHost(false, false);
    install_log();
    std::printf("SRW64_HEAP given 0x%llx+0x%llx, using 0x%llx+0x%llx, %zu region(s) left out%s\n",
                (unsigned long long)heap_layout.given_start, (unsigned long long)heap_layout.given_size,
                (unsigned long long)heap_layout.start, (unsigned long long)heap_layout.size, heap_layout.holes,
                heap_layout.walk_stopped ? ", the walk stopped early" : "");
    for (size_t i = 0; i < std::min(heap_layout.holes, srw64::switch_heap::kHolesKept); ++i) {
        const auto& hole = heap_layout.hole[i];
        std::printf("SRW64_HEAP_HOLE 0x%llx+0x%llx %s type=0x%x attr=0x%x perm=%u\n", (unsigned long long)hole.addr,
                    (unsigned long long)hole.size, srw64::switch_heap::kind_name(hole.kind), hole.type, hole.attr, hole.perm);
    }
    if (heap_layout.holes > srw64::switch_heap::kHolesKept)
        std::printf("SRW64_HEAP_HOLE %zu more not listed\n", heap_layout.holes - srw64::switch_heap::kHolesKept);
    romfsInit();   // the HD pack the NRO carries (hd_texture.hpp), when it does
    apm_open = R_SUCCEEDED(apmInitialize());
    raise_gpu();
    appletHook(&focus_cookie, on_focus, nullptr);
}

void userAppExit() {
    // Our threads that live as long as the program, ended before hbloader unloads the code
    // they run (main has returned, the statics are destroyed).
    srw64::stall::stop();
    if (log_thread) {
        {
            std::lock_guard lock(log_mutex);
            log_stop = true;
        }
        log_wake.notify_all();
        log_thread->join();
        std::lock_guard lock(log_mutex);
        if (log_file >= 0) {
            if (!log_pending.empty()) (void)!::write(log_file, log_pending.data(), log_pending.size());
            log_pending.clear();
            ::close(log_file);
            log_file = -1;
        }
    }
    appletUnhook(&focus_cookie);
    romfsExit();
    restore_gpu();
    if (apm_open) apmExit();
    if (nxlink_socket >= 0) close(nxlink_socket);
    socketExit();
}
}
