#include "update_check.hpp"
#include "launcher_env.hpp"
#include "hd_texture.hpp"
#include "app/runtime.hpp"
#include "steam_deck.hpp"
#include "text_update.hpp"
#include "json/json.hpp"
#include <SDL.h>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>
#include <algorithm>

#ifdef __SWITCH__
std::string srw64_switch_hd_art();   // switch/switch_platform.cpp
#endif

namespace srw64::update {
namespace {
using json = nlohmann::json;
constexpr int64_t kDay = 24 * 60 * 60;
// The thread of a check may outlive the window at exit, so the state is never freed.
struct Shared {
    std::mutex mutex;
    std::string version;
    std::filesystem::path file;  // update.json; empty: nothing is kept
    std::optional<bool> automatic;
    int64_t checked_at = 0;
    json latest;  // the last /latest.json read, kept for the title's hint
    State state = State::Unchecked;
    std::string error;
    uint64_t serial = 1;
    bool running = false;
    bool hd_installed = false;
    std::string hd_version;  // the installed pack's; empty before HD versions
};
Shared& shared() {
    static auto* s = new Shared;
    return *s;
}
int64_t now() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
// Caller holds the mutex.
void save(Shared& s) {
    if (s.file.empty()) return;
    json saved = {{"schema", "srw64.update-check.v1"}, {"checked_at", s.checked_at}};
    if (s.automatic) saved["automatic"] = *s.automatic;
    if (s.latest.is_object()) saved["latest"] = s.latest;
    try {
        app::atomic_write(s.file, saved.dump(2) + "\n");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "SRW64_UPDATE_SAVE_FAILED %s\n", error.what());
    }
}
}
std::string user_agent(const std::string& version) {
#if defined(_WIN32)
    const char* platform = "windows";
#elif defined(__APPLE__)
    const char* platform = "macos";
#elif defined(__ANDROID__)
    const char* platform = "android";
#elif defined(__SWITCH__)
    const char* platform = "switch";
#else
    const char* platform = on_steam_deck() ? "steamdeck" : "linux";
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
    const char* arch = "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
    const char* arch = "x86_64";
#else
    const char* arch = "other";
#endif
    return "Marchwind64/" + version + " (" + platform + "; " + arch + ")";
}
namespace {
void run(bool manual) {
    auto& s = shared();
    std::string version;
    {
        std::lock_guard lock(s.mutex);
        version = s.version;
    }
    std::string url = kLatestUrl;
    // A test points the check elsewhere (a local server, a file:// URL).
    if (const char* other = std::getenv("SRW64_UPDATE_URL"); other && *other) url = other;
    json latest;
    std::string error;
    try {
        latest = json::parse(http_get(url, user_agent(version), 15), nullptr, false);
        if (!latest.is_object() || latest.value("schema", "") != "srw64.latest.v1" || !latest.contains("version") ||
            !latest["version"].is_string())
            error = "not a release description";
    } catch (const std::exception& failure) {
        error = failure.what();
    }
    // This release's text pack, when the website has a newer one (text_update.hpp).
    if (error.empty()) text_update::take(latest, user_agent(version));
    std::lock_guard lock(s.mutex);
    s.running = false;
    s.checked_at = now();
    if (error.empty()) {
        s.latest = latest;
        s.state = newer(latest["version"].get<std::string>(), s.version) ? State::Available : State::Current;
        s.error.clear();
    } else if (manual) {
        s.state = State::Failed;
        s.error = error;
    } else {
        // A failed check on start-up says nothing; the last result stays.
        s.state = s.latest.is_object() && newer(s.latest.value("version", ""), s.version) ? State::Available : State::Unchecked;
    }
    ++s.serial;
    save(s);
    std::fprintf(stderr, "SRW64_UPDATE_CHECK %s %s\n", error.empty() ? s.latest.value("version", "").c_str() : "failed",
                 error.c_str());
}
}

namespace {
std::optional<Release> describe(const json& latest, std::string_view language) {
    if (!latest.is_object() || latest.value("schema", "") != "srw64.latest.v1" || !latest.contains("version") ||
        !latest["version"].is_string())
        return std::nullopt;
    const auto page = [&](const char* key) {
        const auto found = latest.find(key);
        if (found == latest.end() || !found->is_object()) return std::string();
        const std::string lang(language);
        if (found->contains(lang) && (*found)[lang].is_string()) return (*found)[lang].get<std::string>();
        return found->contains("en") && (*found)["en"].is_string() ? (*found)["en"].get<std::string>() : std::string();
    };
    Release release{latest["version"].get<std::string>(), latest.value("date", ""), page("notes"), page("download")};
    if (release.download.empty()) release.download = std::string(kSite) + "/" + std::string(language) + "/install/";
    return release;
}
}
std::optional<Release> parse(const std::string& body, std::string_view language) {
    return describe(json::parse(body, nullptr, false), language);
}

