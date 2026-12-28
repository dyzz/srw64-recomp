#include "battle_preload.hpp"
#include "battle_spread.hpp"
#include "native_background.hpp"
#include "native_marker.hpp"
#include "librecomp/game.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <exception>
#include <future>
#include <mutex>
#include <thread>
#include <vector>

#ifdef __SWITCH__
extern "C" void srw64_switch_background_thread();
#endif

namespace srw64::battle_preload {
namespace {
// The battle backgrounds (docs/design/battle-animation-rendering.md 2.3), as 80084A78 reads
// them: the block of a map's environment, then 101 terrains a block, 0x26 bytes each: +8 three
// ground layers {u8 kind, u8, u16 resource, u16}, +1A and +20 the skies {u8 kind, u8, u16 image,
// u16 palette}; kind 0: none. Under the sky 6104 a ground in three columns has the model 5840
// for one of the middle layer's (8008422C).
constexpr uint32_t kBlocks = 0x50330, kRecords = 0x5BC30, kRecordCount = 2341;
constexpr uint16_t kStarrySky = 6104, kStarryGround = 5840, kColumns = 5608;
constexpr uint32_t kRecordTerrain = 0x0A, kRecordEnvironment = 0x0B;   // of a side

struct Place {
    uint32_t record = ~0u;
    std::vector<uint16_t> models;
    std::array<std::array<uint16_t, 2>, 2> skies{};   // image, palette; 0: none
};

bool table(uint32_t record) { return record < kRecordCount && recomp::get_rom().size() >= kRecords + size_t(kRecordCount) * kRecordSize; }

Place place(uint32_t record) {
    if (!table(record)) return {};
    const uint8_t* at = recomp::get_rom().data() + kRecords + record * kRecordSize;
    const auto half = [&](uint32_t offset) { return uint16_t(at[offset] << 8 | at[offset + 1]); };
    Place out;
    out.record = record;
    for (uint32_t layer = 8; layer < 0x1A; layer += 6)
        if (at[layer]) out.models.push_back(half(layer + 2));
    for (uint32_t sky = 0; sky < 2; ++sky)
        if (at[0x1A + sky * 6]) out.skies[sky] = {half(0x1C + sky * 6), half(0x1E + sky * 6)};
    if (out.skies[0][0] == kStarrySky && at[0x0E] && half(0x0A) >= kColumns) out.models.push_back(kStarryGround);
    return out;
}

uint32_t record_of(uint32_t environment, uint32_t terrain) {
    return environment < 32 && table(0) ? recomp::get_rom()[kBlocks + environment] * 101u + terrain : ~0u;
}

std::mutex mutex;
std::condition_variable wake;
std::vector<Place> wanted;   // the newest battle's; what is left of the one before is dropped
std::thread worker;
bool stopping = false;

void work() {
#ifdef __SWITCH__
    srw64_switch_background_thread();
#endif
    for (;;) {
        Place next;
        {
            std::unique_lock lock(mutex);
            wake.wait(lock, [] { return stopping || !wanted.empty(); });
            if (stopping) return;
            next = std::move(wanted.front());
            wanted.erase(wanted.begin());
        }
        const auto begin = std::chrono::steady_clock::now();
        try {
            auto skies = std::async(std::launch::async, [&] {   // beside the models; joined even when they throw
#ifdef __SWITCH__
                srw64_switch_background_thread();
#endif
                for (const auto& sky : next.skies)
                    if (sky[0]) try { backgrounds::preload(sky[0], sky[1]); }
                                catch (const std::exception& error) { std::fprintf(stderr, "SRW64_BATTLE_PRELOAD %s\n", error.what()); }
            });
            marker::preload_scenery(next.record, next.models);
            skies.get();
            std::fprintf(stderr, "SRW64_BATTLE_PRELOAD record=%u ms=%lld\n", next.record, (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - begin).count());
        } catch (const std::exception& error) {   // the first draw reads it, and reports it
            std::fprintf(stderr, "SRW64_BATTLE_PRELOAD %s\n", error.what());
        }
    }
}
}  // namespace

namespace {
void want(std::vector<Place> places, bool others) {
    std::erase_if(places, [](const Place& p) { return p.record == ~0u; });
    if (places.empty()) return;
    std::lock_guard lock(mutex);
    if (stopping) return;
    if (others)   // the one about to show goes first
        for (auto& p : wanted) if (p.record != places[0].record) places.push_back(std::move(p));
    wanted = std::move(places);
    if (!worker.joinable()) worker = std::thread(work);
    wake.notify_one();
}
}  // namespace

void coming(uint32_t environment, uint32_t terrain, uint32_t other_environment, uint32_t other_terrain) {
    const uint32_t first = record_of(environment, terrain), second = record_of(other_environment, other_terrain);
    std::vector<Place> places{place(first)};
    if (second != first) places.push_back(place(second));
    want(std::move(places), false);
}

void sides_filled(const uint8_t* rdram) {
    const auto byte = [&](uint32_t side, uint32_t offset) {
        return uint32_t(rdram[((battle_spread::kSides + side * battle_spread::kSideSize + offset) & 0x7FFFFF) ^ 3]);
    };
    coming(byte(0, kRecordEnvironment), byte(0, kRecordTerrain), byte(1, kRecordEnvironment), byte(1, kRecordTerrain));
}

void record_read(uint32_t rom) {
    if (rom < kRecords || (rom - kRecords) % kRecordSize || !table((rom - kRecords) / kRecordSize)) return;
    want({place((rom - kRecords) / kRecordSize)}, true);
}

void shutdown() {
    {
        std::lock_guard lock(mutex);
        stopping = true;
    }
    wake.notify_one();
    if (worker.joinable()) worker.join();
}
}  // namespace srw64::battle_preload
