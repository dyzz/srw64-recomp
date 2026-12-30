#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include "update_version.hpp"

// The update check (docs/native/update-check.md): reads the website's /latest.json and
// says whether a newer release is out. It only reads: the request names this release and
// platform in its User-Agent and nothing else, nothing is downloaded or installed, and the player opens the download page
// in their browser. A check on start-up is the player's choice, asked once on the
// title and kept in update.json (SRW64_UPDATE_STATE), at most one a day; the About page
// and the macOS application menu check on demand. Desktop, Android and the Switch; not the Vita.
// The HD pack has versions of its own (1.0, 1.1 …, in its hd.json); /latest.json names the
// newest this program can draw (hd_offer.hpp), and a player with an older pack is told so too.
namespace srw64::update {
constexpr const char* kLatestUrl = "https://srw64.dreamquest.club/latest.json";
constexpr const char* kSite = "https://srw64.dreamquest.club";
constexpr const char* kSource = "https://github.com/dyzz/srw64-recomp";
constexpr const char* kIssues = "https://github.com/dyzz/srw64-recomp/issues";

enum class State { Unchecked, Checking, Current, Available, Failed };
struct Release {
    std::string version, date;
    std::string notes, download;  // pages in the player's language
};
// The HD pack: the installed one (hd.json beside SRW64_ART_PACK) and the website's.
struct HdPack {
    bool installed = false;
    std::string version;   // installed; empty for a pack from before HD versions
    std::string latest;    // the website's newest this program can use, once a check has read it
    std::string download;  // its download page, in the player's language
    bool available = false;  // hd_newer(): latest is one to offer
    size_t missing = 0;    // pictures its lists name that are not in the folder (hd_texture.hpp)
};
struct Status {
    State state = State::Unchecked;
    Release latest;     // Current and Available; Available also from a past check
    HdPack hd;
    std::string error;  // Failed
    uint64_t serial = 0;  // changes with every new status, for redraws
};

// newer() and site_language() are in update_version.hpp.
// A /latest.json body for this language; nullopt when it is not one.
std::optional<Release> parse(const std::string& body, std::string_view language);

// Window thread. `version` is this build's (SRW64_VERSION). Reads update.json and the
// installed HD pack's hd.json.
void init(std::string_view version);
bool supported();
// The start-up check's switch: nullopt until the player has answered.
std::optional<bool> automatic();
void set_automatic(bool on);
// Whether to ask now: supported, never answered, and not a debug or scripted run.
bool should_ask();
// Starts a check in the background unless one is running. `manual`: the player asked,
// so it runs whatever the switch and the last check say.
void check(bool manual);
// The start-up check, if the switch is on and the last was a day or more ago.
void check_on_start();
// Pages in this website language (site_language).
Status status(std::string_view language);
// Opens a page in the system browser; false when the system could not.
bool open_url(const std::string& url);

// One HTTP GET on the calling thread (update_http.cpp, macos/update_http_macos.mm):
// the body of a 200, else throws with the reason. Gives up after `timeout_seconds`.
std::string http_get(const std::string& url, const std::string& user_agent, int timeout_seconds);
// The same, streamed into `file` (the HD pack, hd_prepare.hpp): no size limit, `received`
// called with the bytes so far as they arrive. `timeout_seconds` is the longest wait for
// more data, not the whole transfer. Throws with the reason, leaving whatever was written.
void http_download(const std::string& url, const std::string& user_agent, const std::filesystem::path& file,
                   const std::function<void(uint64_t)>& received, int timeout_seconds);
// "Marchwind64/0.4.8 (windows; x86_64)": the release and the kind of machine, so the
// website's logs can count requests by version and platform. Nothing about the player.
std::string user_agent(const std::string& version);
}
