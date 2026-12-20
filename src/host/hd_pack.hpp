#pragma once
// The Switch's HD folder in one file (tools/release/switch/pack_hd.py, docs/design/
// switch-port.md): art.pack holds every file of the folder, found by the hash of its path.
// On the console it is mounted as the device "hd:" (hd_pack.cpp), so whatever read
// hd/art/x.png from the SD card reads hd:/art/x.png from the pack with the same calls.
// The reader itself is plain POSIX and is tested on a computer (tests/native_hd_pack.cpp).
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace srw64::hd_pack {
struct Entry { uint64_t hash, offset; uint32_t size, name; };
static_assert(sizeof(Entry) == 24);
constexpr uint32_t kNoName = 0xFFFFFFFF;   // a version 1 entry carried over: found by hash, in no folder

uint64_t fnv1a(std::string_view text);
// "art//x/../y.png" and "/art/y.png" as "art/y.png"; "" is the folder itself.
std::string normal(std::string_view path);

class Pack {
public:
    struct Child { std::string name; bool directory; uint32_t size; };
    ~Pack();
    // False for a file that is not a pack of version 1 or 2 (nothing is kept open then).
    bool open(const std::string& file);
    bool opened() const { return file_ >= 0; }
    uint32_t version() const { return version_; }
    size_t files() const { return entries_.size(); }
    // A file by its normal path, or nullptr.
    const Entry* find(std::string_view path) const;
    // A folder's entries, or nullptr when the path is not a folder (version 2 only).
    const std::vector<Child>* list(std::string_view path) const;
    // `size` bytes at `at` of the entry; false when they are not all there.
    bool read(const Entry& entry, uint64_t at, void* out, size_t size) const;
#ifdef __SWITCH__
    // Reads at an offset through the SD card's file system service, no seek and no lock,
    // in place of the descriptor (hd_pack.cpp). `path` without its device ("/switch/...").
    bool read_at_offsets(const std::string& path);
#endif

private:
    int file_ = -1;
    void* offset_file_ = nullptr;   // the Switch's FsFile, when read_at_offsets() opened one
    uint32_t version_ = 0;
    std::vector<Entry> entries_;   // sorted by hash
    std::map<std::string, std::vector<Child>, std::less<>> folders_;
    mutable std::mutex mutex_;     // a read on the descriptor is a seek and a read
};

// A whole file by the path the game uses for it: "hd:/..." of the mounted pack, or a path
// under the folder of a version 1 pack. False when the pack does not hold it.
bool read_file(const std::string& path, std::string& out);

// The HD pack in use, the one answer for everything that asks whether there is one, reads
// from it or names it to the player; both are "" for none. The launcher's SRW64_ART_PACK;
// the Switch has no such variable and finds its pack itself.
struct Source {
    std::string art;     // its art folder, for reading: may be on the device "hd:"
    std::string place;   // where the player finds it: the hd folder, or the NRO that carries it
};
Source source();
inline std::string art_folder() { return source().art; }

// How the Switch chooses: an hd folder, and what the player is shown for it.
struct Location { std::string folder, place; };
constexpr const char* kIndex = "art/srw64-portraits-hd.json";
// `mounted` is the folder whose art.pack is mounted as "hd:"; "" for none, then the first
// folder with loose files, known by the portrait index every pack has.
Source choose(const std::vector<Location>& locations, const std::string& mounted,
              const std::function<bool(const std::string&)>& exists);
}