bool supported() {
#if defined(__vita__)
    return false;
#else
    return true;
#endif
}

void init(std::string_view version) {
    auto& s = shared();
    std::lock_guard lock(s.mutex);
    s.version = version;
    if (const char* file = std::getenv("SRW64_UPDATE_STATE"); file && *file) s.file = file;
    // The HD pack in use: its art folder is SRW64_ART_PACK, hd.json is beside it. A
    // development run's art folder has no hd.json and counts as no pack. The Switch finds
    // its pack itself (the NRO's romfs, else hd/ beside the NRO).
    std::string art;
    if (const char* given = std::getenv("SRW64_ART_PACK"); given && *given) art = given;
#ifdef __SWITCH__
    if (art.empty()) art = srw64_switch_hd_art();
#endif
    if (!art.empty()) {
        const auto about = std::filesystem::path(art).parent_path() / "hd.json";
        std::error_code missing;
        if (std::filesystem::is_regular_file(about, missing)) {
            std::ifstream hd(about);
            const auto pack = json::parse(hd, nullptr, false);
            if (pack.is_object() && pack.value("schema", "") == "srw64.hd-bundle.v1") {
                s.hd_installed = true;
                if (pack.contains("version") && pack["version"].is_string()) s.hd_version = pack["version"].get<std::string>();
            }
        }
    }
    if (s.file.empty() || !std::filesystem::exists(s.file)) return;
    std::ifstream in(s.file);
    const auto saved = json::parse(in, nullptr, false);
    if (!saved.is_object() || saved.value("schema", "") != "srw64.update-check.v1") return;
    if (saved.contains("automatic") && saved["automatic"].is_boolean()) s.automatic = saved["automatic"].get<bool>();
    if (saved.contains("checked_at") && saved["checked_at"].is_number_integer()) s.checked_at = saved["checked_at"].get<int64_t>();
    if (saved.contains("latest") && saved["latest"].is_object()) s.latest = saved["latest"];
    // A release found by an earlier check, until this build is that release or newer.
    if (s.latest.is_object() && newer(s.latest.value("version", ""), s.version)) s.state = State::Available;
}

std::optional<bool> automatic() {
    auto& s = shared();
    std::lock_guard lock(s.mutex);
    return s.automatic;
}

void set_automatic(bool on) {
    auto& s = shared();
    {
        std::lock_guard lock(s.mutex);
        s.automatic = on;
        ++s.serial;
        save(s);
    }
    if (on) check_on_start();
}

bool should_ask() {
    if (!supported() || std::getenv("SRW64_DEBUG") || std::getenv("SRW64_BACKGROUND") || launcher_env::active()) return false;
    auto& s = shared();
    std::lock_guard lock(s.mutex);
    return !s.file.empty() && !s.automatic;
}

void check(bool manual) {
    if (!supported()) return;
    auto& s = shared();
    {
        std::lock_guard lock(s.mutex);
        if (s.running) return;
        s.running = true;
        if (manual) {
            s.state = State::Checking;
            ++s.serial;
        }
    }
    std::thread(run, manual).detach();
}

void check_on_start() {
    auto& s = shared();
    {
        std::lock_guard lock(s.mutex);
        if (!s.automatic.value_or(false) || s.running) return;
        const int64_t since = now() - s.checked_at;
        if (since >= 0 && since < kDay) return;
    }
    check(false);
}

Status status(std::string_view language) {
    auto& s = shared();
    std::lock_guard lock(s.mutex);
    Status status{s.state, {}, {}, s.error, s.serial};
    if (const auto release = describe(s.latest, language)) status.latest = *release;
    status.hd.installed = s.hd_installed;
    status.hd.version = s.hd_version;
    status.hd.missing = hd_texture::missing();
    if (const auto hd = s.latest.is_object() ? s.latest.value("hd", json()) : json();
        hd.is_object() && hd.contains("version") && hd["version"].is_string()) {
        status.hd.latest = hd["version"].get<std::string>();
        const auto page = hd.value("download", json());
        for (const auto& key : {std::string(language), std::string("en")})
            if (page.is_object() && page.contains(key) && page[key].is_string()) {
                status.hd.download = page[key].get<std::string>();
                break;
            }
    }
    if (status.hd.download.empty()) status.hd.download = std::string(kSite) + "/" + std::string(language) + "/install/#hd";
    status.hd.available = hd_newer(status.hd.latest, status.hd.installed, status.hd.version);
    return status;
}

bool open_url(const std::string& url) {
#if SDL_VERSION_ATLEAST(2, 0, 14)
    return SDL_OpenURL(url.c_str()) == 0;
#else
    (void)url;
    return false;
#endif
}
}
